// Host tests for the reader's fallback font (8a). The characters it has, from the generated table
// (lib/EpdFont/ReaderFallbackCoverage.h over builtinFonts/reader_fallback_ranges.h), and the order a reading family
// finds a character's glyph in, with stand-in fonts (no FreeType): its own font, then the fallback, then its own
// U+FFFD; measured as it is drawn. The interface fonts' fallback (setGlyphFallback) keeps leaving out what neither has.
// test/reader_fallback_font/run_host_tests.sh

#include <gtest/gtest.h>

#include "EpdFont.h"
#include "EpdFontFamily.h"
#include "ReaderFallbackCoverage.h"

namespace {

// A glyph whose box is its advance: w px wide, 10 high, on the baseline.
EpdGlyph glyph(const int w) {
  EpdGlyph g{};
  g.width = static_cast<uint8_t>(w);
  g.height = 10;
  g.advanceX = static_cast<uint16_t>(fp4::fromPixel(w));
  g.left = 0;
  g.top = 10;
  return g;
}

// The reading font: 'a' (8 px), U+0301 (combining acute, 0 advance) and U+FFFD (12 px).
EpdGlyph g_primaryGlyphs[3];
const EpdUnicodeInterval kPrimaryIntervals[] = {{0x61, 0x61, 0}, {0xFFFD, 0xFFFD, 2}};
EpdFontData primaryData() {
  g_primaryGlyphs[0] = glyph(8);
  g_primaryGlyphs[1] = glyph(12);  // unused slot
  g_primaryGlyphs[2] = glyph(12);
  EpdFontData d{};
  d.glyph = g_primaryGlyphs;
  d.intervals = kPrimaryIntervals;
  d.intervalCount = 2;
  d.advanceY = 20;
  d.ascender = 15;
  d.descender = 5;
  return d;
}

// The fallback: what the real table covers, every glyph 20 px (a stand-in for the TTF face's).
EpdGlyph g_fallbackGlyph = glyph(20);
int g_fallbackAsked = 0;
bool fallbackCovers(void*, const uint32_t cp) { return readerfallback::covers(cp); }
const EpdGlyph* fallbackGlyph(void*, const uint32_t cp) {
  g_fallbackAsked++;
  return readerfallback::covers(cp) ? &g_fallbackGlyph : nullptr;
}
EpdFontData fallbackData() {
  EpdFontData d{};
  d.coverageHandler = &fallbackCovers;
  d.glyphMissHandler = &fallbackGlyph;
  d.is2Bit = true;
  return d;
}

int width(const EpdFontFamily& f, const char* s, const EpdFontFamily::Style style = EpdFontFamily::REGULAR) {
  int w = 0;
  int h = 0;
  f.getTextDimensions(s, &w, &h, style);
  return w;
}

}  // namespace

// ---- What the font has ----------------------------------------------------------------------------------------

TEST(ReaderFallbackCoverage, ThePronunciationGreekAndSymbolBlocks) {
  using readerfallback::covers;
  // A pronunciation: ɪ ə ˈ ː and friends.
  for (const uint32_t cp : {0x026Au, 0x0259u, 0x02C8u, 0x02D0u, 0x0283u, 0x028Au, 0x1D7Bu})
    EXPECT_TRUE(covers(cp)) << cp;
  // Greek, monotonic and polytonic.
  for (const uint32_t cp : {0x03B1u, 0x03C9u, 0x0391u, 0x1F00u, 0x1FF6u}) EXPECT_TRUE(covers(cp)) << cp;
  // Letterlike, number forms, arrows, maths, technical.
  for (const uint32_t cp : {0x2122u, 0x2116u, 0x2153u, 0x2163u, 0x2190u, 0x21D2u, 0x2200u, 0x221Eu, 0x2318u}) {
    EXPECT_TRUE(covers(cp)) << cp;
  }
  // Box drawing, blocks, shapes, symbols, dingbats.
  for (const uint32_t cp : {0x2500u, 0x253Cu, 0x2588u, 0x2591u, 0x25A0u, 0x25C6u, 0x2605u, 0x263Au, 0x2713u, 0x2766u}) {
    EXPECT_TRUE(covers(cp)) << cp;
  }
  // Not its business: Latin, combining marks, CJK, emoji, the replacement character itself.
  for (const uint32_t cp : {0x41u, 0xE9u, 0x0301u, 0x4E00u, 0x1F600u, 0xFFFDu, 0u}) EXPECT_FALSE(covers(cp)) << cp;
}

TEST(ReaderFallbackCoverage, TheTableIsSortedAndDisjoint) {
  for (int i = 0; i < reader_fallback::kRangeCount; i++) {
    EXPECT_LE(reader_fallback::kRanges[i][0], reader_fallback::kRanges[i][1]);
    if (i > 0) EXPECT_GT(reader_fallback::kRanges[i][0], reader_fallback::kRanges[i - 1][1] + 1);
    EXPECT_TRUE(readerfallback::covers(reader_fallback::kRanges[i][0]));
    EXPECT_TRUE(readerfallback::covers(reader_fallback::kRanges[i][1]));
  }
}

// ---- The order a character is looked up in --------------------------------------------------------------------

