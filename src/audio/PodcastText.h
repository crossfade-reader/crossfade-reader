#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// An episode's description as plain text. Feeds give it as HTML more often than not ("<p>In this episode&nbsp;...
// <a href=...>"), and as much as 100 KB of it. PlainText takes the text as it arrives from the XML parser, in pieces
// of any size, and keeps a short plain version: tags dropped (a block tag or <br> becomes a space), the text of
// <script> and <style> dropped, character references read ("&amp;", "&#8217;", "&#x2014;", the common names),
// white space collapsed to single spaces, and the whole cut at the buffer's size on a UTF-8 boundary with "…" at
// the cut. No Arduino: host-tested in test/audio_engine/PodcastTest.cpp.
namespace audio::podcast {

// What is kept of one description, the NUL included.
constexpr size_t kDescriptionBytes = 1500;

class PlainText {
 public:
  // out: room for cap bytes (NUL included); cap at least 8.
  PlainText(char* out, const size_t cap) : out_(out), cap_(cap) { reset(); }

  void reset() {
    len_ = 0;
    state_ = State::Text;
    pendingSpace_ = false;
    truncated_ = false;
    skipText_ = false;
    tagLen_ = 0;
    tagNamed_ = false;
    quote_ = 0;
    entLen_ = 0;
    if (cap_) out_[0] = '\0';
  }

  void push(const char* s, const size_t n) {
    for (size_t i = 0; i < n && !truncated_; i++) take(s[i]);
  }

  // The text has ended: closes the string. Call once; reset() starts another.
  void finish() {
    if (state_ == State::Entity) flushEntity();
    if (state_ == State::Lt) emit('<');
    state_ = State::Text;
    // Never end inside a UTF-8 sequence.
    if (len_ > 0) {
      size_t k = len_ - 1;
      while (k > 0 && (static_cast<unsigned char>(out_[k]) & 0xC0) == 0x80) k--;
      const unsigned char lead = static_cast<unsigned char>(out_[k]);
      const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
      if (len_ - k < want) len_ = k;
    }
    while (len_ > 0 && out_[len_ - 1] == ' ') len_--;
    if (truncated_ && len_ + 3 < cap_) {
      memcpy(out_ + len_, "\xE2\x80\xA6", 3);  // "…"
      len_ += 3;
    }
    if (cap_) out_[len_] = '\0';
  }

  bool truncated() const { return truncated_; }
  size_t length() const { return len_; }

 private:
  enum class State : uint8_t { Text, Lt, Tag, Entity };

  static bool isSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }
  static char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
  static bool isAlnum(const char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
  }

  // One byte of plain text out. Three bytes stay free for the "…" of a cut.
  void emit(const char c) {
    if (skipText_ || truncated_) return;
    if (isSpace(c)) {
      pendingSpace_ = len_ > 0;
      return;
    }
    const size_t need = pendingSpace_ ? 2 : 1;
    if (cap_ < 5 || len_ + need > cap_ - 4) {
      truncated_ = true;
      return;
    }
    if (pendingSpace_) out_[len_++] = ' ';
    pendingSpace_ = false;
    out_[len_++] = c;
  }

