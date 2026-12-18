#include "AudioConfig.h"

#if CROSSFADE_AUDIO

#include <expat.h>
#include <strings.h>

#include <cctype>
#include <cstdlib>
#include <cstring>
#include <new>

#include "ListenRules.h"
#include "PodcastFeed.h"

namespace audio::podcast {

namespace {

void* (*g_alloc)(size_t) = &malloc;
void* (*g_grow)(void*, size_t) = &realloc;
void (*g_release)(void*) = &free;

void* xmlAlloc(const size_t n) { return g_alloc(n); }
void* xmlGrow(void* p, const size_t n) { return g_grow(p, n); }
void xmlFree(void* p) { g_release(p); }

// "uri local" (expat's namespace form with ' ' as separator) -> the local name; ns gets the URI or "".
const char* split(const char* name, const char*& ns, size_t& nsLen) {
  const char* sp = strrchr(name, ' ');
  if (!sp) {
    ns = "";
    nsLen = 0;
    return name;
  }
  ns = name;
  nsLen = static_cast<size_t>(sp - name);
  return sp + 1;
}

bool nsHas(const char* ns, const size_t nsLen, const char* part) {
  const size_t m = strlen(part);
  for (size_t i = 0; i + m <= nsLen; i++) {
    if (strncasecmp(ns + i, part, m) == 0) return true;
  }
  return false;
}

bool hasNoCase(const char* s, const char* part) { return nsHas(s, strlen(s), part); }

bool isItunes(const char* ns, const size_t len) { return nsHas(ns, len, "itunes.com"); }
bool isMedia(const char* ns, const size_t len) { return nsHas(ns, len, "search.yahoo.com/mrss"); }

const char* attr(const char** attrs, const char* name) {
  for (int i = 0; attrs && attrs[i]; i += 2) {
    const char* ns;
    size_t nsLen;
    const char* local = split(attrs[i], ns, nsLen);
    if (nsLen == 0 && strcmp(local, name) == 0) return attrs[i + 1];
  }
  return nullptr;
}

void copyTrim(char* out, const size_t cap, const char* s) {
  if (cap == 0) return;
  size_t o = 0;
  bool space = false;
  for (; s && *s; s++) {
    const unsigned char c = static_cast<unsigned char>(*s);
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
      space = o > 0;
      continue;
    }
    if (space) {
      if (o + 1 >= cap) break;
      out[o++] = ' ';
      space = false;
    }
    if (o + 1 >= cap) break;
    out[o++] = static_cast<char>(c);
  }
  // Never end inside a UTF-8 sequence: drop a last character that was cut short.
  if (o > 0) {
    size_t k = o - 1;
    while (k > 0 && (static_cast<unsigned char>(out[k]) & 0xC0) == 0x80) k--;
    const unsigned char lead = static_cast<unsigned char>(out[k]);
    const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (o - k < want) o = k;
  }
  out[o] = '\0';
}

int64_t daysFromCivil(int64_t y, const unsigned m, const unsigned d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int64_t>(doe) - 719468;
}

int monthOf(const char* s) {
  static const char* const kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun",
                                        "jul", "aug", "sep", "oct", "nov", "dec"};
  for (int i = 0; i < 12; i++) {
    if (strncasecmp(s, kMonths[i], 3) == 0) return i + 1;
  }
  return 0;
}

const char* skipSpace(const char* p) {
  while (*p == ' ' || *p == '\t' || *p == ',') p++;
  return p;
}

bool readInt(const char*& p, int& out, const int maxDigits) {
  int n = 0;
  int v = 0;
  while (*p >= '0' && *p <= '9' && n < maxDigits) {
    v = v * 10 + (*p - '0');
    p++;
    n++;
  }
  if (n == 0) return false;
  out = v;
  return true;
}

