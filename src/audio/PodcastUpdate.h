#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>

// rc3: a podcast update fetches only what is new (crossfade-rc2-b.log, 79-160 s: 11 whole feeds, about 8 MB). Per
// show: a conditional request with the feed's version from its last complete read (a 304 answer: nothing fetched),
// and the feed parsed as it comes, closed at the first episode the show already has (FeedParser::readNewOnly()).
// What a read that ended any other way leaves is decided here. No Arduino: host-tested in
// test/audio_engine/PodcastTest.cpp; used by apps/podcasts/PodcastSync.cpp.
namespace audio::podcast::update {

// The request lines of a conditional GET, each ending "\r\n": If-None-Match with the ETag, If-Modified-Since with
// the Last-Modified, each when kept. None for a show with no saved episodes: a 304 would leave it empty.
inline void conditionalLines(const int knownCount, const char* etag, const char* modified, char* out,
                             const size_t cap) {
  if (cap == 0) return;
  out[0] = '\0';
  if (knownCount <= 0) return;
  size_t used = 0;
  if (etag && etag[0]) {
    const int n = snprintf(out, cap, "If-None-Match: %s\r\n", etag);
    used = n > 0 && static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : 0;
    out[used] = '\0';
  }
  if (modified && modified[0]) {
    const int n = snprintf(out + used, cap - used, "If-Modified-Since: %s\r\n", modified);
    if (n <= 0 || static_cast<size_t>(n) >= cap - used) out[used] = '\0';
  }
}

// How a feed's read ended.
enum class ReadEnd : uint8_t {
  Whole,        // the body came whole and parsed as RSS
  NewOnly,      // the parser stopped at a known episode, or with its capacity kept: everything new was read
  NotModified,  // 304: the feed is as at its last complete read
  Broken,       // the XML broke, or the answer is not RSS: the feed's own doing, the same each time
  Cut,          // the connection, the network, a station's borrow, the user or a play ended it first
  Refused,      // any other answer (404, 500...): nothing read
};

// status: the answer's HTTP status. done: the body came to its end. stopped: FeedParser::stopped(). broken: the
// parser met broken XML (its error() set while reading). rss: FeedParser::finish() said yes (asked only when done or
// stopped).
inline ReadEnd readEnd(const int status, const bool done, const bool stopped, const bool broken, const bool rss) {
  if (status == 304) return ReadEnd::NotModified;
  if (status != 0 && (status < 200 || status >= 300)) return ReadEnd::Refused;
  if (stopped) return rss ? ReadEnd::NewOnly : ReadEnd::Broken;
  if (broken) return ReadEnd::Broken;
  if (done) return rss ? ReadEnd::Whole : ReadEnd::Broken;
  return ReadEnd::Cut;
}

// What is done with it. kept: the episodes the parser kept.
struct After {
  bool store = false;          // merged into the show's saved list (Library::storeFeed())
  bool keepVersion = false;    // the answer's ETag and Last-Modified kept for the next update (once stored)
  bool forgetVersion = false;  // the kept version goes: the next update reads the feed again
  bool ok = false;             // the show counts as updated
};
inline After after(const ReadEnd e, const int kept) {
  After a;
  switch (e) {
    case ReadEnd::Whole:
      a.store = kept > 0;
      a.keepVersion = kept > 0;
      a.forgetVersion = kept == 0;
      a.ok = kept > 0;
      break;
    case ReadEnd::NewOnly:
      a.store = kept > 0;
      a.keepVersion = true;
      a.ok = true;
      break;
    case ReadEnd::NotModified:
      a.ok = true;  // nothing changes, the version kept stays
      break;
    case ReadEnd::Broken:
      // As before: what was read before the break is kept. Its version is not: the next update reads it again.
      a.store = kept > 0;
      a.forgetVersion = true;
      a.ok = kept > 0;
      break;
    case ReadEnd::Refused:
    case ReadEnd::Cut:
      // Never stored (a cut newest-first read would leave the newest episodes known and the older new ones missed
      // for good), and the version kept stays: it still matches the saved list.
      break;
  }
  return a;
}

inline const char* readEndName(const ReadEnd e) {
  switch (e) {
    case ReadEnd::Whole:
      return "read whole";
    case ReadEnd::NewOnly:
      return "read up to what the show has";
    case ReadEnd::NotModified:
      return "not changed since the last update";
    case ReadEnd::Broken:
      return "broken";
    case ReadEnd::Cut:
      return "cut short: nothing stored";
    case ReadEnd::Refused:
      return "refused";
  }
  return "?";
}

}  // namespace audio::podcast::update
