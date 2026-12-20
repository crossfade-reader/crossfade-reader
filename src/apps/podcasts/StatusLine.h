#pragma once

#include <cstdint>

// rc3: the line at the foot of the Podcasts list while the download task works on its jobs (PodcastSync.cpp work::):
// "Connecting…" from the Update tap until the first feed answers (the earbud wait, the Wi-Fi join and the connection
// to the feed's server; rc3b said "Updating…", 8a the owner: "Connecting…"), "Checking shows (3 of 11)" while Update
// reads the feeds, "Downloading episodes (1 of 2)" while queued episodes come in; nothing while it joins the network
// for downloads. Never a show's or an episode's title: generic words and a count, one line. Status only (no button).
// Pure: host-tested in test/podcast_downloads.
namespace apps::podcasts::status {

enum class Kind : uint8_t { None, Checking, Downloading, Connecting };

struct Line {
  Kind kind = Kind::None;
  int n = 0;   // this one
  int of = 0;  // of how many
  bool operator==(const Line& o) const { return kind == o.kind && n == o.n && of == o.of; }
  bool operator!=(const Line& o) const { return !(*this == o); }
};

// From the work's progress (net::Progress: job, step, steps). feedsJob / downloadsJob: net::kJobFeeds and
// net::kJobDownloads (passed in: this header needs nothing of the network's). earbudsWait: the update waits for the
// earbud link (radio::device::earbudsWait()).
inline Line of(const uint8_t job, const int step, const int steps, const uint8_t feedsJob, const uint8_t downloadsJob,
               const bool earbudsWait = false) {
  Line l;
  if (job == feedsJob && (earbudsWait || step <= 0)) {
    l.kind = Kind::Connecting;
    return l;
  }
  if (steps <= 0 || step <= 0) return l;
  if (job == feedsJob) l.kind = Kind::Checking;
  if (job == downloadsJob) l.kind = Kind::Downloading;
  if (l.kind == Kind::None) return l;
  l.n = step < steps ? step : steps;
  l.of = steps;
  return l;
}

// The first of the forms that fits the room, by their widths in order (the words in the note's face, the words a size
// smaller, the count alone): never wrapped, never cut. The last when none does (the count alone always fits).
inline int choose(const int* widths, const int count, const int room) {
  for (int i = 0; i < count; i++) {
    if (widths[i] <= room) return i;
  }
  return count - 1;
}

// The list is drawn again for a change of what the line or the rows show at most once a second (the page's fast
// refresh): a change waits for its second.
constexpr uint32_t kRepaintMs = 1000;
inline bool repaintDue(const bool changed, const uint32_t nowMs, const uint32_t lastPaintMs) {
  return changed && nowMs - lastPaintMs >= kRepaintMs;
}

}  // namespace apps::podcasts::status
