#pragma once

#include <cstddef>
#include <cstdint>

// Reads a user text file (todo list, flashcard deck, quotes) one line at a
// time through a small fixed buffer, so a file of any size costs the same
// RAM. Lines longer than the caller's buffer are cut at a UTF-8 character
// boundary and the rest of the line is skipped; next() reports that.
//
// File is any type with `int read(void* buf, size_t count)` (HalFile on the
// device, a fake in host tests). The reader does not own or close it.
namespace apps {

template <typename File, size_t kChunk = 256>
class LineReader {
 public:
  // startOffset: where the file is already positioned (after a seek), so the
  // offsets reported in Line stay absolute.
  explicit LineReader(File& file, const uint32_t startOffset = 0) : file_(file), position_(startOffset) {}

  struct Line {
    uint32_t offset;  // Byte offset of the line's first character in the file.
    size_t length;    // Bytes stored in the buffer (without the terminator).
    bool truncated;   // The line was longer than the buffer.
  };

  // Copies the next line (without \r\n, NUL-terminated) into out[cap].
  // Returns false at end of file. A UTF-8 BOM at the start is skipped.
  bool next(char* out, const size_t cap, Line& line) {
    if (cap == 0) return false;
    line = {position_, 0, false};
    size_t len = 0;
    bool sawAny = false;
    while (true) {
      int c = get();
      if (c < 0) break;
      sawAny = true;
      if (c == '\n') break;
      if (c == '\r') {
        if (peek() == '\n') get();
        break;
      }
      if (len + 1 < cap) {
        out[len++] = static_cast<char>(c);
      } else {
        line.truncated = true;
      }
    }
    if (!sawAny) {
      out[0] = '\0';
      return false;
    }
    if (line.truncated) len = utf8Boundary(out, len);
    out[len] = '\0';
    if (line.offset == 0 && len >= 3 && static_cast<uint8_t>(out[0]) == 0xEF &&
        static_cast<uint8_t>(out[1]) == 0xBB && static_cast<uint8_t>(out[2]) == 0xBF) {
      for (size_t i = 3; i <= len; ++i) out[i - 3] = out[i];
      len -= 3;
      line.offset = 3;
    }
    line.length = len;
    return true;
  }

  uint32_t position() const { return position_; }

 private:
  File& file_;
  uint8_t buf_[kChunk];
  size_t pos_ = 0;
  size_t end_ = 0;
  uint32_t position_ = 0;
  bool eof_ = false;

  bool fill() {
    if (eof_) return false;
    const int n = file_.read(buf_, kChunk);
    if (n <= 0) {
      eof_ = true;
      return false;
    }
    pos_ = 0;
    end_ = static_cast<size_t>(n);
    return true;
  }

  int get() {
    if (pos_ >= end_ && !fill()) return -1;
    ++position_;
    return buf_[pos_++];
  }

  int peek() {
    if (pos_ >= end_ && !fill()) return -1;
    return buf_[pos_];
  }

  // Length of s[0, len) shortened so it does not end inside a UTF-8 sequence.
  static size_t utf8Boundary(const char* s, size_t len) {
    size_t start = len;
    while (start > 0 && (static_cast<uint8_t>(s[start - 1]) & 0xC0) == 0x80) --start;
    if (start == 0) return len;
    const uint8_t lead = static_cast<uint8_t>(s[start - 1]);
    size_t need = 1;
    if ((lead & 0xE0) == 0xC0) {
      need = 2;
    } else if ((lead & 0xF0) == 0xE0) {
      need = 3;
    } else if ((lead & 0xF8) == 0xF0) {
      need = 4;
    }
    const size_t have = len - (start - 1);
    return have < need ? start - 1 : len;
  }
};

// Trims ASCII spaces and tabs from both ends, in place. Returns the new start.
inline char* trimInPlace(char* s) {
  while (*s == ' ' || *s == '\t') ++s;
  char* end = s;
  while (*end) ++end;
  while (end > s && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
  return s;
}

}  // namespace apps
