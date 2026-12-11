// Build B: Volume Control Service (VCS 1.0) on the current connection slot. Runs before anything can make sound:
// read Volume State, Set Absolute Volume (opcode 0x04) to a low value, read it back, Unmute (0x05) if muted.
// VCS 1.0 Table 3.1 lists "Encryption Required" for its characteristics; the earbud let E4 / Build A read Volume State
// unencrypted. If it refuses the write for security, Build B logs it and does not play (no pairing in Build B).
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"
#include "cis_pure.h"

namespace {
volatile bool s_writing[2] = {false, false};  // our own Volume Control Point write is in progress on that slot
// c.9.5: the Volume State our own write produced, as notified (quick mode uses it instead of a read-back)
volatile bool s_notified[2] = {false, false};
volatile uint8_t s_notVol[2] = {0, 0}, s_notMute[2] = {0, 0}, s_notCc[2] = {0, 0};

struct VolState {
  uint8_t vol, mute, cc;
};

bool read_state(VolState *v) {
  const Chr *c = find_chr(CHR_VOL_STATE);
  if (!c) {
    P("[VCS-%s] no Volume State characteristic\n", slot_tag(g_cur));
    return false;
  }
  uint8_t b[8];
  size_t n = 0;
  int rc = gatt_read(c->val, b, sizeof(b), &n);
  if (rc || n < 3) {
    print_err("[VCS]", "read Volume State", rc ? rc : BLE_HS_EBADDATA);
    return false;
  }
  v->vol = b[0];
  v->mute = b[1];
  v->cc = b[2];
  return true;
}

// 0 = ok, ATT error code (> 0) or host error (< 0)
int cp_write(const uint8_t *d, size_t n, int *att_err) {
  const Chr *cp = find_chr(CHR_VOL_CP);
  *att_err = 0;
  if (!cp) {
    P("[VCS-%s] no Volume Control Point characteristic\n", slot_tag(g_cur));
    return -1;
  }
  int rc = gatt_write(cp->val, d, n);
  if (rc >= BLE_HS_ERR_ATT_BASE && rc < BLE_HS_ERR_ATT_BASE + 0x100) *att_err = rc - BLE_HS_ERR_ATT_BASE;
  return rc;
}
}  // namespace

void vcs_read() {
  VolState v;
  if (read_state(&v)) P("[VCS-%s] Volume State: volume %u/255 mute %u change counter %u\n", slot_tag(g_cur), v.vol, v.mute, v.cc);
}

void vcs_subscribe() {
  const Chr *c = find_chr(CHR_VOL_STATE);
  if (!c || !c->cccd) return;
  int rc = gatt_subscribe(*c);
  if (rc) print_err("[VCS]", "subscribe Volume State", rc);
  else P("[VCS-%s] subscribed Volume State notifications (cccd 0x%04x)\n", slot_tag(g_cur), c->cccd);
}

// Volume State notifications. The bud can change its own volume (touch gestures: the B1 r2 run saw 40 -> 24 -> 8 in
// steps of 16); every write here reads the current Change_Counter first, so such a change never makes a later VOL stale.
void vcs_on_notify(int slot, const uint8_t *d, size_t n) {
  if (n < 3) return;
  bool ours = slot >= 0 && slot < 2 && s_writing[slot];
  if (ours) {
    s_notVol[slot] = d[0];
    s_notMute[slot] = d[1];
    s_notCc[slot] = d[2];
    s_notified[slot] = true;
  }
  P("[VCS-%s] Volume State now %u/255 mute %u change counter %u - %s\n", slot >= 0 ? slot_tag(slot) : "?", d[0], d[1], d[2],
    ours ? "our Set Absolute Volume / Unmute" : "CHANGED BY THE BUD ITSELF (touch / button), not by the Picco");
  if (slot >= 0 && slot < 2) lea_volume_report(slot, d[0], d[1], ours);  // Reader (c.9): the player follows the bud
}

