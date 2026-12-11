#include "TransitStations.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cosmos::transit {
namespace {

constexpr int kMaxLine = 480;  // stnfile.py's longest line is under 400 bytes
constexpr int kMaxFields = 7;

// The file's lines, one at a time, through one buffer.
class Lines {
 public:
  Lines(const ByteSource& source, const uint32_t from) : source_(source), next_(from), base_(from) {}

  // The next line (without its line end, NUL-terminated in place) and where it starts. False at the end or on an
  // error (failed() tells which).
  bool next(char*& line, uint32_t& offset) {
    for (;;) {
      for (int i = at_; i < length_; ++i) {
        if (buffer_[i] != '\n') continue;
        buffer_[i] = '\0';
        line = buffer_ + at_;
        offset = base_ + static_cast<uint32_t>(at_);
        at_ = i + 1;
        return true;
      }
      if (ended_) {
        if (at_ >= length_) return false;
        // A last line without a line end.
        buffer_[length_] = '\0';
        line = buffer_ + at_;
        offset = base_ + static_cast<uint32_t>(at_);
        at_ = length_;
        return true;
      }
      // Keep the unfinished line, read on behind it.
      const int rest = length_ - at_;
      if (rest >= kMaxLine) {
        failed_ = true;  // not a station list's line
        return false;
      }
      std::memmove(buffer_, buffer_ + at_, static_cast<size_t>(rest));
      base_ += static_cast<uint32_t>(at_);
      at_ = 0;
      length_ = rest;
      const int got = source_.read ? source_.read(source_.context, next_, buffer_ + length_, kSize - length_) : -1;
      if (got < 0) {
        failed_ = true;
        return false;
      }
      if (got == 0) ended_ = true;
      next_ += static_cast<uint32_t>(got);
      length_ += got;
    }
  }
  bool failed() const { return failed_; }

 private:
  static constexpr int kSize = 1024;
  const ByteSource& source_;
  uint32_t next_;      // the source offset to read from next
  uint32_t base_;      // the source offset of buffer_[0]
  char buffer_[kSize + 1];
  int at_ = 0;
  int length_ = 0;
  bool ended_ = false;
  bool failed_ = false;
};

// Splits a line at its tabs, in place; returns the field count (at most kMaxFields).
int split(char* line, char* fields[kMaxFields]) {
  int n = 0;
  fields[n++] = line;
  for (char* p = line; *p && n < kMaxFields; ++p) {
    if (*p == '\t') {
      *p = '\0';
      fields[n++] = p + 1;
    }
  }
  return n;
}

void copy(char* out, const size_t cap, const char* text) { std::snprintf(out, cap, "%s", text ? text : ""); }

// Every word of the query starts a word of the key.
bool wordsMatch(const char* key, const char* query) {
  for (const char* q = query; *q;) {
    const char* qEnd = std::strchr(q, ' ');
    const size_t n = qEnd ? static_cast<size_t>(qEnd - q) : std::strlen(q);
    bool found = false;
    for (const char* k = key; *k && !found;) {
      if (std::strncmp(k, q, n) == 0) found = true;
      const char* space = std::strchr(k, ' ');
      if (!space) break;
      k = space + 1;
    }
    if (!found) return false;
    if (!qEnd) break;
    q = qEnd + 1;
  }
  return true;
}

void fillRow(StationRow& row, const uint32_t offset, char* fields[kMaxFields]) {
  row = StationRow{};
  row.offset = offset;
  copy(row.name, sizeof(row.name), fields[1]);
  copy(row.marks, sizeof(row.marks), fields[5]);
}

// One pass over the S lines: fn(offset, fields) for each. False when the source fails or is no list.
template <typename Fn>
bool eachStation(const ByteSource& source, Fn fn) {
  Lines lines(source, 0);
  char* line = nullptr;
  uint32_t offset = 0;
  if (!lines.next(line, offset) || std::strncmp(line, "CFSTN\t1\t", 8) != 0) return false;
  while (lines.next(line, offset)) {
    if (line[0] != 'S' || line[1] != '\t') continue;
    char* fields[kMaxFields];
    if (split(line, fields) != 7) continue;
    fn(offset, fields);
  }
  return !lines.failed();
}

}  // namespace

bool readListHeader(const ByteSource& source, ListHeader& out) {
  out = ListHeader{};
  Lines lines(source, 0);
  char* line = nullptr;
  uint32_t offset = 0;
  if (!lines.next(line, offset)) return false;
  char* fields[kMaxFields];
  if (split(line, fields) != 5 || std::strcmp(fields[0], "CFSTN") != 0 || std::strcmp(fields[1], "1") != 0) {
    return false;
  }
  copy(out.key, sizeof(out.key), fields[2]);
  copy(out.built, sizeof(out.built), fields[3]);
  out.stations = static_cast<uint32_t>(std::strtoul(fields[4], nullptr, 10));
  return true;
}

void foldQuery(const char* typed, char* out, const size_t cap) {
  size_t n = 0;
  bool space = false;
  for (const char* p = typed; p && *p && n + 1 < cap; ++p) {
    char c = *p;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      if (space && n > 0) out[n++] = ' ';
      space = false;
      if (n + 1 < cap) out[n++] = c;
    } else {
      space = true;
    }
  }
  if (cap > 0) out[n] = '\0';
}

