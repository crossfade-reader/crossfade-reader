#pragma once

#include <cstddef>
#include <cstdint>

#include "BookLibrary.h"
#include "PodcastFeed.h"

// Podcasts on the SD card. The subscriptions are /podcasts/feeds.txt, one RSS address per line (lines starting with
// '#' are notes). 7a-14: a note "# name: <show's name>" right above an address is that show's name, shown until the
// first update has fetched the feed (Find saves one with each show it subscribes to; earlier builds read it as a
// note). An update (over Wi-Fi, PodcastSync) stores each show in its own folder:
//   /podcasts/<Show title>/show.bin      the feed's address, the show's title, author and artwork address
//   /podcasts/<Show title>/episodes.bin  the newest episodes (kKeepPerShow, plus any downloaded older one)
//   /podcasts/<Show title>/notes.bin     per episode: its description as plain text (not there in data stored
//                                        by builds before descriptions were kept: it appears with the next update)
//   /podcasts/<Show title>/state.bin     per episode: where it was left, played
//   /podcasts/<Show title>/version.bin   rc3: the feed's ETag and Last-Modified at its last complete read
//   /podcasts/<Show title>/cover.jpg     the artwork (made into the audio apps' small thumbnails when shown)
//   /podcasts/<Show title>/<date> <episode title>.mp3 / .m4a   downloads (".part" while one is unfinished)
// The screens read a small index of every episode, kept in PSRAM on the device: load() builds it from the card.
// Main task only.
namespace audio::podcast {

constexpr const char* kDir = "/podcasts";
constexpr const char* kFeedsFile = "/podcasts/feeds.txt";
constexpr int kKeepPerShow = 50;
constexpr int kMaxShows = 32;
constexpr int kMaxFeeds = 32;
constexpr size_t kFeedNameBytes = 96;  // as ShowRecord::title

// show.bin
struct ShowRecord {
  uint32_t magic = 0x31574853;  // "SHW1"
  uint32_t feedId = 0;          // hash of the feed's address
  char feedUrl[512] = {};
  char title[96] = {};
  char author[64] = {};
  char artwork[512] = {};
  char coverFile[16] = {};  // "cover.jpg" / "cover.png" once fetched
};

// state.bin entries.
struct EpisodeState {
  uint32_t id = 0;
  uint32_t positionMs = 0;
  uint32_t durationMs = 0;
  uint8_t played = 0;
  uint8_t reserved[3] = {};
};

struct ShowEntry {
  ShowRecord rec;
  char folder[64] = {};  // its folder's name under /podcasts
  int episodes = 0;
  int downloaded = 0;
};

// One episode in the index.
struct Row {
  enum Flag : uint8_t { kDownloaded = 1, kPlayed = 2, kPartial = 4 };
  uint32_t id = 0;
  uint16_t show = 0;  // ShowEntry index
  uint8_t format = 0;
  uint8_t flags = 0;
  int64_t published = 0;
  uint32_t durationS = 0;
  uint32_t positionMs = 0;
  uint32_t sizeBytes = 0;
  uint32_t partBytes = 0;  // an unfinished download's size so far
  char title[160] = {};
  bool downloaded() const { return flags & kDownloaded; }
  bool played() const { return flags & kPlayed; }
};

// "Nov 25, 2026" (UTC; the device's clock zone is not known here). "" when unknown.
void dateLabel(int64_t published, char* out, size_t cap);
// A folder or file name from a title: no / \ : * ? " < > |, trimmed, at most `cap` - 1 bytes on a UTF-8 boundary.
void safeName(const char* title, char* out, size_t cap);
// The audio file's name for an episode: "2026-11-25 Episode title.mp3".
void episodeFileName(const Episode& e, char* out, size_t cap);

class Library {
 public:
  static Library& get();

  // (Re)reads the subscriptions and every show's files into the index. Main task; a few hundred ms.
  bool load();
  bool loaded() const { return loaded_; }

