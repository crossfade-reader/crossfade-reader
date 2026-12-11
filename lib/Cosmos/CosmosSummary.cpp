#include "CosmosSummary.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <new>

#include "CosmosCase.h"
#include "CosmosSummaryPhrases.h"
#include "CosmosSummaryTables.h"

namespace cosmos::summary {
namespace {

namespace t = tables;
namespace ph = phrases;
using horoscope::Reading;
using horoscope::Transit;

constexpr int kTones = 3;
constexpr int kToneEase = 0;
constexpr int kToneTension = 1;
constexpr int kToneIntense = 2;

// --- MD5 (RFC 1321), only for the date seed ---------------------------------

uint32_t rotl(const uint32_t x, const int c) { return (x << c) | (x >> (32 - c)); }

void md5(const uint8_t* message, const size_t length, uint8_t digest[16]) {
  static const uint32_t kK[64] = {
      0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
      0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
      0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
      0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
      0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
      0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
      0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
      0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
  static const uint8_t kShift[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                     5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                     4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                     6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
  uint32_t h[4] = {0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476};
  // The padded message: short inputs only (a date), so one or two blocks.
  uint8_t block[128] = {};
  const size_t n = std::min(length, sizeof(block) - 9);
  std::memcpy(block, message, n);
  block[n] = 0x80;
  const size_t total = n + 9 <= 64 ? 64 : 128;
  const uint64_t bits = static_cast<uint64_t>(n) * 8;
  for (int i = 0; i < 8; ++i) block[total - 8 + i] = static_cast<uint8_t>(bits >> (8 * i));
  for (size_t off = 0; off < total; off += 64) {
    uint32_t w[16];
    for (int i = 0; i < 16; ++i) {
      const uint8_t* p = block + off + 4 * i;
      w[i] = p[0] | (p[1] << 8) | (p[2] << 16) | (static_cast<uint32_t>(p[3]) << 24);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
    for (int i = 0; i < 64; ++i) {
      uint32_t f;
      int g;
      if (i < 16) {
        f = (b & c) | (~b & d);
        g = i;
      } else if (i < 32) {
        f = (d & b) | (~d & c);
        g = (5 * i + 1) % 16;
      } else if (i < 48) {
        f = b ^ c ^ d;
        g = (3 * i + 5) % 16;
      } else {
        f = c ^ (b | ~d);
        g = (7 * i) % 16;
      }
      const uint32_t next = d;
      d = c;
      c = b;
      b = b + rotl(a + f + kK[i] + w[g], kShift[i]);
      a = next;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
  }
  for (int i = 0; i < 4; ++i) {
    for (int j = 0; j < 4; ++j) digest[4 * i + j] = static_cast<uint8_t>(h[i] >> (8 * j));
  }
}

// --- Text helpers -----------------------------------------------------------

const char* phrase(const Lang& lang, const int id) { return lang.text + lang.at[id]; }

// One of the n phrases from `first`, as the reference picks them.
const char* pick(const Lang& lang, const int first, const int n, const uint32_t seed, const int salt) {
  return phrase(lang, first + static_cast<int>((static_cast<uint64_t>(seed) + static_cast<uint64_t>(salt) * 7919u) % n));
}

// The first of a topic x tone's two phrases in a [topic][tone][variant] list.
int topicTone(const int list, const int topic, const int tone) { return list + (topic * 3 + tone) * t::kVariants; }

// Appends text, cut to fit (at a UTF-8 boundary).
void append(char* out, const size_t size, const char* text) {
  size_t used = std::strlen(out);
  for (; *text && used + 1 < size; ++text) out[used++] = *text;
  while (used > 0 && *text && (static_cast<unsigned char>(out[used]) & 0xC0) == 0x80) --used;
  out[used] = '\0';
}

// The named pieces a phrase or a joining rule may hold.
struct Fill {
  const char* high = "";
  const char* low = "";
  const char* verb = "";
  const char* theme = "";
  const char* score = "";
  const char* line = "";
  const char* advice = "";
  const char* tail = "";
  const char* a = "";
  const char* b = "";
};

void format(char* out, const size_t size, const char* pattern, const Fill& fill) {
  out[0] = '\0';
  while (*pattern) {
    if (*pattern == '{') {
      const char* close = std::strchr(pattern, '}');
      if (close) {
        const size_t n = static_cast<size_t>(close - pattern - 1);
        const char* name = pattern + 1;
        const char* value = nullptr;
        const struct {
          const char* name;
          const char* value;
        } kPieces[] = {{"high", fill.high}, {"low", fill.low},   {"verb", fill.verb},     {"theme", fill.theme},
                       {"score", fill.score}, {"line", fill.line}, {"advice", fill.advice}, {"tail", fill.tail},
                       {"a", fill.a},         {"b", fill.b}};
        for (const auto& piece : kPieces) {
          if (std::strlen(piece.name) == n && std::strncmp(name, piece.name, n) == 0) value = piece.value;
        }
        if (value) {
          append(out, size, value);
          pattern = close + 1;
          continue;
        }
      }
    }
    const char one[2] = {*pattern++, '\0'};
    append(out, size, one);
  }
}

// "love", "love and money", "love, work and money" (RULE_LIST, RULE_LIST_LAST).
void joinWords(char* out, const size_t size, const char* const* words, const int count, const Lang& lang) {
  out[0] = '\0';
  for (int i = 0; i < count; ++i) {
    if (i > 0) append(out, size, phrase(lang, i == count - 1 ? ph::kRuleListLast : ph::kRuleList));
    append(out, size, words[i]);
  }
}

// Takes the first `word` (RULE_TODAY, " today") out of s.
void dropFirst(char* s, const char* word) {
  const size_t n = std::strlen(word);
  char* at = n ? std::strstr(s, word) : nullptr;
  if (at) std::memmove(at, at + n, std::strlen(at + n) + 1);
}

int toneOf(const char* aspect) {
  for (const auto& e : t::kAspectTones) {
    if (std::strcmp(e.aspect, aspect) == 0) return e.tone;
  }
  return kToneIntense;
}

// The planet's place among those with a note (PLANET_NOTE), or -1.
int planetNote(const char* planet) {
  for (int i = 0; i < static_cast<int>(sizeof(t::kNotePlanets) / sizeof(t::kNotePlanets[0])); ++i) {
    if (std::strcmp(t::kNotePlanets[i], planet) == 0) return i;
  }
  return -1;
}

}  // namespace

const Lang* english() { return &ph::kTables[0]; }

const Lang* langFor(const char* code) {
  for (const auto& table : ph::kTables) {
    if (code && std::strcmp(table.code, code) == 0) return &table;
  }
  return english();
}

const char* langCode(const Lang* lang) { return (lang ? lang : english())->code; }
bool turkicI(const Lang* lang) { return ((lang ? lang : english())->flags & ph::kTurkicI) != 0; }

uint32_t seedOf(const char* date) {
  uint8_t digest[16];
  md5(reinterpret_cast<const uint8_t*>(date), std::strlen(date), digest);
  return (static_cast<uint32_t>(digest[0]) << 24) | (digest[1] << 16) | (digest[2] << 8) | digest[3];
}

int topicForTag(const char* tag, const size_t length) {
  if (!tag) return -1;
  for (const auto& e : t::kTagTopics) {
    if (std::strlen(e.tag) == length && std::strncmp(e.tag, tag, length) == 0) return e.topic;
  }
  return -1;
}

int topicForPoint(const char* key) {
  if (!key || !key[0]) return -1;
  char lower[24];
  size_t n = 0;
  for (; key[n] && n + 1 < sizeof(lower); ++n) lower[n] = static_cast<char>(std::tolower(static_cast<unsigned char>(key[n])));
  lower[n] = '\0';
  for (const auto& e : t::kPointTopics) {
    if (std::strcmp(e.point, lower) == 0) return e.topic;
  }
  return std::strstr(lower, "node") ? t::kPathTopic : -1;
}

const char* topicName(const int topic) { return topic >= 0 && topic < t::kTopics ? t::kTopicNames[topic] : ""; }
const char* toneName(const int tone) { return tone >= 0 && tone < kTones ? t::kToneNames[tone] : ""; }

void condense(const char* main, char* out, const size_t outSize) {
  if (!outSize) return;
  out[0] = '\0';
  if (!main) return;
  while (*main == ' ' || *main == '\n' || *main == '\t') ++main;
  // The stock openers, as the reference's regular expression (case-insensitive).
  static const char* const kOpeners[] = {
      "when this influence is active", "when this period is active", "when this transit is active",
      "during this period",            "during this transit",        "during this time",
      "while this influence lasts",    "while this transit lasts",   "at this time"};
  for (const char* opener : kOpeners) {
    const size_t n = std::strlen(opener);
    bool match = true;
    for (size_t i = 0; i < n && match; ++i) {
      match = main[i] && std::tolower(static_cast<unsigned char>(main[i])) == opener[i];
    }
    if (match && main[n] == ',') {
      main += n + 1;
      while (*main == ' ' || *main == '\n' || *main == '\t') ++main;
      break;
    }
  }
  // Up to the end of the first sentence: ". ", "! " or "? ".
  size_t end = std::strlen(main);
  for (size_t i = 0; main[i]; ++i) {
    if ((main[i] == '.' || main[i] == '!' || main[i] == '?') &&
        (main[i + 1] == ' ' || main[i + 1] == '\n' || main[i + 1] == '\t')) {
      end = i + 1;
      break;
    }
  }
  // Trailing whitespace of the whole text (the reference strips it first).
  while (end > 0 && (main[end - 1] == ' ' || main[end - 1] == '\n' || main[end - 1] == '\t')) --end;
  const size_t n = std::min(end, outSize - 1);
  std::memcpy(out, main, n);
  out[n] = '\0';
  casing::upperFirst(out, outSize);
}

void summarize(const Reading& reading, Summary& out, const Lang* lang, const char* theme) {
  new (&out) Summary();  // in place (a Summary is too big for a temporary on a task's stack)
  const Lang& L = lang ? *lang : *english();
  out.lang = &L;
  const bool turkic = (L.flags & ph::kTurkicI) != 0;
  const uint32_t seed = seedOf(reading.date[0] ? reading.date : "2026-11-07");
  const int count = std::min<int>(reading.transitCount, Reading::kTransits);

  // Topic weights. Each transit adds its score to the topics its tags hit
  // (more tags on one topic pull harder), to its natal point's topic, and at
  // half weight to its transiting body's topic. The strongest transit on a
  // topic leads it.
  double weight[t::kTopics] = {};
  double own[Reading::kTransits][t::kTopics] = {};  // Each transit's own pull.
  int lead[t::kTopics];
  std::fill(lead, lead + t::kTopics, -1);
  int order[t::kTopics];  // Topics in the order they first appear.
  int rank[t::kTopics];   // Each topic's place in order.
  int seen = 0;
  const auto add = [&](const int topic, const int i, const double amount) {
    if (lead[topic] < 0) {
      rank[topic] = seen;
      order[seen++] = topic;
    }
    weight[topic] = weight[topic] + amount;
    own[i][topic] = own[i][topic] + amount;
    if (lead[topic] < 0 || reading.transits[i].score > reading.transits[lead[topic]].score) lead[topic] = i;
  };
  for (int i = 0; i < count; ++i) {
    const Transit& tr = reading.transits[i];
    int hits[t::kTopics] = {};
    int hitOrder[t::kTopics];
    int hitCount = 0;
    const char* tag = tr.tags;
    while (*tag) {
      const char* comma = std::strchr(tag, ',');
      const size_t length = comma ? static_cast<size_t>(comma - tag) : std::strlen(tag);
      const int topic = topicForTag(tag, length);
      if (topic >= 0) {
        if (hits[topic]++ == 0) hitOrder[hitCount++] = topic;
      }
      tag += length + (comma ? 1 : 0);
    }
    for (int h = 0; h < hitCount; ++h) {
      const int topic = hitOrder[h];
      add(topic, i, tr.score * (1 + 0.25 * (hits[topic] - 1)));
    }
    const int natal = topicForPoint(tr.natal);
    if (natal >= 0) add(natal, i, tr.score * t::kNatalWeight);
    const int body = topicForPoint(tr.planet);
    if (body >= 0) add(body, i, tr.score * t::kTransitWeight);
  }
  int ranked[t::kTopics];
  std::copy(order, order + seen, ranked);
  std::stable_sort(ranked, ranked + seen, [&](const int a, const int b) { return weight[a] > weight[b]; });
  out.topicCount = static_cast<uint8_t>(seen);
  for (int i = 0; i < seen; ++i) out.topics[i] = static_cast<uint8_t>(ranked[i]);

  // The day's threads, at most three, each a topic and the transit it comes
  // from: the leading topic with the transit that pulls on it hardest, then
  // each other transit in the API's order by its own strongest topic. A
  // transit whose strongest topic is already a thread only reinforces it; it
  // adds its next topic only when that pulls at least half as hard.
  constexpr int kThreads = 3;
  int threadTopic[kThreads];
  int threadFrom[kThreads];
  int threads = 0;
  if (seen > 0) {
    const int top = ranked[0];
    int from = 0;
    for (int i = 1; i < count; ++i) {
      if (own[i][top] > own[from][top]) from = i;
    }
    threadTopic[0] = top;
    threadFrom[0] = from;
    threads = 1;
  }
  const auto isThread = [&](const int topic) {
    for (int n = 0; n < threads; ++n) {
      if (threadTopic[n] == topic) return true;
    }
    return false;
  };
  for (int i = 0; i < count && threads > 0 && threads < kThreads; ++i) {
    bool used = false;
    for (int n = 0; n < threads; ++n) used = used || threadFrom[n] == i;
    if (used) continue;
    // This transit's topics, strongest first (ties: first seen).
    int mine[t::kTopics];
    int mineCount = 0;
    for (int k = 0; k < seen; ++k) {
      if (own[i][order[k]] > 0) mine[mineCount++] = order[k];
    }
    if (mineCount == 0) continue;
    std::stable_sort(mine, mine + mineCount, [&](const int a, const int b) {
      return own[i][a] != own[i][b] ? own[i][a] > own[i][b] : rank[a] < rank[b];
    });
    int pickTopic = -1;
    if (!isThread(mine[0])) {
      pickTopic = mine[0];
    } else {
      for (int k = 1; k < mineCount; ++k) {
        if (isThread(mine[k])) continue;
        if (own[i][mine[k]] >= 0.5 * own[i][mine[0]]) pickTopic = mine[k];
        break;
      }
    }
    if (pickTopic >= 0) {
      threadTopic[threads] = pickTopic;
      threadFrom[threads] = i;
      ++threads;
    }
  }
  int tense = 0;
  for (int i = 0; i < count; ++i) tense += toneOf(reading.transits[i].aspect) == kToneTension ? 1 : 0;
  const int mainTone = threads > 0 ? toneOf(reading.transits[threadFrom[0]].aspect) : -1;
  // Tone wins over scores: a tense day keeps its caution.
  const bool caution = tense >= 2 || mainTone == kToneTension;

  // High and low scores (overall left out), strongest first.
  const char* highWords[Reading::kScores];
  const char* lowWords[Reading::kScores];
  int highs = 0;
  int lows = 0;
  {
    int highIdx[Reading::kScores];
    int lowIdx[Reading::kScores];
    for (int k = Reading::kLove; k < Reading::kScores; ++k) {
      const int v = reading.scores[k];
      if (v < 0) continue;
      if (v >= t::kHigh) highIdx[highs++] = k;
      if (v <= t::kLow) lowIdx[lows++] = k;
    }
    std::stable_sort(highIdx, highIdx + highs,
                     [&](const int a, const int b) { return reading.scores[a] > reading.scores[b]; });
    std::stable_sort(lowIdx, lowIdx + lows,
                     [&](const int a, const int b) { return reading.scores[a] < reading.scores[b]; });
    // SCORE_WORD is in Reading::Score order from love on.
    for (int i = 0; i < highs; ++i) highWords[i] = phrase(L, ph::kScoreWord + highIdx[i] - Reading::kLove);
    for (int i = 0; i < lows; ++i) lowWords[i] = phrase(L, ph::kScoreWord + lowIdx[i] - Reading::kLove);
  }
  char highJoined[96];
  char lowJoined[96];
  joinWords(highJoined, sizeof(highJoined), highWords, highs, L);
  joinWords(lowJoined, sizeof(lowJoined), lowWords, lows, L);

  char scoreSentence[320];
  Fill fill;
  fill.high = highJoined;
  fill.low = lowJoined;
  fill.verb = phrase(L, highs > 1 ? ph::kRuleVerbMany : ph::kRuleVerbOne);
  if (highs && lows) {
    format(scoreSentence, sizeof(scoreSentence), pick(L, ph::kScoreBoth, 2, seed, 3), fill);
  } else if (highs) {
    format(scoreSentence, sizeof(scoreSentence),
           caution ? pick(L, ph::kScoreHighCaution, 2, seed, 3) : pick(L, ph::kScoreHigh, 2, seed, 3), fill);
  } else if (lows) {
    format(scoreSentence, sizeof(scoreSentence), pick(L, ph::kScoreLow, 2, seed, 3), fill);
  } else {
    format(scoreSentence, sizeof(scoreSentence), pick(L, ph::kScoreNone, 1, seed, 3), fill);
  }
  casing::upperFirst(scoreSentence, sizeof(scoreSentence), turkic);

  char homeScore[128] = {};
  if (highs) {
    Fill one;
    one.high = highWords[0];
    format(homeScore, sizeof(homeScore), pick(L, ph::kHomeHigh, 2, seed, 4), one);
    casing::upperFirst(homeScore, sizeof(homeScore), turkic);
  } else if (lows) {
    Fill one;
    one.low = lowWords[0];
    format(homeScore, sizeof(homeScore), pick(L, ph::kHomeLow, 1, seed, 4), one);
    casing::upperFirst(homeScore, sizeof(homeScore), turkic);
  }

  // The tip: the first transit (strongest first) with a supporting line, up
  // to ";", ":" or "—".
  for (int i = 0; i < count; ++i) {
    if (!reading.transits[i].support[0][0]) continue;
    const char* tip = reading.transits[i].support[0];
    size_t end = std::strlen(tip);
    for (const char* stop : {";", ":", "\xE2\x80\x94"}) {
      const char* at = std::strstr(tip, stop);
      if (at) end = std::min(end, static_cast<size_t>(at - tip));
    }
    size_t start = 0;
    while (start < end && (tip[start] == ' ' || tip[start] == '\t' || tip[start] == '\n')) ++start;
    while (end > start && (tip[end - 1] == ' ' || tip[end - 1] == '\t' || tip[end - 1] == '\n')) --end;
    while (end > start && tip[end - 1] == '.') --end;
    const size_t n = std::min(end - start, sizeof(out.tip) - 2);
    std::memcpy(out.tip, tip + start, n);
    out.tip[n] = '\0';
    casing::upperFirst(out.tip, sizeof(out.tip));
    append(out.tip, sizeof(out.tip), ".");
    break;
  }

  // The theme as the reading says it (the language's word where the caller has one), lowered where the language
  // asks, for the fallback phrases.
  char themeSaid[96];
  std::snprintf(themeSaid, sizeof(themeSaid), "%s",
                theme && theme[0] ? theme : reading.theme[0] ? reading.theme : "balance");
  if (L.flags & ph::kThemeLower) casing::lowerAll(themeSaid, sizeof(themeSaid), turkic);

  if (threads == 0) {
    // Fallback: no transit we know how to read. (The line is made in the third blurb's room, cleared after.)
    char* line = out.blurbs[2];
    Fill f;
    f.theme = themeSaid;
    format(line, sizeof(out.blurbs[2]), pick(L, ph::kFallbackLine, 2, seed, 1), f);
    casing::upperFirst(line, sizeof(out.blurbs[2]), turkic);
    Fill b;
    b.line = line;
    b.tail = homeScore;
    format(out.blurbs[0], sizeof(out.blurbs[0]), phrase(L, homeScore[0] ? ph::kRuleLineTail : ph::kRuleLine), b);
    format(out.blurbs[1], sizeof(out.blurbs[1]), phrase(L, ph::kRuleLine), b);
    line[0] = '\0';
    out.blurbCount = 2;
    char themeCap[96];
    std::snprintf(themeCap, sizeof(themeCap), "%s", themeSaid);
    casing::upperFirst(themeCap, sizeof(themeCap), turkic);
    Fill p;
    p.theme = themeCap;
    p.score = scoreSentence;
    format(out.paragraph, sizeof(out.paragraph), pick(L, ph::kFallbackPara, 2, seed, 2), p);
    return;
  }

  const int main = threadTopic[0];
  const int tone = mainTone;
  out.mainTopic = static_cast<int8_t>(main);
  out.tone = static_cast<int8_t>(tone);
  const char* line = pick(L, topicTone(ph::kHomeLine, main, tone), 2, seed, 1);
  const char* advice = pick(L, topicTone(ph::kHomeAdvice, main, tone), 2, seed, 2);
  // A second tense thread adds its own advice: "choose one path, and don't
  // overreach" (RULE_ADVICE_PAIR).
  char both[192];
  std::snprintf(both, sizeof(both), "%s", advice);
  if (threads > 1 && tone == kToneTension && toneOf(reading.transits[threadFrom[1]].aspect) == kToneTension) {
    Fill pair;
    pair.a = advice;
    pair.b = pick(L, topicTone(ph::kHomeAdvice, threadTopic[1], kToneTension), 2, seed, 9);
    format(both, sizeof(both), phrase(L, ph::kRuleAdvicePair), pair);
  }
  // The tail: an easy thread's lift, else the bright (or low) score.
  const char* tail = homeScore;
  for (int n = 1; n < threads; ++n) {
    if (toneOf(reading.transits[threadFrom[n]].aspect) == kToneEase) {
      tail = pick(L, ph::kHomeEase + threadTopic[n] * t::kVariants, 2, seed, 10);
      break;
    }
  }
  // Longest first (no repeats): the screen keeps the first that fits. The language's patterns join the pieces.
  const auto addBlurb = [&](const int rule, const char* withAdvice) {
    if (out.blurbCount >= Summary::kBlurbs) return;
    char* b = out.blurbs[out.blurbCount];  // made in place; kept unless it repeats one
    Fill f;
    f.line = line;
    f.advice = withAdvice;
    f.tail = tail;
    format(b, sizeof(out.blurbs[0]), phrase(L, rule), f);
    for (int i = 0; i < out.blurbCount; ++i) {
      if (std::strcmp(out.blurbs[i], b) == 0) {
        b[0] = '\0';
        return;
      }
    }
    ++out.blurbCount;
  };
  if (tail[0]) addBlurb(ph::kRuleLineAdviceTail, both);
  addBlurb(ph::kRuleLineAdvice, both);
  addBlurb(ph::kRuleLineAdvice, advice);
  addBlurb(ph::kRuleLine, "");

  append(out.paragraph, sizeof(out.paragraph), pick(L, topicTone(ph::kPara, main, tone), 2, seed, 5));
  const int note = planetNote(reading.transits[threadFrom[0]].planet);
  if (note >= 0) {
    append(out.paragraph, sizeof(out.paragraph), " ");
    append(out.paragraph, sizeof(out.paragraph), pick(L, ph::kPlanetNote + note * t::kVariants, 2, seed, 6));
  }
  for (int n = 1; n < threads; ++n) {
    const int toneN = toneOf(reading.transits[threadFrom[n]].aspect);
    char sentence[320];
    std::snprintf(sentence, sizeof(sentence), "%s",
                  pick(L, topicTone(ph::kPara, threadTopic[n], toneN), 2, seed, 8 + 3 * (n - 1)));
    // The main sentence already said "today": not again (RULE_TODAY).
    dropFirst(sentence, phrase(L, ph::kRuleToday));
    if (L.flags & ph::kLowerAfterConnector) casing::lowerFirst(sentence, sizeof(sentence), turkic);
    const char* connector = n == 1                            ? pick(L, ph::kSecond, 3, seed, 7)
                            : (toneN == kToneEase && caution) ? pick(L, ph::kThirdEase, 2, seed, 11)
                                                              : pick(L, ph::kThirdOther, 2, seed, 11);
    append(out.paragraph, sizeof(out.paragraph), " ");
    append(out.paragraph, sizeof(out.paragraph), connector);
    append(out.paragraph, sizeof(out.paragraph), sentence);
  }
  append(out.paragraph, sizeof(out.paragraph), " ");
  append(out.paragraph, sizeof(out.paragraph), scoreSentence);
}

}  // namespace cosmos::summary