int searchStations(const ByteSource& source, const char* query, const int skip, StationRow* out, const int max,
                   int* total) {
  const size_t length = std::strlen(query);
  // Two passes over the file: the names that start with the query, then the other matches, so the first group's
  // size need not be known before the second is placed.
  int seen = 0;
  int filled = 0;
  for (int pass = 0; pass < 2; ++pass) {
    const bool ok = eachStation(source, [&](const uint32_t offset, char* fields[kMaxFields]) {
      const char* key = fields[6];
      const bool starts = std::strncmp(key, query, length) == 0;
      if (pass == 0 ? !starts : (starts || !wordsMatch(key, query))) return;
      if (seen >= skip && filled < max) fillRow(out[filled++], offset, fields);
      ++seen;
    });
    if (!ok) return -1;
    if (length == 0) break;  // every station already matched
  }
  if (total) *total = seen;
  return filled;
}

int nearestStations(const ByteSource& source, const float latitude, const float longitude, StationRow* out,
                    const int max) {
  int n = 0;
  // Flat-earth distance is enough to order the stations of one system.
  const float cosLat = std::cos(latitude * 0.017453292f);
  const bool ok = eachStation(source, [&](const uint32_t offset, char* fields[kMaxFields]) {
    if (!*fields[3] || !*fields[4]) return;
    const float dLat = (std::strtof(fields[3], nullptr) - latitude) * 111.2f;
    const float dLon = (std::strtof(fields[4], nullptr) - longitude) * 111.2f * cosLat;
    const float d2 = dLat * dLat + dLon * dLon;
    int at = n;
    while (at > 0 && out[at - 1].km > d2) --at;
    if (at >= max) return;
    const int last = n < max ? n : max - 1;
    for (int i = last; i > at; --i) out[i] = out[i - 1];
    fillRow(out[at], offset, fields);
    out[at].km = d2;  // squared while sorting
    if (n < max) ++n;
  });
  if (!ok) return -1;
  for (int i = 0; i < n; ++i) out[i].km = std::sqrt(out[i].km);
  return n;
}

namespace {

// Walks a station's lines from its S line: onLine(index, fields) and onDirection(lineIndex, index, fields).
template <typename OnStation, typename OnLine, typename OnDirection>
bool walkStation(const ByteSource& source, const uint32_t offset, OnStation onStation, OnLine onLine,
                 OnDirection onDirection) {
  Lines lines(source, offset);
  char* line = nullptr;
  uint32_t at = 0;
  if (!lines.next(line, at) || line[0] != 'S' || line[1] != '\t') return false;
  char* fields[kMaxFields];
  if (split(line, fields) != 7) return false;
  onStation(fields);
  int lineIndex = -1;
  int direction = 0;
  while (lines.next(line, at)) {
    if (line[0] == 'L' && line[1] == '\t') {
      if (split(line, fields) != 5) return false;
      ++lineIndex;
      direction = 0;
      if (!onLine(lineIndex, fields)) return true;
    } else if (line[0] == 'D' && line[1] == '\t' && lineIndex >= 0) {
      if (split(line, fields) != 6) return false;
      if (!onDirection(lineIndex, direction++, fields)) return true;
    } else {
      break;  // the next station
    }
  }
  return !lines.failed();
}

}  // namespace

bool readStation(const ByteSource& source, const uint32_t offset, StationInfo& out) {
  out = StationInfo{};
  return walkStation(
      source, offset,
      [&](char* fields[kMaxFields]) {
        copy(out.name, sizeof(out.name), fields[1]);
        copy(out.id, sizeof(out.id), fields[2]);
      },
      [&](int, char*[kMaxFields]) {
        if (out.lines < 255) ++out.lines;
        return true;
      },
      [](int, int, char*[kMaxFields]) { return true; });
}

bool readLine(const ByteSource& source, const uint32_t offset, const int line, LineInfo& out) {
  out = LineInfo{};
  bool found = false;
  const bool ok = walkStation(
      source, offset, [](char*[kMaxFields]) {},
      [&](const int index, char* fields[kMaxFields]) {
        if (index > line) return false;
        if (index == line) {
          found = true;
          copy(out.id, sizeof(out.id), fields[1]);
          copy(out.mark, sizeof(out.mark), fields[2]);
          copy(out.name, sizeof(out.name), fields[3]);
          copy(out.feed, sizeof(out.feed), fields[4]);
        }
        return true;
      },
      [&](const int index, int, char*[kMaxFields]) {
        if (index == line && out.directions < 255) ++out.directions;
        return true;
      });
  return ok && found;
}

bool readDirection(const ByteSource& source, const uint32_t offset, const int line, const int direction,
                   DirectionInfo& out) {
  out = DirectionInfo{};
  bool found = false;
  const bool ok = walkStation(
      source, offset, [](char*[kMaxFields]) {}, [&](const int index, char*[kMaxFields]) { return index <= line; },
      [&](const int index, const int d, char* fields[kMaxFields]) {
        if (index != line || d != direction) return true;
        found = true;
        copy(out.code, sizeof(out.code), fields[1]);
        copy(out.label, sizeof(out.label), fields[2]);
        copy(out.detail, sizeof(out.detail), fields[3]);
        copy(out.match, sizeof(out.match), fields[4]);
        copy(out.ends, sizeof(out.ends), fields[5]);
        return false;
      });
  return ok && found;
}

}  // namespace cosmos::transit