  // Subscriptions (feeds.txt).
  int feedCount() const { return feedCount_; }
  const char* feedUrl(int i) const { return feeds_[i]; }
  // The name saved with the address ("# name: ..." above it); "" when none.
  const char* feedName(int i) const { return names_ ? names_[i] : ""; }
  // Takes a line out of feeds.txt (every line that is this address, and the name above it). The show's files stay on
  // the card. False when it was not there or the file could not be written.
  bool removeFeed(const char* url);
  // Appends a line to feeds.txt, with the show's name above it when one is given. False when it is not an http(s)
  // address, is already there, or cannot be written.
  bool addFeed(const char* url, const char* name = nullptr);

  int showCount() const { return showCount_; }
  const ShowEntry& show(int i) const { return shows_[i]; }
  int showForFeed(const char* url) const;
  // The show's artwork as the cover thumbnails want it (invalid until fetched).
  void showCover(int show, CoverRef& out) const;
  // Where the artwork is saved (".jpg" or ".png" from the address).
  void artworkPath(int show, char* out, size_t cap) const;
  void setCoverFetched(int show, const char* fileName);

  // Every episode of every show, newest first.
  int rowCount() const { return rowCount_; }
  const Row& row(int i) const { return rows_[i]; }
  int findRow(uint16_t show, uint32_t id) const;

  // An update: the parsed feed merged into the show's files (a show seen for the first time gets its folder).
  // scratch: room for kKeepPerShow * 2 episodes (PSRAM on the device). Returns the show's index or -1. The index is
  // not rebuilt here: call load() once the update is over.
  // descriptions: one per episode in the same order (FeedParser::descriptions()), or nullptr. They go to the
  // show's notes.bin; an episode the feed gave no description this time keeps the one it had.
  int storeFeed(const char* feedUrl, const Show& parsed, const Episode* episodes, int count, Episode* scratch,
                int scratchCapacity, const char (*descriptions)[kDescriptionBytes] = nullptr);

  // rc3, an update reads only what is new (FeedParser::readNewOnly()): the show's saved episodes as the parser
  // matches them (at most cap; 0 for a show never fetched). scratch: room for kKeepPerShow * 2 episodes.
  int knownEpisodes(const char* feedUrl, Known* out, int cap, Episode* scratch, int scratchCapacity) const;
  // The feed's version at its last complete read (its ETag and Last-Modified, "" each when none), sent back as a
  // conditional request. False, both "", when none is kept. A value with anything but printable ASCII is not used.
  bool feedVersion(const char* feedUrl, char* etag, size_t etagCap, char* modified, size_t modifiedCap) const;
  // Kept after a complete read whose episodes are stored (or had nothing new); both "" (or a store that failed):
  // forgotten, so the next update reads the feed again.
  void setFeedVersion(const char* feedUrl, const char* etag, const char* modified);

  // The episode's full record (its address) from the card.
  bool readEpisode(int row, Episode& out) const;
  // The episode's description (plain text) from the card. False, and "", when none is stored.
  bool readDescription(int row, char* out, size_t cap) const;
  // Whether the episode's show has descriptions stored at all. False for a show fetched by a build that kept none
  // (no notes.bin): its next feed update brings them.
  bool showHasDescriptions(int row) const;
  // The audio file's path.
  bool audioPath(int row, char* out, size_t cap) const;
  // After a download finished, failed or was removed: the flags on the row.
  void refreshDownload(int row);
  bool deleteDownload(int row);
  void setPlayed(int row, bool played);

  // Positions, saved by the player (folder: the show's folder name).
  static bool savePosition(const char* folder, uint32_t id, uint32_t positionMs, uint32_t durationMs, bool played);
  static bool loadPosition(const char* folder, uint32_t id, EpisodeState& out);

  // Memory for the index (device: PSRAM). Defaults to malloc / free.
  static void setAllocator(void* (*alloc)(size_t), void (*release)(void*));

 private:
  Library() = default;
  bool readFeeds();
  bool loadShow(const char* folder);
  void sortRows();
  void clear();

  bool loaded_ = false;
  char (*feeds_)[512] = nullptr;
  char (*names_)[kFeedNameBytes] = nullptr;
  int feedCount_ = 0;
  ShowEntry* shows_ = nullptr;
  int showCount_ = 0;
  Row* rows_ = nullptr;
  int rowCount_ = 0;
  int rowCapacity_ = 0;
};

}  // namespace audio::podcast