// ISO 8601 ("2026-12-01T10:45:00Z", "+01:00" offsets), which a few feeds put in <pubDate>.
bool parseIso(const char* p, int64_t& out) {
  int y, mo, d, h = 0, mi = 0, s = 0;
  if (!readInt(p, y, 4) || *p++ != '-' || !readInt(p, mo, 2) || *p++ != '-' || !readInt(p, d, 2)) return false;
  if (*p == 'T' || *p == ' ') {
    p++;
    if (!readInt(p, h, 2) || *p++ != ':' || !readInt(p, mi, 2)) return false;
    if (*p == ':') {
      p++;
      readInt(p, s, 2);
      if (*p == '.') {
        p++;
        while (*p >= '0' && *p <= '9') p++;
      }
    }
  }
  int offset = 0;
  if (*p == '+' || *p == '-') {
    const int sign = *p == '-' ? -1 : 1;
    p++;
    int oh = 0, om = 0;
    if (!readInt(p, oh, 2)) return false;
    if (*p == ':') p++;
    readInt(p, om, 2);
    offset = sign * (oh * 3600 + om * 60);
  }
  if (mo < 1 || mo > 12 || d < 1 || d > 31 || h > 23 || mi > 59 || s > 60) return false;
  out = daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400 + h * 3600 + mi * 60 + s - offset;
  return true;
}

}  // namespace

bool parseRfc822(const char* s, int64_t& out) {
  if (!s) return false;
  const char* p = skipSpace(s);
  if (p[0] >= '0' && p[0] <= '9' && p[1] >= '0' && p[1] <= '9' && p[2] >= '0' && p[2] <= '9' && p[3] >= '0' &&
      p[3] <= '9' && p[4] == '-') {
    return parseIso(p, out);
  }
  // Optional day name.
  if (isalpha(static_cast<unsigned char>(*p))) {
    while (isalpha(static_cast<unsigned char>(*p))) p++;
    p = skipSpace(p);
  }
  int day, year, h = 0, mi = 0, sec = 0;
  if (!readInt(p, day, 2)) return false;
  p = skipSpace(p);
  if (*p == '-') p++;
  const int month = monthOf(p);
  if (month == 0) return false;
  while (isalpha(static_cast<unsigned char>(*p))) p++;
  p = skipSpace(p);
  if (*p == '-') p++;
  if (!readInt(p, year, 4)) return false;
  if (year < 100) year += year < 70 ? 2000 : 1900;
  p = skipSpace(p);
  if (*p >= '0' && *p <= '9') {
    if (!readInt(p, h, 2) || *p++ != ':' || !readInt(p, mi, 2)) return false;
    if (*p == ':') {
      p++;
      readInt(p, sec, 2);
    }
  }
  p = skipSpace(p);
  int offset = 0;
  if (*p == '+' || *p == '-') {
    const int sign = *p == '-' ? -1 : 1;
    p++;
    int hhmm = 0;
    const char* q = p;
    if (readInt(p, hhmm, 4)) {
      if (p - q <= 2) hhmm *= 100;  // "+01"
      offset = sign * ((hhmm / 100) * 3600 + (hhmm % 100) * 60);
    }
  } else if (isalpha(static_cast<unsigned char>(*p))) {
    struct Zone {
      const char* name;
      int hours;
    };
    static const Zone kZones[] = {{"EST", -5}, {"EDT", -4}, {"CST", -6}, {"CDT", -5},
                                  {"MST", -7}, {"MDT", -6}, {"PST", -8}, {"PDT", -7}};
    for (const Zone& z : kZones) {
      if (strncasecmp(p, z.name, 3) == 0) offset = z.hours * 3600;
    }
  }
  if (day < 1 || day > 31 || h > 23 || mi > 59 || sec > 60) return false;
  out = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 + h * 3600 + mi * 60 +
        sec - offset;
  return true;
}

uint32_t parseDuration(const char* s) {
  if (!s) return 0;
  const char* p = s;
  while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
  uint32_t parts[3] = {0, 0, 0};
  int n = 0;
  bool digits = false;
  for (; *p; p++) {
    if (*p >= '0' && *p <= '9') {
      if (parts[n] > 100000000u) return 0;
      parts[n] = parts[n] * 10 + static_cast<uint32_t>(*p - '0');
      digits = true;
    } else if (*p == ':') {
      if (!digits || n == 2) return 0;
      n++;
      digits = false;
    } else if (*p == '.' || *p == ',') {
      break;  // fractions of a second
    } else if (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') {
      break;
    } else {
      return 0;
    }
  }
  if (!digits) return 0;
  if (n == 0) return parts[0];
  if (n == 1) return parts[0] * 60 + parts[1];
  return parts[0] * 3600 + parts[1] * 60 + parts[2];
}

