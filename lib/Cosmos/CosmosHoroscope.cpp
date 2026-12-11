#include "CosmosHoroscope.h"

#include <CosmosTransit.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cosmos::horoscope {
namespace {

// Copies a value, cut at a UTF-8 boundary to fit.
void copyCapped(char* out, const size_t outSize, const char* value, size_t length) {
  if (length >= outSize) {
    length = outSize - 1;
    while (length > 0 && (static_cast<unsigned char>(value[length]) & 0xC0) == 0x80) --length;
  }
  std::memcpy(out, value, length);
  out[length] = '\0';
}

// Writes text as a JSON string body (no quotes), escaping what JSON needs.
bool appendJsonString(const char* text, char*& out, const char* end) {
  for (const unsigned char* p = reinterpret_cast<const unsigned char*>(text); *p; ++p) {
    const bool escape = *p == '"' || *p == '\\';
    if (*p < 0x20) continue;  // Control characters have no place in a city name.
    if (out + (escape ? 2 : 1) >= end) return false;
    if (escape) *out++ = '\\';
    *out++ = static_cast<char>(*p);
  }
  *out = '\0';
  return true;
}

// Appends one tag to a comma-separated list; a tag that does not fit whole
// (or holds a comma) is left out.
void appendTag(char* list, const size_t listSize, const char* tag, const size_t length) {
  if (length == 0 || std::memchr(tag, ',', length)) return;
  const size_t used = std::strlen(list);
  const size_t need = used + (used ? 1 : 0) + length;
  if (need >= listSize) return;
  char* out = list + used;
  if (used) *out++ = ',';
  std::memcpy(out, tag, length);
  out[length] = '\0';
}

}  // namespace

bool requestBody(const Birth& birth, const char* date, char* out, const size_t outSize) {
  if (!birth.complete() || !date || !out || outSize < 64) return false;
  const bool timeKnown = birth.hour >= 0 && birth.hour <= 23 && birth.minute <= 59;
  int written = std::snprintf(out, outSize,
                              "{\"birth\":{\"year\":%u,\"month\":%u,\"day\":%u,\"hour\":%d,\"minute\":%u,\"city\":\"",
                              birth.year, birth.month, birth.day, timeKnown ? birth.hour : 12,
                              timeKnown ? birth.minute : 0);
  if (written <= 0 || static_cast<size_t>(written) >= outSize) return false;
  char* cursor = out + written;
  const char* end = out + outSize;
  if (!appendJsonString(birth.city, cursor, end)) return false;
  written = std::snprintf(cursor, static_cast<size_t>(end - cursor),
                          "\",\"tz_str\":\"AUTO\",\"time_known\":%s},\"date\":\"%s\","
                          "\"include_interpretation_blocks\":true}",
                          timeKnown ? "true" : "false", date);
  return written > 0 && written < end - cursor;
}

Parser::Parser()
    : json_(JsonCallbacks{this, &Parser::onKey, &Parser::onString, &Parser::onNumber, &Parser::onScalar,
                          &Parser::onNull, &Parser::onObjectStart, &Parser::onObjectEnd, &Parser::onArrayStart,
                          &Parser::onArrayEnd, &Parser::onString}) {}

// The path is data > ... ; depth 1 is inside the top-level object.
bool Parser::keyIs(const int d, const char* key) const {
  return d >= 1 && d <= depth_ && !array_[d] && std::strcmp(key_[d], key) == 0;
}

void Parser::open(const bool array) {
  if (depth_ >= kDepth) {
    ++overflow_;
    return;
  }
  ++depth_;
  array_[depth_] = array;
  index_[depth_] = 0;
  key_[depth_][0] = '\0';
}

void Parser::close() {
  if (overflow_ > 0) {
    --overflow_;
    return;
  }
  if (depth_ > 0) --depth_;
  afterValue();
}

// A finished value moves its array on to the next item.
void Parser::afterValue() {
  if (overflow_ == 0 && depth_ >= 1 && array_[depth_]) ++index_[depth_];
}

void Parser::onKey(void* ctx, const char* key, const size_t length) {
  auto* self = static_cast<Parser*>(ctx);
  if (self->overflow_ || self->depth_ < 1) return;
  copyCapped(self->key_[self->depth_], sizeof(self->key_[0]), key, length);
}

void Parser::onObjectStart(void* ctx) { static_cast<Parser*>(ctx)->open(false); }
void Parser::onArrayStart(void* ctx) { static_cast<Parser*>(ctx)->open(true); }
void Parser::onObjectEnd(void* ctx) { static_cast<Parser*>(ctx)->close(); }
void Parser::onArrayEnd(void* ctx) { static_cast<Parser*>(ctx)->close(); }
void Parser::onScalar(void* ctx, bool) { static_cast<Parser*>(ctx)->afterValue(); }
void Parser::onNull(void* ctx) { static_cast<Parser*>(ctx)->afterValue(); }

void Parser::onString(void* ctx, const char* value, const size_t length) {
  static_cast<Parser*>(ctx)->value(value, length, true);
}

void Parser::onNumber(void* ctx, const char* value, const size_t length) {
  static_cast<Parser*>(ctx)->value(value, length, false);
}

