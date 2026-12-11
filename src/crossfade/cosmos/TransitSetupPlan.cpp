#include "TransitSetupPlan.h"

#if CROSSFADE_AUDIO || defined(CF_HOST_TEST)

#include <cstdio>
#include <cstring>

namespace cf::cosmos::setup {

namespace tr_ = ::cosmos::transit;

int planSystems(const bool hasPlace, const float latitude, const float longitude, const int room, const int row,
                const int label, SystemItem* out, const int max, int& pages) {
  constexpr int kMaxNear = 6;
  const tr_::SystemInfo* near[kMaxNear];
  const int nearCount = hasPlace ? tr_::nearSystems(latitude, longitude, near, kMaxNear) : 0;
  const auto isNear = [&](const tr_::SystemInfo* s) {
    for (int i = 0; i < nearCount; ++i) {
      if (near[i] == s) return true;
    }
    return false;
  };
  int n = 0;
  int page = 0;
  int used = 0;  // px taken on the page
  const auto add = [&](const tr_::SystemInfo* info, const bool nearLabel, const tr_::Region region) {
    if (n >= max) return;
    out[n].info = info;
    out[n].near = nearLabel;
    out[n].region = region;
    out[n].page = static_cast<uint8_t>(page);
    ++n;
    used += info ? row : label;
  };
  const auto newPage = [&] {
    ++page;
    used = 0;
  };
  // A group: its label, then its rows; the label again at the top of each page the group runs on to. A label goes
  // to the next page unless two of its rows fit under it.
  const auto group = [&](const bool nearGroup, const tr_::Region region, const tr_::SystemInfo* const* rows,
                         const int count, const bool first) {
    if (count <= 0) return;
    if (!first && used + label + 2 * row > room) newPage();
    add(nullptr, nearGroup, region);
    for (int i = 0; i < count; ++i) {
      if (used + row > room) {
        newPage();
        add(nullptr, nearGroup, region);
      }
      add(rows[i], nearGroup, region);
    }
  };
  group(true, tr_::Region::NorthAmerica, near, nearCount, true);
  // Each region follows the one before it on the same page (6p: it no longer opens a page of its own).
  bool first = nearCount == 0;
  for (int r = 0; r < static_cast<int>(tr_::Region::Count); ++r) {
    const tr_::SystemInfo* rows[40];
    int count = 0;
    for (int i = 0; i < tr_::systemCount(); ++i) {
      const tr_::SystemInfo& s = tr_::systemAt(i);
      if (static_cast<int>(s.region) == r && !isNear(&s) && count < 40) rows[count++] = &s;
    }
    if (count == 0) continue;
    group(false, static_cast<tr_::Region>(r), rows, count, first);
    first = false;
  }
  pages = n > 0 ? page + 1 : 0;
  return n;
}

void makeStop(const tr_::SystemInfo& info, const tr_::StationInfo& station, const tr_::LineInfo& line,
              const tr_::DirectionInfo& direction, const tr_::DirectionInfo* other, Stop& out) {
  out = Stop{};
  out.system = info.system;
  snprintf(out.id, sizeof(out.id), "%s", station.id);
  snprintf(out.name, sizeof(out.name), "%s", station.name);
  snprintf(out.line, sizeof(out.line), "%s", line.id);
  snprintf(out.lineName, sizeof(out.lineName), "%s", line.name);
  snprintf(out.mark, sizeof(out.mark), "%s", line.mark);
  snprintf(out.feed, sizeof(out.feed), "%s", line.feed);
  snprintf(out.direction, sizeof(out.direction), "%s", direction.code);
  snprintf(out.towards, sizeof(out.towards), "%s", direction.label);
  snprintf(out.match, sizeof(out.match), "%s", direction.match);
  snprintf(out.ends, sizeof(out.ends), "%s", direction.ends);
  // London: a direction named by its bound ("Northbound") keeps the word, for the predictions that name no
  // direction and are told by their platform's name.
  const auto bound = [](const char* label) {
    const size_t n = strlen(label);
    return n > 5 && strcmp(label + n - 5, "bound") == 0;
  };
  if (info.reader == tr_::Reader::Tfl) {
    if (!out.match[0] && bound(direction.label)) snprintf(out.match, sizeof(out.match), "%s", direction.label);
  }
  if (other) {
    snprintf(out.otherDirection, sizeof(out.otherDirection), "%s", other->code);
    snprintf(out.otherTowards, sizeof(out.otherTowards), "%s", other->label);
    snprintf(out.otherMatch, sizeof(out.otherMatch), "%s", other->match);
    snprintf(out.otherEnds, sizeof(out.otherEnds), "%s", other->ends);
    if (info.reader == tr_::Reader::Tfl && !out.otherMatch[0] && bound(other->label)) {
      snprintf(out.otherMatch, sizeof(out.otherMatch), "%s", other->label);
    }
  }
}

void slotTitle(const Stop& stop, char* out, const size_t cap) {
  const tr_::SystemInfo* info = tr_::findSystem(stop.system);
  snprintf(out, cap, "%s \xC2\xB7 %s", info ? info->name : "", stop.name[0] ? stop.name : stop.id);
}

void slotDetail(const Stop& stop, char* out, const size_t cap) {
  // The line by its name where it has one, else as it was saved ("F", "victoria" with its first letter raised).
  char line[40];
  const tr_::SystemInfo* info = tr_::findSystem(stop.system);
  const bool disc = info && info->mark == tr_::MarkStyle::Disc;
  if (disc && stop.mark[0]) {
    snprintf(line, sizeof(line), "%s", stop.mark);
  } else if (stop.lineName[0]) {
    snprintf(line, sizeof(line), "%s", stop.lineName);
  } else {
    snprintf(line, sizeof(line), "%s", stop.line);
    if (line[0] >= 'a' && line[0] <= 'z') line[0] = static_cast<char>(line[0] - 32);
  }
  const char* towards = stop.towards[0] ? stop.towards : stop.direction;
  if (line[0] && towards[0]) {
    snprintf(out, cap, "%s \xC2\xB7 %s", line, towards);
  } else {
    snprintf(out, cap, "%s", line[0] ? line : towards);
  }
}

}  // namespace cf::cosmos::setup

#endif  // CROSSFADE_AUDIO || CF_HOST_TEST