TEST(ReaderFallbackOrder, OwnGlyphThenFallbackThenOwnReplacement) {
  const EpdFontData pd = primaryData();
  const EpdFontData fd = fallbackData();
  const EpdFont primary(&pd);
  const EpdFont fallbackFont(&fd);
  EpdFontFamily reading(14, &primary);
  const EpdFontFamily fallback(14, &fallbackFont);
  reading.setReaderFallback(&fallback);
  EXPECT_FALSE(reading.hasGlyphFallback());  // the renderer treats it as one font

  g_fallbackAsked = 0;
  EXPECT_EQ(reading.getGlyph('a'), &g_primaryGlyphs[0]);     // its own
  EXPECT_EQ(g_fallbackAsked, 0);                             // the fallback is not even asked
  EXPECT_EQ(reading.getGlyph(0x026A), &g_fallbackGlyph);     // ɪ: the fallback's
  EXPECT_EQ(reading.getGlyph(0x4E00), &g_primaryGlyphs[2]);  // neither: its own U+FFFD
  // The glyph's data is the font it came from (its bitmap is read through it).
  EpdGlyph solid;
  const EpdFontData* from = nullptr;
  reading.getGlyphMetrics(0x2192, solid, EpdFontFamily::REGULAR, &from);
  EXPECT_EQ(from, &fd);
  reading.getGlyphMetrics('a', solid, EpdFontFamily::REGULAR, &from);
  EXPECT_EQ(from, &pd);
  EXPECT_TRUE(reading.hasCodepoint(0x2502));
  EXPECT_FALSE(reading.hasCodepoint(0x4E00));
}

TEST(ReaderFallbackOrder, BoldAndItalicUseTheRegularFallback) {
  const EpdFontData pd = primaryData();
  const EpdFontData bd = primaryData();
  const EpdFontData fd = fallbackData();
  const EpdFont primary(&pd);
  const EpdFont bold(&bd);
  const EpdFont fallbackFont(&fd);
  EpdFontFamily reading(14, &primary, &bold);
  const EpdFontFamily fallback(14, &fallbackFont);  // regular only
  reading.setReaderFallback(&fallback);
  for (const auto style : {EpdFontFamily::BOLD, EpdFontFamily::ITALIC, EpdFontFamily::BOLD_ITALIC}) {
    EXPECT_EQ(reading.getGlyph(0x03B1, style), &g_fallbackGlyph);
    EXPECT_EQ(reading.getGlyph('a', style), style & EpdFontFamily::BOLD ? &bd.glyph[0] : &pd.glyph[0]);
  }
}

// Layout measures what is drawn: the fallback glyph's own advance, the reading font's U+FFFD for what neither has, and
// nothing for a combining mark neither has (drawText leaves it out).
TEST(ReaderFallbackOrder, MeasuredAsDrawn) {
  const EpdFontData pd = primaryData();
  const EpdFontData fd = fallbackData();
  const EpdFont primary(&pd);
  const EpdFont fallbackFont(&fd);
  EpdFontFamily reading(14, &primary);
  const EpdFontFamily fallback(14, &fallbackFont);
  reading.setReaderFallback(&fallback);
  EXPECT_EQ(width(reading, "a"), 8);
  EXPECT_EQ(width(reading, "aa"), 16);
  EXPECT_EQ(width(reading,
                  "a\xC9\xAA"
                  "a"),
            8 + 20 + 8);                                      // a ɪ a
  EXPECT_EQ(width(reading, "\xE2\x94\x80\xE2\x94\x80"), 40);  // ── joined
  EXPECT_EQ(width(reading, "a\xE4\xB8\x80"), 8 + 12);         // a 一: its U+FFFD
  EXPECT_EQ(width(reading, "a\xCD\x9C"), 8);                  // U+035C (neither has it): left out
  EXPECT_EQ(width(reading, "\xCE\xB1", EpdFontFamily::BOLD), 20);
}

// Before 8a a reading family had no fallback: what its font lacked was its U+FFFD. Unchanged for what the fallback
// does not have; the interface fonts' fallback still leaves out what neither has.
TEST(ReaderFallbackOrder, WithoutItAndWithTheInterfaceKind) {
  const EpdFontData pd = primaryData();
  const EpdFontData fd = fallbackData();
  const EpdFont primary(&pd);
  const EpdFont fallbackFont(&fd);
  const EpdFontFamily fallback(14, &fallbackFont);

  const EpdFontFamily alone(14, &primary);
  EXPECT_EQ(alone.getGlyph(0x026A), &g_primaryGlyphs[2]);
  EXPECT_EQ(width(alone, "a\xC9\xAA"), 8 + 12);

  EpdFontFamily ui(14, &primary);
  ui.setGlyphFallback(&fallback);
  EXPECT_TRUE(ui.hasGlyphFallback());
  EXPECT_EQ(ui.getGlyph(0x026A), &g_fallbackGlyph);
  EXPECT_EQ(ui.getGlyph(0x4E00), nullptr);
  EXPECT_EQ(width(ui, "a\xE4\xB8\x80"), 8);

  // Setting the interface kind after the reader kind (or none) is the interface kind alone.
  EpdFontFamily both(14, &primary);
  both.setReaderFallback(&fallback);
  both.setGlyphFallback(&fallback);
  EXPECT_TRUE(both.hasGlyphFallback());
  both.setReaderFallback(nullptr);
  EXPECT_FALSE(both.hasGlyphFallback());
  EXPECT_EQ(both.getGlyph(0x026A), &g_primaryGlyphs[2]);
}
