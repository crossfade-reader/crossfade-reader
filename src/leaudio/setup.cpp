// Build 6: one device's set-up on its connection, in the order the Zen Air Plus has always been given it: volume first
// (before anything can make sound), then Config Codec, then Config QoS. Moved unchanged from manager.cpp's
// configureOnce so that test/leaudio_radio/zen_sequence_test.cpp runs this very order against the earbud's recorded
// answers; the manager adds its status steps around it.
#include "../audio/AudioConfig.h"

#if CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE

#include "app.h"

int lea_setup_bud(int slot, int cis_id, uint8_t first_volume, const char *tag) {
  g_cur = slot;
  P("[%s] volume first, before anything can make sound\n", tag);
  vcs_subscribe();
  if (!g_conn.vol_ok && !vol_set(first_volume)) return SETUP_VOLUME;
  int st = ascs_sink_state(slot);
  // Reader c.9.4 (L2): also when the ASE is QoS Configured for another frame size than LEA OCT now asks for
  if ((st != ASE_QOS_CONFIGURED && st != ASE_ENABLING && st != ASE_STREAMING) || !ascs_codec_matches(slot, cis_octets())) {
    if (!ascs_cfg() || !g_conns[slot].up) return SETUP_CODEC;
    if (!ascs_qos(cis_id, cis_phy()) || !g_conns[slot].up) return SETUP_QOS;
  }
  return SETUP_OK;
}

#endif  // CROSSFADE_AUDIO && CROSSFADE_AUDIO_LE