void Parser::value(const char* text, const size_t length, const bool isString) {
  if (overflow_ == 0 && keyIs(1, "data")) {
    Reading& r = reading_;
    if (depth_ == 2 && isString) {
      if (keyIs(2, "date")) copyCapped(r.date, sizeof(r.date), text, length);
      if (keyIs(2, "sign")) copyCapped(r.sign, sizeof(r.sign), text, length);
    } else if (depth_ == 3 && keyIs(2, "scores") && !isString) {
      static const char* const kNames[Reading::kScores] = {"overall", "love", "career", "money", "health"};
      for (int i = 0; i < Reading::kScores; ++i) {
        if (keyIs(3, kNames[i])) {
          char number[12];
          copyCapped(number, sizeof(number), text, length);
          const long v = std::strtol(number, nullptr, 10);
          r.scores[i] = static_cast<int8_t>(v < 0 ? 0 : (v > 100 ? 100 : v));
        }
      }
    } else if (keyIs(2, "content") && isString) {
      if (depth_ == 3 && keyIs(3, "theme")) copyCapped(r.theme, sizeof(r.theme), text, length);
      if (depth_ == 4 && keyIs(3, "keywords") && array_[4] && indexAt(4) < Reading::kKeywords) {
        copyCapped(r.keywords[indexAt(4)], sizeof(r.keywords[0]), text, length);
      }
    } else if (depth_ == 4 && keyIs(2, "personal") && keyIs(3, "focus_areas") && array_[4] && isString &&
               indexAt(4) < Reading::kFocus) {
      copyCapped(r.focus[indexAt(4)], sizeof(r.focus[0]), text, length);
    } else if (depth_ >= 5 && keyIs(2, "personal") && keyIs(3, "transits_top") && array_[4] &&
               indexAt(4) < Reading::kTransits) {
      Transit& t = r.transits[indexAt(4)];
      if (indexAt(4) + 1 > r.transitCount) r.transitCount = static_cast<uint8_t>(indexAt(4) + 1);
      if (depth_ == 5 && !isString) {
        if (keyIs(5, "score")) {
          char number[24];
          copyCapped(number, sizeof(number), text, length);
          t.score = std::strtod(number, nullptr);
        }
      } else if (depth_ == 5) {
        if (keyIs(5, "label")) copyCapped(t.label, sizeof(t.label), text, length);
        if (keyIs(5, "exact_at")) transit::parseIsoTime(text, length, t.exactAt);
      } else if (depth_ == 6 && keyIs(6, "key") && isString) {
        if (keyIs(5, "transit_planet")) copyCapped(t.planet, sizeof(t.planet), text, length);
        if (keyIs(5, "natal_planet")) copyCapped(t.natal, sizeof(t.natal), text, length);
        if (keyIs(5, "aspect")) copyCapped(t.aspect, sizeof(t.aspect), text, length);
      } else if (keyIs(5, "explanation") && isString) {
        if (depth_ == 6 && keyIs(6, "main")) copyCapped(t.main, sizeof(t.main), text, length);
        if (depth_ == 7 && keyIs(6, "supporting") && array_[7] && indexAt(7) < Transit::kSupport) {
          copyCapped(t.support[indexAt(7)], sizeof(t.support[0]), text, length);
        }
        if (depth_ == 7 && keyIs(6, "tags") && array_[7]) appendTag(t.tags, sizeof(t.tags), text, length);
      }
    }
  }
  afterValue();
}

const char* planetGlyph(const char* key) {
  struct Entry {
    const char* key;
    const char* glyph;
  };
  static const Entry kGlyphs[] = {
      {"sun", "\xE2\x98\x89"},     {"moon", "\xE2\x98\xBD"},       {"mercury", "\xE2\x98\xBF"},
      {"venus", "\xE2\x99\x80"},   {"mars", "\xE2\x99\x82"},       {"jupiter", "\xE2\x99\x83"},
      {"saturn", "\xE2\x99\x84"},  {"uranus", "\xE2\x99\x85"},     {"neptune", "\xE2\x99\x86"},
      {"pluto", "\xE2\x99\x87"},   {"ascendant", "AC"},            {"midheaven", "MC"},
      {"descendant", "DC"},        {"imum_coeli", "IC"},           {"north_node", "\xE2\x98\x8A"},
      {"true_node", "\xE2\x98\x8A"}, {"mean_node", "\xE2\x98\x8A"}, {"south_node", "\xE2\x98\x8B"},
  };
  if (!key) return "";
  for (const auto& e : kGlyphs) {
    if (std::strcmp(e.key, key) == 0) return e.glyph;
  }
  return "";
}

const char* aspectGlyph(const char* key) {
  struct Entry {
    const char* key;
    const char* glyph;
  };
  static const Entry kGlyphs[] = {
      {"conjunction", "\xE2\x98\x8C"}, {"opposition", "\xE2\x98\x8D"}, {"trine", "\xE2\x96\xB3"},
      {"square", "\xE2\x96\xA1"},      {"sextile", "\xE2\x9A\xB9"},
  };
  if (!key) return "";
  for (const auto& e : kGlyphs) {
    if (std::strcmp(e.key, key) == 0) return e.glyph;
  }
  return "";
}

}  // namespace cosmos::horoscope