  void emitCodepoint(uint32_t cp) {
    if (cp == 0xA0 || cp < 0x20 || cp == 0x2028 || cp == 0x2029) {  // no-break space, controls, line separators
      emit(' ');
      return;
    }
    if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    // A whole character or none: a cut never leaves half of one.
    const size_t bytes = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
    if (!skipText_ && (cap_ < 5 || len_ + bytes + (pendingSpace_ ? 1 : 0) > cap_ - 4)) {
      truncated_ = true;
      return;
    }
    if (cp < 0x80) {
      emit(static_cast<char>(cp));
    } else if (cp < 0x800) {
      emit(static_cast<char>(0xC0 | (cp >> 6)));
      emit(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      emit(static_cast<char>(0xE0 | (cp >> 12)));
      emit(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      emit(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      emit(static_cast<char>(0xF0 | (cp >> 18)));
      emit(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      emit(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      emit(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }

  // "&name" that turned out not to be a reference: as it was written.
  void flushEntity() {
    state_ = State::Text;
    emit('&');
    for (size_t i = 0; i < entLen_; i++) emit(ent_[i]);
    entLen_ = 0;
  }

  void endEntity() {
    ent_[entLen_] = '\0';
    state_ = State::Text;
    uint32_t cp = 0;
    bool known = false;
    if (ent_[0] == '#') {
      const bool hex = ent_[1] == 'x' || ent_[1] == 'X';
      const char* p = ent_ + (hex ? 2 : 1);
      known = *p != '\0';
      for (; *p; p++) {
        const char c = lower(*p);
        int v = -1;
        if (c >= '0' && c <= '9') v = c - '0';
        if (hex && c >= 'a' && c <= 'f') v = c - 'a' + 10;
        if (v < 0 || cp > 0x10FFFF) {
          known = false;
          break;
        }
        cp = cp * (hex ? 16 : 10) + static_cast<uint32_t>(v);
      }
    } else {
      struct Named {
        const char* name;
        uint32_t cp;
      };
      static const Named kNamed[] = {
          {"amp", '&'},      {"lt", '<'},        {"gt", '>'},        {"quot", '"'},     {"apos", '\''},
          {"nbsp", 0xA0},    {"mdash", 0x2014},  {"ndash", 0x2013},  {"hellip", 0x2026}, {"rsquo", 0x2019},
          {"lsquo", 0x2018}, {"rdquo", 0x201D},  {"ldquo", 0x201C},  {"bull", 0x2022},   {"middot", 0xB7},
          {"copy", 0xA9},    {"reg", 0xAE},      {"trade", 0x2122},  {"deg", 0xB0},      {"euro", 0x20AC},
          {"pound", 0xA3},   {"eacute", 0xE9},   {"egrave", 0xE8},   {"agrave", 0xE0},   {"aacute", 0xE1},
          {"uuml", 0xFC},    {"ouml", 0xF6},     {"auml", 0xE4},     {"szlig", 0xDF},    {"ntilde", 0xF1},
          {"ccedil", 0xE7},  {"iacute", 0xED},   {"oacute", 0xF3},   {"uacute", 0xFA},   {"laquo", 0xAB},
          {"raquo", 0xBB},   {"shy", 0},
      };
      for (const Named& n : kNamed) {
        if (strcmp(ent_, n.name) == 0) {
          if (n.cp == 0) {  // soft hyphen: nothing
            entLen_ = 0;
            return;
          }
          cp = n.cp;
          known = true;
          break;
        }
      }
    }
    if (!known) {
      flushEntity();
      emit(';');
      return;
    }
    entLen_ = 0;
    emitCodepoint(cp);
  }

  void endTag() {
    state_ = State::Text;
    tag_[tagLen_] = '\0';
    const char* name = tag_[0] == '/' ? tag_ + 1 : tag_;
    if (strcmp(name, "script") == 0 || strcmp(name, "style") == 0) {
      skipText_ = tag_[0] != '/';
      return;
    }
    static const char* const kBreaks[] = {"p",  "br", "div", "li", "ul", "ol", "tr", "td", "th", "table",
                                          "h1", "h2", "h3",  "h4", "h5", "h6", "hr", "blockquote", "section",
                                          "article", "dd", "dt", "pre"};
    for (const char* b : kBreaks) {
      if (strcmp(name, b) == 0) {
        pendingSpace_ = len_ > 0;
        return;
      }
    }
  }

  void take(const char c) {
    switch (state_) {
      case State::Text:
        if (c == '<') {
          state_ = State::Lt;
        } else if (c == '&') {
          state_ = State::Entity;
          entLen_ = 0;
        } else {
          emit(c);
        }
        return;
      case State::Lt:
        // A tag starts with a letter, '/', '!' or '?'. Anything else was a plain "<" ("3 < 4").
        if (isAlnum(c) || c == '/' || c == '!' || c == '?') {
          state_ = State::Tag;
          tagLen_ = 0;
          tagNamed_ = false;
          quote_ = 0;
          takeTag(c);
        } else {
          state_ = State::Text;
          emit('<');
          take(c);
        }
        return;
      case State::Tag:
        takeTag(c);
        return;
      case State::Entity:
        if (c == ';') {
          endEntity();
        } else if ((isAlnum(c) || (c == '#' && entLen_ == 0)) && entLen_ + 1 < sizeof(ent_)) {
          ent_[entLen_++] = c;
        } else {
          flushEntity();
          take(c);
        }
        return;
    }
  }

  void takeTag(const char c) {
    if (quote_) {
      if (c == quote_) quote_ = 0;
      return;
    }
    if (c == '>') {
      endTag();
      return;
    }
    if (!tagNamed_) {
      if (isAlnum(c) || (c == '/' && tagLen_ == 0)) {
        if (tagLen_ + 1 < sizeof(tag_)) tag_[tagLen_++] = lower(c);
        return;
      }
      tagNamed_ = true;  // the name has ended: attributes follow
    }
    if (c == '"' || c == '\'') quote_ = c;
  }

  char* out_;
  size_t cap_;
  size_t len_ = 0;
  State state_ = State::Text;
  bool pendingSpace_ = false;
  bool truncated_ = false;
  bool skipText_ = false;  // inside <script> or <style>
  char tag_[12] = {};
  size_t tagLen_ = 0;
  bool tagNamed_ = false;
  char quote_ = 0;
  char ent_[12] = {};
  size_t entLen_ = 0;
};

// The whole of `html` at once.
inline void plainText(const char* html, char* out, const size_t cap) {
  PlainText p(out, cap);
  if (html) p.push(html, strlen(html));
  p.finish();
}

}  // namespace audio::podcast