Format formatOf(const char* type, const char* url) {
  if (type && type[0]) {
    if (strncasecmp(type, "video/", 6) == 0) return Format::Unknown;
    if (hasNoCase(type, "mpeg") || hasNoCase(type, "mp3")) return Format::Mp3;
    if (hasNoCase(type, "mp4") || hasNoCase(type, "m4a") || hasNoCase(type, "m4b")) return Format::M4a;
  }
  if (!url) return Format::Unknown;
  // The address's own extension (before any query).
  const char* end = url;
  while (*end && *end != '?' && *end != '#') end++;
  const auto endsWith = [&](const char* ext) {
    const size_t m = strlen(ext);
    return static_cast<size_t>(end - url) >= m && strncasecmp(end - m, ext, m) == 0;
  };
  if (endsWith(".mp3")) return Format::Mp3;
  if (endsWith(".m4a") || endsWith(".mp4") || endsWith(".m4b")) return Format::M4a;
  return Format::Unknown;
}

void FeedParser::setAllocator(void* (*alloc)(size_t), void* (*grow)(void*, size_t), void (*release)(void*)) {
  g_alloc = alloc;
  g_grow = grow;
  g_release = release;
}

FeedParser::FeedParser(Episode* slots, const int capacity) : slots_(slots), capacity_(capacity) {
  seq_ = static_cast<uint32_t*>(g_alloc(sizeof(uint32_t) * (capacity > 0 ? capacity : 1)));
  // Without this memory the episodes are kept as before, with no descriptions.
  desc_ = static_cast<char (*)[kDescriptionBytes]>(g_alloc(kDescriptionBytes * static_cast<size_t>(capacity > 0 ? capacity : 1)));
  static const XML_Memory_Handling_Suite kSuite = {&xmlAlloc, &xmlGrow, &xmlFree};
  XML_Parser p = XML_ParserCreate_MM(nullptr, &kSuite, " ");
  parser_ = p;
  if (!p || !seq_ || !slots_) {
    broken_ = true;
    error_ = "out of memory";
    return;
  }
  XML_SetUserData(p, this);
  XML_SetElementHandler(p, &FeedParser::onStart, &FeedParser::onEnd);
  XML_SetCharacterDataHandler(p, &FeedParser::onText);
}

FeedParser::~FeedParser() {
  if (parser_) XML_ParserFree(static_cast<XML_Parser>(parser_));
  if (seq_) g_release(seq_);
  if (desc_) g_release(desc_);
}

bool FeedParser::feed(const char* data, const size_t len) {
  if (broken_ || stopped_) return false;
  if (XML_Parse(static_cast<XML_Parser>(parser_), data, static_cast<int>(len), 0) != XML_STATUS_OK) {
    if (stopped_) return false;  // readNewOnly()'s stop (XML_StopParser): nothing is wrong
    broken_ = true;
    error_ = XML_ErrorString(XML_GetErrorCode(static_cast<XML_Parser>(parser_)));
    return false;
  }
  return !stopped_;
}

bool FeedParser::finish() {
  if (broken_) return false;
  if (stopped_) {
    // readNewOnly(): what was read up to its stop is whole.
    if (!sawRss_) error_ = "not an RSS feed";
    return sawRss_;
  }
  if (XML_Parse(static_cast<XML_Parser>(parser_), "", 0, 1) != XML_STATUS_OK) {
    broken_ = true;
    error_ = XML_ErrorString(XML_GetErrorCode(static_cast<XML_Parser>(parser_)));
    return false;
  }
  if (!sawRss_) {
    error_ = "not an RSS feed";
    return false;
  }
  return true;
}

