#pragma once

// The horoscope service's fixed vocabulary in the UI language (I18n, the keys from STR_HORO_VOCAB on): a transit's
// planet, aspect and natal point, and its keywords and theme words where they are among the words it is known to
// send (the tags of lib/Cosmos/CosmosSummaryTables.h that are one word, and the themes and keywords of the saved
// answers in test/cosmos). The explanations and tips stay as the service sent them (English).
//
// A language has the vocabulary when its STR_HORO_VOCAB is its own (English's is "en"); without it everything here
// is the service's English, as sent, so a line is never half translated.

#include <cstddef>

namespace cf::cosmos::vocab {

// The UI language is not English and has the vocabulary.
bool translated();

// A transit's name from its keys ("venus", "trine", "moon"), in the order and forms of STR_HORO_TRANSIT_LABEL: "{1}"
// the transiting body (nominative), "{2}" the aspect, "{3}" the natal point with the language's word for natal in
// its right form. Without the vocabulary, or for a key it does not know, the service's label as
// snapshot::transitTitle writes it ("Venus trine natal Moon").
void transitName(const char* planet, const char* aspect, const char* natal, const char* label, char* out, size_t cap);

// A keyword or theme word ("Stability", "emotion") in the UI language when it is a known word, its first letter
// upper case when the service's was; anything else as sent. True when it was translated.
bool word(const char* in, char* out, size_t cap);

}  // namespace cf::cosmos::vocab
