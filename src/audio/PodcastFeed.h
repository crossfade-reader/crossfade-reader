#pragma once

#include <cstddef>
#include <cstdint>

#include "PodcastText.h"

// A podcast's RSS feed, read as it arrives (no copy of the feed is kept: some are several MB). Built on expat, which
// the firmware already links. What is kept: the show's title, author and artwork address, and per episode its
// title, date, length, audio address, type and size, and its description as plain text (PodcastText.h). Only the newest `capacity` episodes with an MP3 or AAC (M4A)
// enclosure are kept. No Arduino: host-tested in test/audio_core/PodcastFeedTest.cpp.
namespace audio::podcast {

enum class Format : uint8_t { Unknown = 0, Mp3 = 1, M4a = 2 };

struct Episode {
  uint32_t id = 0;         // hash of the <guid> (or of the audio address when there is none)
  int64_t published = 0;   // seconds since 1970 (UTC), 0 when the feed gives no readable date
  uint32_t durationS = 0;  // <itunes:duration>, 0 unknown
  uint32_t sizeBytes = 0;  // the enclosure's length, 0 unknown
  Format format = Format::Unknown;
  uint8_t reserved[3] = {};
  char title[160] = {};
  char url[640] = {};  // the enclosure (often a chain of tracking redirects)
  char type[32] = {};
  char file[96] = {};  // the audio file's name on the card (PodcastLibrary fills it)
};

struct Show {
  char title[96] = {};
  char author[64] = {};
  char artwork[512] = {};  // <itunes:image href>, else <image><url>
};

// "Tue, 1 Dec 2026 10:45:00 +0000" (RFC 822 / 2822: the day name and seconds are optional, the zone may be
// +hhmm, -hhmm, GMT, UT, Z or a US zone name). False when it cannot be read.
bool parseRfc822(const char* s, int64_t& unixSeconds);
// "1:02:03", "62:03", "3723", "3723.5" -> seconds; 0 when unreadable.
uint32_t parseDuration(const char* s);
// From the enclosure's type, else its address's extension. ADTS ".aac" is not played (AudioCore reads AAC in MP4
// only): Unknown.
Format formatOf(const char* type, const char* url);

class FeedParser {
 public:
  // slots: room for `capacity` episodes, the caller's (PSRAM on the device).
  FeedParser(Episode* slots, int capacity);
  ~FeedParser();
  FeedParser(const FeedParser&) = delete;
  FeedParser& operator=(const FeedParser&) = delete;

  // Body bytes in order. False once the XML is broken (what was read stays).
  bool feed(const char* data, size_t len);
  // The body has ended. False when the XML was broken or incomplete.
  bool finish();

  const Show& show() const { return show_; }
  // Episodes kept, newest first.
  int count() const { return count_; }
  const Episode& episode(int i) const { return slots_[i]; }
  // The episode's description as plain text, at most kDescriptionBytes - 1 bytes: <itunes:summary> when the feed
  // has one, else <description>, else <itunes:subtitle>. "" when the feed gives none.
  const char* description(int i) const { return desc_ && i >= 0 && i < count_ ? desc_[i] : ""; }
  // All of them, in the episodes' order (for PodcastLibrary::storeFeed); nullptr when there was no memory.
  const char (*descriptions() const)[kDescriptionBytes] { return desc_; }
  int itemsSeen() const { return itemsSeen_; }
  int itemsUnplayable() const { return unplayable_; }
  bool sawRss() const { return sawRss_; }
  const char* error() const { return error_; }

  // The XML parser's memory (device: PSRAM). Defaults to malloc / realloc / free.
  static void setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*));

 private:
  enum class Field : uint8_t {
    None,
    ShowTitle,
    ShowAuthor,
    ImageUrl,
    Title,
    ItunesTitle,
    Guid,
    PubDate,
    Duration,
    // The three an episode's description may come from, the least wanted first.
    Subtitle,
    Description,
    Summary,
  };

  static void onStart(void* self, const char* name, const char** attrs);
  static void onEnd(void* self, const char* name);
  static void onText(void* self, const char* s, int len);
  void start(const char* name, const char** attrs);
  void end(const char* name);
  void text(const char* s, int len);
  void itemDone();
  void keep(const Episode& e, uint32_t seq);
  static bool isDescription(Field f) { return f == Field::Subtitle || f == Field::Description || f == Field::Summary; }

  void* parser_ = nullptr;  // XML_Parser
  Episode* slots_;
  uint32_t* seq_ = nullptr;  // document order of each slot, for episodes without a date
  char (*desc_)[kDescriptionBytes] = nullptr;  // each slot's description
  int capacity_;
  int count_ = 0;
  Show show_;
  Episode cur_;
  char guid_[160] = {};
  char buf_[256] = {};
  size_t bufLen_ = 0;
  // The open item's description: the one kept so far and which field gave it, and the field being read now.
  char curDesc_[kDescriptionBytes] = {};
  Field curDescFrom_ = Field::None;
  char readDesc_[kDescriptionBytes] = {};
  PlainText readPlain_{readDesc_, sizeof(readDesc_)};
  Field field_ = Field::None;
  int depth_ = 0;
  int itemDepth_ = -1;   // depth of the open <item>, -1 outside one
  int imageDepth_ = -1;  // depth of the channel's open <image>
  int channelDepth_ = -1;
  bool haveItunesImage_ = false;
  bool broken_ = false;
  bool sawRss_ = false;
  int itemsSeen_ = 0;
  int unplayable_ = 0;
  const char* error_ = "";
};

}  // namespace audio::podcast
