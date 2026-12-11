#include "CfTilePlans.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>
#include <cstring>

namespace cf::home::tiles {

namespace {

char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

bool sameWord(const char* a, const char* b) {
  while (*a && *b) {
    if (lower(*a++) != lower(*b++)) return false;
  }
  return *a == *b;
}

}  // namespace

int stopPages(const int first, const bool configured[2], const bool hasOther[2], StopPage out[kStopPages]) {
  int n = 0;
  if (first == 1) {
    if (!configured[1]) return 0;
    out[n++] = StopPage{1, false};
    if (hasOther[1]) out[n++] = StopPage{1, true};
    return n;
  }
  if (!configured[0]) return 0;
  for (uint8_t stop = 0; stop < 2; ++stop) {
    if (configured[stop]) out[n++] = StopPage{stop, false};
  }
  for (uint8_t stop = 0; stop < 2; ++stop) {
    if (configured[stop] && hasOther[stop]) out[n++] = StopPage{stop, true};
  }
  return n;
}

void upcoming(const uint32_t* times, const int count, const uint32_t now, int max, Upcoming& out) {
  out = Upcoming{};
  if (max > Upcoming::kMax) max = Upcoming::kMax;
  if (!times || count <= 0) return;
  for (int i = 0; i < count; ++i) {
    if (now != 0 && times[i] + 30 < now) {
      if (out.gone < 255) ++out.gone;
      continue;
    }
    if (out.count >= max) continue;
    out.index[out.count] = static_cast<uint8_t>(i);
    out.at[out.count] = times[i];
    const uint32_t ahead = now != 0 && times[i] > now ? times[i] - now : 0;
    out.minutes[out.count] = static_cast<int16_t>(ahead / 60 > 999 ? 999 : ahead / 60);
    ++out.count;
  }
  out.state = out.count > 0 ? ArrivalState::Live : ArrivalState::Passed;
}

StopState stopState(const bool configured, const bool updating, const bool fetched, const bool failed,
                    const ArrivalState arrivals) {
  if (!configured) return StopState::NotSetUp;
  if (updating) return StopState::Updating;
  const bool live = fetched && arrivals == ArrivalState::Live;
  if (failed && !live) return StopState::Failed;
  if (!fetched) return StopState::NeverFetched;
  return live ? StopState::Fresh : StopState::Passed;
}

void lineName(const char* line, const char* feedRoute, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (!line || !*line) return;
  if (feedRoute && *feedRoute && sameWord(line, feedRoute)) {
    snprintf(out, cap, "%s", feedRoute);
    return;
  }
  snprintf(out, cap, "%s", line);
  if (out[0] >= 'a' && out[0] <= 'z') out[0] = static_cast<char>(out[0] - 32);
}

void directionText(const bool london, const char* towards, const char* toFormat, char* out, const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (!towards || !*towards) return;
  if (london) {
    snprintf(out, cap, "%s", towards);
  } else if (strcmp(towards, "N") == 0) {
    snprintf(out, cap, "Northbound");
  } else if (strcmp(towards, "S") == 0) {
    snprintf(out, cap, "Southbound");
  } else {
    snprintf(out, cap, toFormat ? toFormat : "%s", towards);
  }
}

bool boundWord(const char* towards) {
  if (!towards) return false;
  const size_t n = strlen(towards);
  return n > 5 && sameWord(towards + n - 5, "bound");
}

SignPlan signPlan(const int readingLines, const int roomLines, const int transitCount) {
  SignPlan plan;
  if (readingLines <= roomLines) {
    plan.compact = true;
    plan.pages = transitCount > 0 ? 2 : 1;
    return plan;
  }
  plan.pages = 3;
  return plan;
}

}  // namespace cf::home::tiles

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
