#include "CosmosTransit.h"

#include <cstdio>
#include <cstring>

namespace cosmos::transit {
namespace {

void copyToken(char* out, const size_t outSize, const char* value, size_t length) {
  if (length >= outSize) length = outSize - 1;
  std::memcpy(out, value, length);
  out[length] = '\0';
}

char lower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

bool equalsNoCase(const char* a, const char* b) {
  while (*a && *b) {
    if (lower(*a++) != lower(*b++)) return false;
  }
  return *a == *b;
}

int64_t daysFromCivil(int year, const unsigned month, const unsigned day) {
  year -= month <= 2 ? 1 : 0;
  const int era = (year >= 0 ? year : year - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(year - era * 400);
  const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return static_cast<int64_t>(era) * 146097 + static_cast<int64_t>(doe) - 719468;
}

bool readDigits(const char*& p, const char* end, const int count, int& out) {
  out = 0;
  for (int i = 0; i < count; ++i) {
    if (p >= end || *p < '0' || *p > '9') return false;
    out = out * 10 + (*p++ - '0');
  }
  return true;
}

// Whether a comma separated list holds the token, whole.
bool inList(const char* list, const char* token) {
  if (!*token) return false;
  const size_t length = std::strlen(token);
  for (const char* p = list; *p;) {
    const char* end = std::strchr(p, ',');
    const size_t n = end ? static_cast<size_t>(end - p) : std::strlen(p);
    if (n == length && std::memcmp(p, token, n) == 0) return true;
    if (!end) break;
    p = end + 1;
  }
  return false;
}

// A route matches one of the wanted ones exactly, or as its express variant ("FX" for "F"). No wanted routes, or a
// trip the feed gives no route, passes.
bool routeMatches(const char* route, const char* wanted) {
  if (!*wanted || !*route) return true;
  if (inList(wanted, route)) return true;
  const size_t length = std::strlen(route);
  if (length < 2 || route[length - 1] != 'X') return false;
  char plain[40];
  if (length > sizeof(plain)) return false;
  std::memcpy(plain, route, length - 1);
  plain[length - 1] = '\0';
  return inList(wanted, plain);
}

}  // namespace

void Arrivals::add(const int64_t epoch, const char* routeName) {
  if (epoch <= 0) return;
  int at = count;
  while (at > 0 && times[at - 1] > epoch) --at;
  if (at >= kMax) return;
  const int last = count < kMax ? count : kMax - 1;
  for (int i = last; i > at; --i) {
    times[i] = times[i - 1];
    std::memcpy(routes[i], routes[i - 1], sizeof(routes[i]));
  }
  times[at] = epoch;
  copyToken(routes[at], sizeof(routes[at]), routeName ? routeName : "", routeName ? std::strlen(routeName) : 0);
  if (count < kMax) ++count;
}

void describe(const Tally& tally, char* out, const size_t outSize) {
  if (!out || outSize == 0) return;
  int at = std::snprintf(out, outSize, "%u read", static_cast<unsigned>(tally.seen));
  bool first = true;
  const auto part = [&](const unsigned n, const char* what) {
    if (n == 0 || at < 0 || static_cast<size_t>(at) >= outSize) return;
    at += std::snprintf(out + at, outSize - static_cast<size_t>(at), "%s%u %s", first ? ": " : ", ", n, what);
    first = false;
  };
  part(tally.kept, "kept");
  part(tally.keptOther, "the other way");
  part(tally.otherLine, "on other lines");
  part(tally.otherPlatform, "at other platforms");
  part(tally.noTime, "without a time");
  part(tally.past, "already gone");
  part(tally.ending, "ending here");
  part(tally.otherEnd, "bound elsewhere");
}

bool parseIsoTime(const char* text, const size_t length, int64_t& epoch) {
  const char* p = text;
  const char* end = text + length;
  int year, month, day, hour, minute, second;
  if (!readDigits(p, end, 4, year) || p >= end || *p++ != '-' || !readDigits(p, end, 2, month) || p >= end ||
      *p++ != '-' || !readDigits(p, end, 2, day) || p >= end || (*p != 'T' && *p != ' ')) {
    return false;
  }
  ++p;
  if (!readDigits(p, end, 2, hour) || p >= end || *p++ != ':' || !readDigits(p, end, 2, minute)) return false;
  second = 0;
  if (p < end && *p == ':') {
    ++p;
    if (!readDigits(p, end, 2, second)) return false;
  }
  if (p < end && *p == '.') {
    ++p;
    while (p < end && *p >= '0' && *p <= '9') ++p;
  }
  int offsetSeconds = 0;
  if (p < end && (*p == '+' || *p == '-')) {
    const int sign = *p++ == '-' ? -1 : 1;
    int offHour = 0, offMinute = 0;
    if (!readDigits(p, end, 2, offHour)) return false;
    if (p < end && *p == ':') ++p;
    if (p < end && !readDigits(p, end, 2, offMinute)) return false;
    offsetSeconds = sign * (offHour * 3600 + offMinute * 60);
  }
  if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return false;
  epoch = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(day)) * 86400 + hour * 3600 +
          minute * 60 + second - offsetSeconds;
  return true;
}

bool containsNoCase(const char* haystack, const char* needle) {
  if (!needle || !*needle) return true;
  if (!haystack) return false;
  for (const char* start = haystack; *start; ++start) {
    const char* h = start;
    const char* n = needle;
    while (*h && *n && lower(*h) == lower(*n)) {
      ++h;
      ++n;
    }
    if (!*n) return true;
  }
  return false;
}

// ---------------------------------------------------------------- London

bool tflUrl(const char* stopId, char* out, const size_t outSize) {
  if (!stopId || !*stopId) return false;
  const int written = std::snprintf(out, outSize, "https://api.tfl.gov.uk/StopPoint/%s/Arrivals", stopId);
  return written > 0 && static_cast<size_t>(written) < outSize;
}

TflParser::TflParser(const char* line, const char* platform, const char* otherPlatform)
    : json_(JsonCallbacks{this, &TflParser::onKey, &TflParser::onString, nullptr, nullptr, nullptr,
                          &TflParser::onObjectStart, &TflParser::onObjectEnd, nullptr, nullptr}),
      line_(line ? line : ""),
      platform_(platform ? platform : ""),
      otherPlatform_(otherPlatform ? otherPlatform : "") {}

void TflParser::onKey(void* ctx, const char* key, const size_t length) {
  auto* self = static_cast<TflParser*>(ctx);
  copyToken(self->key_, sizeof(self->key_), key, length);
}

void TflParser::onObjectStart(void* ctx) {
  auto* self = static_cast<TflParser*>(ctx);
  if (++self->depth_ == 1) {
    self->lineId_[0] = self->lineName_[0] = self->platformName_[0] = self->direction_[0] = '\0';
    self->expected_ = 0;
  }
}

void TflParser::onString(void* ctx, const char* value, const size_t length) {
  auto* self = static_cast<TflParser*>(ctx);
  if (self->depth_ != 1) return;  // Skip the nested "timing" object.
  if (std::strcmp(self->key_, "lineId") == 0) {
    copyToken(self->lineId_, sizeof(self->lineId_), value, length);
  } else if (std::strcmp(self->key_, "lineName") == 0) {
    copyToken(self->lineName_, sizeof(self->lineName_), value, length);
  } else if (std::strcmp(self->key_, "platformName") == 0) {
    copyToken(self->platformName_, sizeof(self->platformName_), value, length);
  } else if (std::strcmp(self->key_, "direction") == 0) {
    copyToken(self->direction_, sizeof(self->direction_), value, length);
  } else if (std::strcmp(self->key_, "expectedArrival") == 0) {
    parseIsoTime(value, length, self->expected_);
  } else if (std::strcmp(self->key_, "timestamp") == 0 && self->arrivals_.serverTime == 0) {
    parseIsoTime(value, length, self->arrivals_.serverTime);
    self->other_.serverTime = self->arrivals_.serverTime;
  }
}

void TflParser::onObjectEnd(void* ctx) {
  auto* self = static_cast<TflParser*>(ctx);
  if (self->depth_ == 1) {
    const bool lineOk =
        !*self->line_ || equalsNoCase(self->lineId_, self->line_) || equalsNoCase(self->lineName_, self->line_);
    Tally& t = self->tally_;
    if (t.seen < UINT16_MAX) ++t.seen;
    if (!lineOk) {
      ++t.otherLine;
    } else if (self->expected_ <= 0) {
      ++t.noTime;
    } else if (containsNoCase(self->platformName_, self->platform_) ||
               equalsNoCase(self->direction_, self->platform_) ||
               (!self->direction_[0] && *self->word_ && containsNoCase(self->platformName_, self->word_))) {
      ++t.kept;
      self->arrivals_.add(self->expected_, self->lineName_);
    } else if (*self->otherPlatform_ &&
               (containsNoCase(self->platformName_, self->otherPlatform_) ||
                equalsNoCase(self->direction_, self->otherPlatform_) ||
                (!self->direction_[0] && *self->otherWord_ && containsNoCase(self->platformName_, self->otherWord_)))) {
      ++t.keptOther;
      self->other_.add(self->expected_, self->lineName_);
    } else {
      ++t.otherPlatform;
    }
  }
  if (self->depth_ > 0) --self->depth_;
}

// ---------------------------------------------------------------- NYC subway

bool subwayFeedSuffix(const char* route, char* out, const size_t outSize) {
  if (!route || !*route) return false;
  struct Group {
    const char* routes;  // Space-separated, padded: " A C E ".
    const char* feed;
  };
  // As the feeds carry them (4 Dec 2026): the Franklin Av shuttle (FS) rides with the B D F M, the Rockaway Park
  // shuttle (H) with the A C E.
  static const Group kGroups[] = {
      {" A C E H SR ", "-ace"}, {" B D F FX M FS ", "-bdfm"}, {" G ", "-g"},     {" J Z ", "-jz"},
      {" N Q R W ", "-nqrw"},   {" L ", "-l"},                {" SI SIR ", "-si"},
      {" 1 2 3 4 5 6 6X 7 7X GS S ", ""},
  };
  char padded[8];
  const int length = std::snprintf(padded, sizeof(padded), " %s ", route);
  if (length <= 0 || static_cast<size_t>(length) >= sizeof(padded)) return false;
  for (const Group& group : kGroups) {
    if (std::strstr(group.routes, padded)) {
      const int written = std::snprintf(out, outSize, "%s", group.feed);
      return written >= 0 && static_cast<size_t>(written) < outSize;
    }
  }
  return false;
}

bool subwayFeedUrl(const char* route, char* out, const size_t outSize) {
  char suffix[12];
  if (!subwayFeedSuffix(route, suffix, sizeof(suffix))) return false;
  const int written =
      std::snprintf(out, outSize, "https://api-endpoint.mta.info/Dataservice/mtagtfsfeeds/nyct%%2Fgtfs%s", suffix);
  return written > 0 && static_cast<size_t>(written) < outSize;
}

GtfsRtParser::GtfsRtParser(const char* stopIds, const char* routes, const char* otherStopIds, const char* ends,
                           const char* otherEnds) {
  const auto keep = [](char* out, const size_t cap, const char* text) {
    copyToken(out, cap, text ? text : "", text ? std::strlen(text) : 0);
  };
  keep(wantStop_, sizeof(wantStop_), stopIds);
  keep(wantOther_, sizeof(wantOther_), otherStopIds);
  keep(wantRoute_, sizeof(wantRoute_), routes);
  keep(wantEnds_, sizeof(wantEnds_), ends);
  keep(wantOtherEnds_, sizeof(wantOtherEnds_), otherEnds);
  frames_[0] = {Msg::Feed, UINT64_MAX};
  depth_ = 1;
}

void GtfsRtParser::feed(const uint8_t* data, const size_t length) {
  size_t i = 0;
  while (i < length && !error_) {
    // Skip an unwanted field's bytes in one step.
    if (step_ == Step::Bytes && !copyTo_) {
      const uint64_t take = remaining_ < length - i ? remaining_ : length - i;
      i += static_cast<size_t>(take);
      offset_ += take;
      remaining_ -= take;
      if (remaining_ == 0) {
        step_ = Step::Tag;
        popFinished();
      }
      continue;
    }

    const uint8_t byte = data[i++];
    ++offset_;
    switch (step_) {
      case Step::Tag:
      case Step::Varint:
      case Step::Length: {
        if (shift_ >= 64) {
          error_ = true;
          return;
        }
        varint_ |= static_cast<uint64_t>(byte & 0x7F) << shift_;
        shift_ += 7;
        if (byte & 0x80) break;
        const uint64_t value = varint_;
        varint_ = 0;
        shift_ = 0;
        if (step_ == Step::Tag) {
          field_ = static_cast<uint32_t>(value >> 3);
          wire_ = static_cast<uint8_t>(value & 7);
          switch (wire_) {
            case 0:
              step_ = Step::Varint;
              break;
            case 1:
              step_ = Step::Fixed;
              remaining_ = 8;
              break;
            case 2:
              step_ = Step::Length;
              break;
            case 5:
              step_ = Step::Fixed;
              remaining_ = 4;
              break;
            default:
              error_ = true;  // Groups never appear in GTFS-realtime.
              return;
          }
        } else if (step_ == Step::Varint) {
          step_ = Step::Tag;
          onVarint(value);
          popFinished();
        } else {
          onBytesStart(value);
        }
        break;
      }
      case Step::Bytes:
        onByte(byte);
        if (--remaining_ == 0) {
          step_ = Step::Tag;
          onBytesEnd();
          popFinished();
        }
        break;
      case Step::Fixed:
        if (--remaining_ == 0) {
          step_ = Step::Tag;
          popFinished();
        }
        break;
    }
  }
}

void GtfsRtParser::onVarint(const uint64_t value) {
  const Msg msg = parent();
  if (msg == Msg::Header && field_ == 3) {
    arrivals_.serverTime = static_cast<int64_t>(value);
    other_.serverTime = arrivals_.serverTime;
  } else if (msg == Msg::StopTimeEvent && field_ == 2) {
    (inDeparture_ ? departure_ : arrival_) = static_cast<int64_t>(value);
  }
}

void GtfsRtParser::onBytesStart(const uint64_t length) {
  const Msg msg = parent();
  Msg child = Msg::Other;
  copyTo_ = nullptr;
  switch (msg) {
    case Msg::Feed:
      child = field_ == 1 ? Msg::Header : (field_ == 2 ? Msg::Entity : Msg::Other);
      break;
    case Msg::Entity:
      child = field_ == 3 ? Msg::TripUpdate : Msg::Other;
      break;
    case Msg::TripUpdate:
      if (field_ == 1) {
        child = Msg::Trip;
        route_[0] = '\0';
      } else if (field_ == 2) {
        child = Msg::StopTimeUpdate;
        stop_[0] = '\0';
        arrival_ = departure_ = 0;
      }
      break;
    case Msg::Trip:
      if (field_ == 5) {
        copyTo_ = route_;
        copyCap_ = sizeof(route_);
      }
      break;
    case Msg::StopTimeUpdate:
      if (field_ == 4) {
        copyTo_ = stop_;
        copyCap_ = sizeof(stop_);
      } else if (field_ == 2 || field_ == 3) {
        child = Msg::StopTimeEvent;
        inDeparture_ = field_ == 3;
      }
      break;
    default:
      break;
  }

  if (child != Msg::Other) {
    pushMessage(child, length);
    step_ = Step::Tag;
    popFinished();
    return;
  }
  // A string to copy, or a field to skip.
  copyLen_ = 0;
  if (copyTo_) copyTo_[0] = '\0';
  remaining_ = length;
  step_ = Step::Bytes;
  if (remaining_ == 0) {
    step_ = Step::Tag;
    onBytesEnd();
    popFinished();
  }
}

void GtfsRtParser::onByte(const uint8_t byte) {
  if (copyTo_ && copyLen_ + 1 < copyCap_) copyTo_[copyLen_++] = static_cast<char>(byte);
}

void GtfsRtParser::onBytesEnd() {
  if (copyTo_) copyTo_[copyLen_] = '\0';
  copyTo_ = nullptr;
}

void GtfsRtParser::pushMessage(const Msg msg, const uint64_t length) {
  if (depth_ >= kMaxDepth || offset_ + length > frames_[depth_ - 1].end) {
    error_ = true;
    return;
  }
  frames_[depth_++] = {msg, offset_ + length};
}

void GtfsRtParser::popFinished() {
  while (depth_ > 1 && offset_ >= frames_[depth_ - 1].end) {
    const Msg msg = frames_[depth_ - 1].msg;
    --depth_;
    endMessage(msg);
  }
}

void GtfsRtParser::endMessage(const Msg msg) {
  if (msg == Msg::StopTimeUpdate) {
    std::memcpy(lastStop_, stop_, sizeof(lastStop_));
    // Where both directions use one stop_id, the stop is a candidate for both: where the trip ends decides.
    const bool here = inList(wantStop_, stop_);
    const bool there = inList(wantOther_, stop_);
    if (here || there) {
      const int64_t when = arrival_ ? arrival_ : departure_;
      if (tally_.seen < UINT16_MAX) ++tally_.seen;
      if (when <= 0) {
        ++tally_.noTime;
      } else if (arrivals_.serverTime != 0 && when < arrivals_.serverTime - 30) {
        ++tally_.past;
      } else {
        // Kept until the trip's end tells where it ends (and its route, should a feed write the trip last).
        if (here && (pending_[0] == 0 || when < pending_[0])) pending_[0] = when;
        if (there && (pending_[1] == 0 || when < pending_[1])) pending_[1] = when;
      }
    }
  } else if (msg == Msg::TripUpdate) {
    if (pending_[0] != 0 || pending_[1] != 0) {
      if (!routeMatches(route_, wantRoute_)) {
        ++tally_.otherLine;
      } else {
        // The stop's own direction first, then the other: a trip counts once.
        bool placed = false;
        bool ending = false;
        for (int side = 0; side < 2 && !placed; ++side) {
          if (pending_[side] == 0) continue;
          const char* ends = side == 0 ? wantEnds_ : wantOtherEnds_;
          // A trip whose last stop is this one ends here, unless the direction's ends name the stop too (a
          // feed that leaves the terminal out of its trips: the last station before it is the last listed).
          if (*ends ? !inList(ends, lastStop_) : inList(side == 0 ? wantStop_ : wantOther_, lastStop_)) {
            ending = ending || inList(side == 0 ? wantStop_ : wantOther_, lastStop_);
          } else {
            ++(side == 0 ? tally_.kept : tally_.keptOther);
            (side == 0 ? arrivals_ : other_).add(pending_[side], route_);
            placed = true;
          }
        }
        if (!placed) ++(ending ? tally_.ending : tally_.otherEnd);
      }
    }
    pending_[0] = pending_[1] = 0;
    route_[0] = lastStop_[0] = '\0';
  }
}

}  // namespace cosmos::transit
