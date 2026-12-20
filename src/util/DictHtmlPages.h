#pragma once

#include <Epub/Page.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class GfxRenderer;
class DictionaryPages;

// Lays out a StarDict HTML definition through the EPUB chapter parser, yielding the same styled, paginated Pages the
// reader renders, on the card. With firstPages > 0 only that many pages are laid out (a summary). Returns false when
// the fragment cannot be normalized into parseable XHTML, on OOM, or when the card cannot hold the pages -- the caller
// falls back to the plain-text viewer path, and no file is left.
bool buildDictionaryHtmlPages(GfxRenderer& renderer, const std::string& definition, uint16_t viewportWidth,
                              uint16_t viewportHeight, DictionaryPages& pagesOut, size_t firstPages = 0);

// A laid-out definition, kept as the reader keeps a chapter: each page is written to a file on the card as the
// parser completes it, and only its offset in that file stays in RAM. A viewer loads the page it shows. One file
// serves the definition laid out last; the next layout truncates it and clear() removes it.
class DictionaryPages {
 public:
  bool empty() const { return offsets.empty(); }
  size_t size() const { return offsets.size(); }
  // The page at `index`, read from the card; null when the read fails.
  std::unique_ptr<Page> load(size_t index) const;
  // Forgets the pages and removes the file.
  void clear();

 private:
  friend bool buildDictionaryHtmlPages(GfxRenderer& renderer, const std::string& definition, uint16_t viewportWidth,
                                       uint16_t viewportHeight, DictionaryPages& pagesOut, size_t firstPages);
  std::vector<uint32_t> offsets;
};
