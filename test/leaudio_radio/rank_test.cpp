// Which advertiser a search connects to (src/leaudio/lea_rank.h), with the Creative Zen Air Plus's own adverts as
// received on hardware (zen_fixture.h; run-logs/buildC/crossfade-5l-run1.log). The Zen expectations were written
// against the code as it ran on the Picco (branch next at 9c517709) before the search was generalised, and must
// not change: they are what makes the reader find those earbuds.
#include <cstdio>
#include <cstring>

#include "../../src/leaudio/lea_decode.h"
#include "../../src/leaudio/lea_rank.h"
#include "rank_policy.h"

static int s_pass = 0, s_fail = 0;
static void eq(const char* name, int got, int want) {
  if (got == want) {
    s_pass++;
  } else {
    s_fail++;
    printf("FAIL %s: got %d, want %d\n", name, got, want);
  }
}

// The LE Audio identity's advert as received (84 bytes; "Zen Air Plus-LEA", ASCS / CAS / PACS / CSIS, an RSI).
static const uint8_t kZenAdvert[84] = {
    0x02, 0x01, 0x1e, 0x03, 0x19, 0x41, 0x09, 0x11, 0x09, 0x5a, 0x65, 0x6e, 0x20, 0x41, 0x69, 0x72, 0x20,
    0x50, 0x6c, 0x75, 0x73, 0x2d, 0x4c, 0x45, 0x41, 0x05, 0x16, 0x55, 0x18, 0x2a, 0x00, 0x04, 0x16, 0x53,
    0x18, 0x00, 0x11, 0x16, 0x4e, 0x18, 0x01, 0x27, 0x00, 0x27, 0x00, 0x08, 0x03, 0x01, 0x27, 0x00, 0x03,
    0x02, 0x27, 0x00, 0x03, 0x16, 0x4f, 0x18, 0x07, 0x2e, 0x41, 0xe4, 0xb7, 0x3c, 0x7e, 0x40, 0x11, 0x02,
    0x4e, 0x18, 0x50, 0x18, 0x46, 0x18, 0x4d, 0x18, 0x44, 0x18, 0x45, 0x18, 0x43, 0x18, 0x4f, 0x18};
static const uint8_t kZenLeft[6] = {0x01, 0x00, 0x10, 0x3c, 0x02, 0x00};    // 00:02:3c:10:00:01 (public)
static const uint8_t kZenVendor[6] = {0x03, 0x00, 0x10, 0x3c, 0x02, 0x00};  // 00:02:3c:10:00:03, "BLE EF1100", legacy
static const uint8_t kOther[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0xc6};      // some other maker's device

int main() {
  AdvInfo ai;
  parse_adv(kZenAdvert, sizeof(kZenAdvert), &ai);
  eq("the Zen's advert carries ASCS, CAS and PACS", (ai.lea & (LEA_ASCS | LEA_CAS | LEA_PACS)) == (LEA_ASCS | LEA_CAS | LEA_PACS), 1);
  eq("... an RSI", ai.has_rsi, 1);
  eq("... and its name", strcmp(ai.name, "Zen Air Plus-LEA"), 0);

  lrank::Seen lea{true, false, true, false, false, false, ai.lea, kZenLeft, ai.name};
  const lrank::Policy zen = rank_policy::zen(true);        // the reader's flow: LE Audio identities only
  const lrank::Policy zenAll = rank_policy::zen(false);    // the console's XFIND / GO VENDOR

  // --- the Zen Air Plus pair, as on hardware ---
  {
    lrank::Seen d = lea;
    d.preferred = true;
    eq("Zen: its stored address -> 5", lrank::rank(d, zen), 5);
    d.directed = true;  // a bonded bud calling back: directed, no data
    d.lea = 0;
    d.has_rsi = false;
    d.name = "";
    eq("Zen: its stored address, advertising directed -> 5", lrank::rank(d, zen), 5);
  }
  {
    lrank::Seen d = lea;
    d.rsi_match = true;
    eq("Zen: RSI resolves with the SIRK -> 4", lrank::rank(d, zen), 4);
  }
  eq("Zen: LE Audio data from its maker's address block, RSI not resolved -> 3", lrank::rank(lea, zen), 3);
  {
    lrank::Seen d{true, false, false, false, true, false, 0, kZenLeft, ""};
    eq("Zen: directed from its maker's address block (no data) -> 3", lrank::rank(d, zen), 3);
  }
  {
    lrank::Seen d{true, false, false, false, false, true, 0, kZenVendor, "BLE EF1100"};
    eq("Zen: the vendor identity (legacy, 'BLE EF1100') is not taken by the reader's flow", lrank::rank(d, zen), 0);
    eq("Zen: ... and ranks 2 for the console's diagnostics", lrank::rank(d, zenAll), 2);
    d.name = "";
    eq("Zen: the vendor UUID alone ranks 1 for the console's diagnostics", lrank::rank(d, zenAll), 1);
    eq("Zen: ... and is not taken by the reader's flow", lrank::rank(d, zen), 0);
  }
  {
    lrank::Seen d = lea;
    d.connectable = false;
    d.preferred = true;
    eq("not connectable -> never", lrank::rank(d, zen), 0);
  }
  {
    lrank::Seen d{true, false, true, false, false, false, ai.lea, kOther, "Other Buds"};
    eq("Zen chosen: another maker's LE Audio device is not taken", lrank::rank(d, zen), 0);
  }

  rank_policy::more(eq);
  printf("rank_test: %d passed, %d failed\n", s_pass, s_fail);
  return s_fail ? 1 : 0;
}