bool vcs_set_volume(uint8_t vol) {
  if (!g_conn.up) {
    P("[VCS-%s] not connected\n", slot_tag(g_cur));
    return false;
  }
  struct Guard {
    int s;
    explicit Guard(int slot) : s(slot) { s_writing[s] = true; }
    ~Guard() { pump_for(50); s_writing[s] = false; }  // our write's notification may trail the read-back
  } guard(g_cur);
  VolState v;
  if (!read_state(&v)) return false;
  P("[VCS-%s] before: volume %u/255 mute %u change counter %u -> Set Absolute Volume %u\n", slot_tag(g_cur), v.vol, v.mute, v.cc, vol);
  s_notified[g_cur] = false;
  for (int attempt = 0; attempt < 3; attempt++) {
    uint8_t out[3];
    build_vcs_set_abs(v.cc, vol, out);
    int att = 0;
    int rc = cp_write(out, 3, &att);
    P("[VCS-%s] write Volume Control Point 04 %02x %02x (Set Absolute Volume, change counter %u): %s", slot_tag(g_cur), out[1], out[2],
      v.cc, rc == 0 ? "accepted\n" : "");
    if (rc == 0) break;
    if (att == 0x80) {  // Invalid Change_Counter (VCS 1.0 1.6): someone changed the state; re-read and retry
      P("ATT 0x80 Invalid Change_Counter - re-reading\n");
      if (!read_state(&v)) return false;
      continue;
    }
    if (rc_is_security(rc)) {
      P("ATT 0x%02x - the earbud wants an encrypted link for VCS.\n", att);
      P("[VCS-%s] RESULT: volume could NOT be lowered without encryption; Build B stays unencrypted and will NOT play sound\n",
        slot_tag(g_cur));
      return false;
    }
    P("error rc=%d (ATT 0x%02x)\n", rc, att);
    print_err("[VCS]", "Set Absolute Volume", rc);
    return false;
  }
  VolState b;
  // c.9.5 quick (FAST): the bud's own notification of our write is the read-back when it shows the value (no 200 ms wait,
  // no read); otherwise, as before, wait and read.
  uint32_t tq = millis();
  while (g_lea_quick && !s_notified[g_cur] && g_conn.up && millis() - tq < 400) pump_for(20);
  if (g_lea_quick && s_notified[g_cur] && s_notVol[g_cur] == vol) {
    b.vol = s_notVol[g_cur];
    b.mute = s_notMute[g_cur];
    b.cc = s_notCc[g_cur];
    P("[VCS-%s] notified: volume %u/255 mute %u change counter %u (ok, no read-back)\n", slot_tag(g_cur), b.vol, b.mute, b.cc);
  } else {
    pump_for(200);
    if (!read_state(&b)) return false;
    P("[VCS-%s] read-back: volume %u/255 mute %u change counter %u%s\n", slot_tag(g_cur), b.vol, b.mute, b.cc,
      b.vol == vol ? " (ok)" : "  <== NOT the value written");
  }
  lea_volume_report(g_cur, b.vol, b.mute, true);  // Reader (c.9)
  if (b.mute) {
    uint8_t out[2];
    build_vcs_unmute(b.cc, out);
    int att = 0;
    int rc = cp_write(out, 2, &att);
    P("[VCS-%s] muted: write 05 %02x (Unmute) rc=%d ATT 0x%02x\n", slot_tag(g_cur), out[1], rc, att);
    pump_for(200);
    if (read_state(&b)) P("[VCS-%s] read-back: volume %u/255 mute %u change counter %u\n", slot_tag(g_cur), b.vol, b.mute, b.cc);
  }
  if (b.vol > vol + 24) {  // some devices round to their own volume steps; far above means the write did not take
    P("[VCS-%s] RESULT: volume reads %u, well above the %u asked for - not playing\n", slot_tag(g_cur), b.vol, vol);
    return false;
  }
  g_conn.vol_ok = true;
  return true;
}

// ---------------------------------------------------------------------------------------------
// Build 6: devices without a Volume Control Service.
bool vcs_absent() {
  if (g_conn.nsvc <= 0 || !find_chr(CHR_ASE_CP)) return false;  // nothing was read: not a finding
  for (int i = 0; i < g_conn.nsvc; i++)
    if (g_conn.svc[i].uuid.u.type == BLE_UUID_TYPE_16 && g_conn.svc[i].uuid.u16.value == UUID_VCS) return false;
  return !find_chr(CHR_VOL_STATE) && !find_chr(CHR_VOL_CP);
}

bool vol_set(uint8_t vol) {
  if (!vcs_absent()) return vcs_set_volume(vol);
  if (!g_conn.up) {
    P("[VCS-%s] not connected\n", slot_tag(g_cur));
    return false;
  }
  if (!g_conn.vol_soft)
    P("[VCS-%s] no Volume Control Service on this device: its volume is set in software (the sound is scaled before it is"
      " encoded), starting low\n", slot_tag(g_cur));
  g_conn.vol_soft_val = vol;
  g_conn.vol_soft = true;
  g_conn.vol_ok = true;
  P("[VCS-%s] software volume %u/255\n", slot_tag(g_cur), vol);
  lea_volume_report(g_cur, vol, 0, true);
  return true;
}

int lea_soft_volume(int slot) {
  if (slot < 0 || slot > 1 || !g_conns || !g_conns[slot].up || !g_conns[slot].vol_soft) return -1;
  return g_conns[slot].vol_soft_val;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
