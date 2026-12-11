#pragma once

#include <cstddef>

// Upper / lower case for the first letter of a UTF-8 string, for the horoscope's own words in the UI languages
// (CosmosSummary, the vocabulary of src/crossfade/cosmos/CosmosVocab). The scripts that have case and the font
// carries: ASCII, Latin-1, Latin Extended-A, the Romanian, Azerbaijani and Vietnamese letters of Latin Extended-B
// and Latin Extended Additional, and Cyrillic (Kazakh, Ukrainian and Belarusian letters included). Anything else
// (Hebrew, Arabic, a digit) is left as it is. turkic: dotted and dotless i as in Turkish and Azerbaijani
// (i <-> U+0130, U+0131 <-> I). scripts/cosmos_summary.py has the same mapping (cap, low1, lower_all).
namespace cosmos::casing {

// Each changes s in place within cap bytes (a letter whose other case is longer is left as it is when it does not
// fit) and returns s.
char* upperFirst(char* s, size_t cap, bool turkic = false);
char* lowerFirst(char* s, size_t cap, bool turkic = false);
// Every letter lower case.
char* lowerAll(char* s, size_t cap, bool turkic = false);

// The code point's other case, or the code point itself (exposed for the tests).
unsigned upper(unsigned cp, bool turkic = false);
unsigned lower(unsigned cp, bool turkic = false);

}  // namespace cosmos::casing
