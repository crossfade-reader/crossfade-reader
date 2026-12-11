#pragma once

#include <StreamingJsonParser.h>

#include <cstddef>
#include <cstdint>

// The personal daily horoscope for the Cosmos home screen, from FreeAstroAPI
// (POST /api/v3/horoscope/daily/personal with the reader's birth details).
// The parser is fed the response in chunks and keeps only what the screen
// shows, each string capped, so the response never has to fit in memory.
namespace cosmos::horoscope {

constexpr const char* kUrl = "https://api.freeastroapi.com/api/v3/horoscope/daily/personal";

struct Birth {
  uint16_t year = 0;  // 0: not set.
  uint8_t month = 0;
  uint8_t day = 0;
  int8_t hour = -1;  // -1: time unknown.
  uint8_t minute = 0;
  char city[40] = {};

  bool complete() const { return year >= 1900 && month >= 1 && month <= 12 && day >= 1 && day <= 31 && city[0]; }
};

// The request body for one day ("2026-11-07"). False when it does not fit.
bool requestBody(const Birth& birth, const char* date, char* out, size_t outSize);

// One of the day's strongest transits to the birth chart.
struct Transit {
  static constexpr int kSupport = 3;
  char label[64] = {};    // "Venus Trine Natal Moon"
  char planet[12] = {};   // Transiting body key: "venus".
  char natal[12] = {};    // Natal point key: "moon", "midheaven".
  char aspect[12] = {};   // "trine", "conjunction"...
  int64_t exactAt = 0;    // UTC epoch; 0 when absent.
  double score = 0;       // The API's strength, 0-100 ("94.9").
  char main[448] = {};    // The explanation's main text (about 400 bytes); may be empty.
  char support[kSupport][128] = {};  // Its supporting tips; may be empty.
  char tags[120] = {};    // Its tags, comma-separated: "communication,debate".
};

struct Reading {
  static constexpr int kTransits = 5;
  static constexpr int kKeywords = 4;
  static constexpr int kFocus = 3;
  enum Score : uint8_t { kOverall, kLove, kCareer, kMoney, kHealth, kScores };

  char date[11] = {};  // The day it is for, "2026-11-07".
  char sign[12] = {};  // Sun sign key, "leo".
  char theme[96] = {};
  char keywords[kKeywords][24] = {};
  char focus[kFocus][32] = {};  // Focus areas: "Mind & Decisions".
  int8_t scores[kScores] = {-1, -1, -1, -1, -1};  // 0-100; -1 when absent.
  Transit transits[kTransits];
  uint8_t transitCount = 0;

  bool valid() const { return date[0] && (theme[0] || transitCount > 0); }
};

class Parser {
 public:
  Parser();
  void feed(const char* data, size_t length) { json_.feed(data, length); }
  bool hasError() const { return json_.hasError(); }
  const Reading& result() const { return reading_; }

 private:
  static constexpr int kDepth = 8;

  static void onKey(void* ctx, const char* key, size_t length);
  static void onString(void* ctx, const char* value, size_t length);
  static void onNumber(void* ctx, const char* value, size_t length);
  static void onScalar(void* ctx, bool);
  static void onNull(void* ctx);
  static void onObjectStart(void* ctx);
  static void onObjectEnd(void* ctx);
  static void onArrayStart(void* ctx);
  static void onArrayEnd(void* ctx);

  void open(bool array);
  void close();
  void afterValue();
  // The key or array index at depth d (1 = inside the top-level object).
  bool keyIs(int d, const char* key) const;
  int indexAt(int d) const { return index_[d]; }
  void value(const char* text, size_t length, bool isString);

  StreamingJsonParser json_;
  Reading reading_;
  // Per depth: whether it is an array, its current item, and the current key.
  bool array_[kDepth + 1] = {};
  int16_t index_[kDepth + 1] = {};
  char key_[kDepth + 1][24] = {};
  int depth_ = 0;
  int overflow_ = 0;  // Levels nested past kDepth (skipped).
};

// Symbols for the screen: a planet or point key ("venus" -> U+2640) and an
// aspect key ("trine" -> U+25B3). Empty for an unknown key.
const char* planetGlyph(const char* key);
const char* aspectGlyph(const char* key);

}  // namespace cosmos::horoscope