void FeedParser::onStart(void* self, const char* name, const char** attrs) {
  static_cast<FeedParser*>(self)->start(name, attrs);
}
void FeedParser::onEnd(void* self, const char* name) { static_cast<FeedParser*>(self)->end(name); }
void FeedParser::onText(void* self, const char* s, const int len) { static_cast<FeedParser*>(self)->text(s, len); }

void FeedParser::start(const char* name, const char** attrs) {
  depth_++;
  const char* ns;
  size_t nsLen;
  const char* local = split(name, ns, nsLen);
  const bool plain = nsLen == 0;
  if (depth_ == 1) {
    sawRss_ = plain && strcmp(local, "rss") == 0;
    return;
  }
  if (plain && channelDepth_ < 0 && strcmp(local, "channel") == 0) {
    channelDepth_ = depth_;
    return;
  }
  if (channelDepth_ < 0) return;
  const auto collect = [&](const Field f) {
    field_ = f;
    bufLen_ = 0;
    buf_[0] = '\0';
  };
  if (itemDepth_ < 0) {
    // An element inside the show's description (keepShowDescription()): its text goes on, a space apart.
    if (isDescription(field_)) {
      readPlain_.push(" ", 1);
      return;
    }
    if (plain && strcmp(local, "item") == 0 && depth_ == channelDepth_ + 1) {
      itemDepth_ = depth_;
      cur_ = Episode{};
      guid_[0] = '\0';
      curDesc_[0] = '\0';
      curDescFrom_ = Field::None;
      return;
    }
    if (depth_ == channelDepth_ + 1) {
      if (plain && strcmp(local, "title") == 0) {
        collect(Field::ShowTitle);
      } else if (isItunes(ns, nsLen) && strcmp(local, "author") == 0) {
        collect(Field::ShowAuthor);
      } else if (isItunes(ns, nsLen) && strcmp(local, "image") == 0) {
        const char* href = attr(attrs, "href");
        if (href && href[0]) {
          copyTrim(show_.artwork, sizeof(show_.artwork), href);
          haveItunesImage_ = true;
        }
      } else if (plain && strcmp(local, "image") == 0) {
        imageDepth_ = depth_;
      } else if (showDesc_ &&
                 ((isItunes(ns, nsLen) && (strcmp(local, "summary") == 0 || strcmp(local, "subtitle") == 0)) ||
                  (plain && strcmp(local, "description") == 0))) {
        field_ = plain ? Field::Description : strcmp(local, "summary") == 0 ? Field::Summary : Field::Subtitle;
        readPlain_.reset();
      }
    } else if (imageDepth_ > 0 && depth_ == imageDepth_ + 1 && plain && strcmp(local, "url") == 0) {
      collect(Field::ImageUrl);
    }
    return;
  }
  if (depth_ != itemDepth_ + 1) {
    // An element inside a description (XHTML not wrapped in CDATA): its text goes on, a space apart.
    if (isDescription(field_)) readPlain_.push(" ", 1);
    return;
  }
  if (plain && strcmp(local, "title") == 0) {
    collect(Field::Title);
  } else if (isItunes(ns, nsLen) && strcmp(local, "title") == 0) {
    collect(Field::ItunesTitle);
  } else if (plain && strcmp(local, "guid") == 0) {
    collect(Field::Guid);
  } else if (plain && strcmp(local, "pubDate") == 0) {
    collect(Field::PubDate);
  } else if (isItunes(ns, nsLen) && strcmp(local, "duration") == 0) {
    collect(Field::Duration);
  } else if ((isItunes(ns, nsLen) && (strcmp(local, "summary") == 0 || strcmp(local, "subtitle") == 0)) ||
             (plain && strcmp(local, "description") == 0)) {
    // Read through PlainText as it arrives (HTML, and long): not into buf_.
    field_ = plain ? Field::Description : strcmp(local, "summary") == 0 ? Field::Summary : Field::Subtitle;
    readPlain_.reset();
  } else if ((plain && strcmp(local, "enclosure") == 0) || (isMedia(ns, nsLen) && strcmp(local, "content") == 0)) {
    if (cur_.format != Format::Unknown) return;  // the first playable one counts
    const char* url = attr(attrs, "url");
    const char* type = attr(attrs, "type");
    const char* length = attr(attrs, plain ? "length" : "fileSize");
    if (!url || !url[0]) return;
    const Format f = formatOf(type, url);
    if (f == Format::Unknown) return;
    cur_.format = f;
    copyTrim(cur_.url, sizeof(cur_.url), url);
    copyTrim(cur_.type, sizeof(cur_.type), type ? type : "");
    cur_.sizeBytes = length ? static_cast<uint32_t>(strtoul(length, nullptr, 10)) : 0;
  }
}

