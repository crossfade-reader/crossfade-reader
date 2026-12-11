#pragma once

#include <cstddef>
#include <cstdint>

#include "CosmosHoroscope.h"

// The day's personal reading in a few lines, for the Cosmos home screen and
// the reading's short page. Nothing here reads the prose: it groups the day's
// transits by the topics their tags, natal points and transiting bodies map
// to, follows up to three threads (one per transit), takes each thread's tone
// from its aspect (a tense day keeps its caution whatever the scores), weaves
// in the high and low scores, and fills short hand-written phrases in the
// reading's language (lib/Cosmos/summary/<language>.yaml, made into
// CosmosSummaryPhrases.h) by that language's joining rules. Choices among
// phrase variants are seeded by the date, so a day always reads the same.
//
// The reference is scripts/cosmos_summary.py; the host tests check this port
// against its output in every language (test/cosmos/summary-expected*.txt).
namespace cosmos::summary {

// A language's phrases and joining rules (a table of CosmosSummaryPhrases.h).
namespace phrases {
struct Table;
}
using Lang = phrases::Table;
// The language with this I18n code ("ES"); English for a language with no phrases yet, so a reading is never part
// one language and part another.
const Lang* langFor(const char* code);
const Lang* english();
const char* langCode(const Lang* lang);
// i and I as in Turkish (for the case of the theme word in this language).
bool turkicI(const Lang* lang);

struct Summary {
  static constexpr int kBlurbs = 4;
  // Room for the longest blurb and paragraph any language can make (scripts/cosmos_summary_tables.py checks it).
  static constexpr int kBlurbBytes = 256;
  static constexpr int kParagraphBytes = 1280;
  // Home blurbs, longest first: the screen keeps the first that fits.
  char blurbs[kBlurbs][kBlurbBytes] = {};
  uint8_t blurbCount = 0;
  char paragraph[kParagraphBytes] = {};  // The short page's 3-5 sentences.
  char tip[160] = {};                    // One practical line (the service's, English); may be empty.
  // For the tests: the leading topic and its tone (-1 on the fallback), and
  // the topics in rank order.
  int8_t mainTopic = -1;
  int8_t tone = -1;
  uint8_t topics[16] = {};
  uint8_t topicCount = 0;
  const Lang* lang = nullptr;  // the language it is written in
};

// lang: nullptr for English. theme: the theme word as the reading should say it (the UI language's word for it);
// nullptr for the reading's own.
void summarize(const horoscope::Reading& reading, Summary& out, const Lang* lang = nullptr,
               const char* theme = nullptr);

// A transit's main text cut to its first sentence, without the stock opener
// ("When this influence is active, ..."), capitalised.
void condense(const char* main, char* out, size_t outSize);

// The seed for a date ("2026-11-07"): the first four bytes of its MD5, big
// endian, as the reference uses.
uint32_t seedOf(const char* date);

const char* topicName(int topic);
// A tag's or a natal point's / transiting body's topic ("midheaven" -> work),
// or -1 when the bank does not know it.
int topicForTag(const char* tag, size_t length);
int topicForPoint(const char* key);
const char* toneName(int tone);

}  // namespace cosmos::summary