void FeedParser::text(const char* s, const int len) {
  if (field_ == Field::None) return;
  if (isDescription(field_)) {
    if (len > 0) readPlain_.push(s, static_cast<size_t>(len));
    return;
  }
  for (int i = 0; i < len && bufLen_ + 1 < sizeof(buf_); i++) buf_[bufLen_++] = s[i];
  buf_[bufLen_] = '\0';
}

void FeedParser::end(const char*) {
  // The show's own description (keepShowDescription()), by the same preference as an episode's.
  if (isDescription(field_) && itemDepth_ < 0 && depth_ == channelDepth_ + 1) {
    readPlain_.finish();
    if (showDesc_ && readDesc_[0] && (!showDesc_[0] || field_ > showDescFrom_)) {
      memcpy(showDesc_, readDesc_, sizeof(readDesc_));
      showDescFrom_ = field_;
    }
    field_ = Field::None;
  }
  // Its own end tag only: a description written as XHTML has elements of its own inside.
  if (isDescription(field_) && depth_ == itemDepth_ + 1) {
    // The plain summary is wanted most, then the description, then the subtitle; an empty one replaces nothing.
    readPlain_.finish();
    if (readDesc_[0] && (!curDesc_[0] || field_ > curDescFrom_)) {
      memcpy(curDesc_, readDesc_, sizeof(curDesc_));
      curDescFrom_ = field_;
    }
    field_ = Field::None;
  }
  if (field_ != Field::None && !isDescription(field_)) {
    char v[sizeof(buf_)];
    copyTrim(v, sizeof(v), buf_);
    switch (field_) {
      case Field::ShowTitle:
        copyTrim(show_.title, sizeof(show_.title), v);
        break;
      case Field::ShowAuthor:
        copyTrim(show_.author, sizeof(show_.author), v);
        break;
      case Field::ImageUrl:
        if (!haveItunesImage_) copyTrim(show_.artwork, sizeof(show_.artwork), v);
        break;
      case Field::Title:
        copyTrim(cur_.title, sizeof(cur_.title), v);
        break;
      case Field::ItunesTitle:
        if (!cur_.title[0]) copyTrim(cur_.title, sizeof(cur_.title), v);
        break;
      case Field::Guid:
        copyTrim(guid_, sizeof(guid_), v);
        break;
      case Field::PubDate: {
        int64_t t = 0;
        if (parseRfc822(v, t)) cur_.published = t;
        break;
      }
      case Field::Duration:
        cur_.durationS = parseDuration(v);
        break;
      case Field::Subtitle:
      case Field::Description:
      case Field::Summary:
      case Field::None:
        break;
    }
    field_ = Field::None;
  }
  if (itemDepth_ >= 0 && depth_ == itemDepth_) {
    itemDone();
    itemDepth_ = -1;
  } else if (imageDepth_ >= 0 && depth_ == imageDepth_) {
    imageDepth_ = -1;
  } else if (channelDepth_ >= 0 && depth_ == channelDepth_) {
    channelDepth_ = -2;  // a second <channel> is not read
  }
  depth_--;
}

void FeedParser::itemDone() {
  if (stopped_) return;  // the rest of the piece that held the stop
  itemsSeen_++;
  if (newOnly_ && order_ == Order::Unknown) judgeOrder(cur_.published);
  if (cur_.format == Format::Unknown || !cur_.url[0]) {
    unplayable_++;
  } else {
    cur_.id = rules::hashText(guid_[0] ? guid_ : cur_.url);
    if (cur_.id == 0) cur_.id = 1;
    if (!cur_.title[0]) copyTrim(cur_.title, sizeof(cur_.title), "Episode");
    if (newOnly_ && firstKnownSeq_ == 0 && isKnown(cur_)) firstKnownSeq_ = static_cast<uint32_t>(itemsSeen_);
    keep(cur_, static_cast<uint32_t>(itemsSeen_));
  }
  // rc3: newest first: stop at the first known item (it and what came after it go), or with `capacity` kept.
  if (newOnly_ && order_ == Order::NewestFirst) {
    if (firstKnownSeq_ > 0) {
      stopNow(firstKnownSeq_);
    } else if (count_ >= capacity_) {
      stopNow(0);
    }
  }
}

uint32_t titleKey(const char* title) { return title && title[0] ? rules::hashText(title) | 1u : 0; }

void FeedParser::readNewOnly(const Known* known, const int count) {
  newOnly_ = true;
  known_ = known;
  knownCount_ = known ? count : 0;
}

bool FeedParser::isKnown(const Episode& e) const {
  if (e.published == 0) return false;
  const uint32_t t = titleKey(e.title);
  for (int i = 0; i < knownCount_; i++) {
    const Known& k = known_[i];
    if (k.published == e.published && (k.id == e.id || (t != 0 && k.titleKey == t))) return true;
  }
  return false;
}

// The first kOrderItems items, in the feed's order: each dated, none newer than the one before.
void FeedParser::judgeOrder(const int64_t published) {
  if (published <= 0) {
    order_ = Order::Undated;
    return;
  }
  if (orderSeen_ > 0 && published > orderLast_) {
    order_ = Order::OlderFirst;
    return;
  }
  orderLast_ = published;
  if (++orderSeen_ >= kOrderItems) order_ = Order::NewestFirst;
}

void FeedParser::stopNow(const uint32_t fromSeq) {
  if (fromSeq > 0) {
    int w = 0;
    for (int i = 0; i < count_; i++) {
      if (seq_[i] >= fromSeq) continue;
      if (w != i) {
        slots_[w] = slots_[i];
        seq_[w] = seq_[i];
        if (desc_) memcpy(desc_[w], desc_[i], kDescriptionBytes);
      }
      w++;
    }
    count_ = w;
  }
  stopped_ = true;
  stopAtSeq_ = fromSeq;
  XML_StopParser(static_cast<XML_Parser>(parser_), XML_FALSE);
}

int FeedParser::newCount() const {
  int n = 0;
  for (int i = 0; i < count_; i++) {
    bool had = false;
    for (int k = 0; k < knownCount_ && !had; k++) had = known_[k].id == slots_[i].id;
    n += had ? 0 : 1;
  }
  return n;
}

void FeedParser::keep(const Episode& e, const uint32_t seq) {
  for (int i = 0; i < count_; i++) {
    if (slots_[i].id == e.id) return;  // the same episode twice
  }
  // Newer first; without dates, the feed's own order (newest first by custom).
  const auto before = [&](const int i) {
    if (e.published != slots_[i].published) return e.published > slots_[i].published;
    return seq < seq_[i];
  };
  int at = count_;
  while (at > 0 && before(at - 1)) at--;
  if (count_ == capacity_) {
    if (at >= capacity_) return;  // older than everything kept
    count_--;                     // the oldest goes
  }
  for (int i = count_; i > at; i--) {
    slots_[i] = slots_[i - 1];
    seq_[i] = seq_[i - 1];
  }
  if (desc_) {
    if (count_ > at) memmove(desc_[at + 1], desc_[at], kDescriptionBytes * static_cast<size_t>(count_ - at));
    memcpy(desc_[at], curDesc_, kDescriptionBytes);
  }
  slots_[at] = e;
  seq_[at] = seq;
  count_++;
}

}  // namespace audio::podcast

#endif  // CROSSFADE_AUDIO
