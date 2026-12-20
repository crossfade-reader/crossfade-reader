#include "DictHtmlPages.h"

#include <Arduino.h>
#include <Epub/parsers/ChapterHtmlSlimParser.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <PsramAlloc.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "CrossPointSettings.h"

namespace {

// Normalized XHTML staged here for the file-driven parser; truncated on each
// use, removed after the parse.
constexpr const char* TMP_HTML_PATH = "/.crosspoint/dicthtml.tmp";

// The laid-out pages, one after another (DictionaryPages). Truncated by each
// layout; removed by DictionaryPages::clear() and when a layout fails.
constexpr const char* PAGES_PATH = "/.crosspoint/dictpages.tmp";

// Entry includes the parser's measured ~21 KB working set in addition to layout headroom.
constexpr size_t MIN_STYLED_FREE_HEAP = 64 * 1024;
constexpr size_t MIN_STYLED_MAX_ALLOC = 40 * 1024;

// Checked per completed page: allow ~8 KB for the next page before its 16 KB
// SD-font scratch request, with additional room for paragraph layout and mappings.
constexpr size_t MIN_STYLED_RETAIN_HEAP = 40 * 1024;
constexpr size_t MIN_STYLED_RETAIN_ALLOC = 32 * 1024;

// The offset table's bound, 4 KB at most. The pages are on the card, so a
// definition's length costs card space and layout time, not RAM: the longest
// one the dictionary gives (64 KB) lays out to far fewer pages even at the
// largest text size. Markup made of little but line breaks can reach it; such
// a definition takes the plain-text path.
constexpr size_t MAX_STYLED_PAGES = 1024;
// Offsets reserved before the first page: most definitions fit, a longer one grows the table.
constexpr size_t RESERVED_PAGE_OFFSETS = 64;

// The heap the layout's allocations come from, for the checks above: PSRAM
// where they are routed there (psram::Scope; every reader, PsramSwitch.h) --
// as the reader's chapter build measures it
// (EpubReaderActivity::buildTickHeapGate). Next to the earbud link the Picco's
// internal RAM is 15-20 KB, which refused every styled definition although
// none of its allocations would have come from there. Builds that do not
// route (the simulator, host tests) read ESP's figures, which the tests set.
struct LayoutHeap {
  size_t freeBytes;
  size_t largestBlock;
};

LayoutHeap layoutHeap() {
  if constexpr (psram::kRouted) {
    const auto heap = psram::bulkHeap();
    return {heap.freeBytes, heap.largestBlock};
  } else {
    return {ESP.getFreeHeap(), ESP.getMaxAllocHeap()};
  }
}

class BufferedFileWriter {
 public:
  explicit BufferedFileWriter(HalFile& file) : file(file) {}

  bool append(const char c) { return append(&c, 1); }

  bool append(const char* data, size_t len) {
    while (len > 0) {
      const size_t available = sizeof(buffer) - used;
      const size_t chunk = std::min(available, len);
      memcpy(buffer + used, data, chunk);
      used += chunk;
      data += chunk;
      len -= chunk;
      if (used == sizeof(buffer) && !flush()) return false;
    }
    return true;
  }

  bool append(const char* text) { return append(text, strlen(text)); }

  bool flush() {
    if (used == 0) return true;
    if (file.write(buffer, used) != used) return false;
    used = 0;
    return true;
  }

 private:
  HalFile& file;
  // Fixed stack staging avoids an expansion-sized XHTML heap allocation.
  char buffer[128] = {};
  size_t used = 0;
};

// HTML void elements: legal without a closing tag in HTML, but must be
// self-closed to be well-formed XML.
bool isVoidElement(const char* name, const size_t len) {
  static constexpr const char* VOID_ELEMENTS[] = {"area",  "base", "br",   "col",   "embed",  "hr",    "img",
                                                  "input", "link", "meta", "param", "source", "track", "wbr"};
  return std::any_of(std::begin(VOID_ELEMENTS), std::end(VOID_ELEMENTS),
                     [name, len](const char* v) { return strlen(v) == len && strncmp(v, name, len) == 0; });
}

// True for a well-formed entity reference at html[pos] ('&'): &name; &#123;
// or &#x1F;. On success *end is the index of the ';'.
bool isEntityRef(const std::string& html, const size_t pos, size_t* end) {
  size_t j = pos + 1;
  const size_t n = html.size();
  if (j < n && html[j] == '#') {
    j++;
    if (j < n && (html[j] == 'x' || html[j] == 'X')) j++;
    const size_t digits = j;
    while (j < n && std::isxdigit(static_cast<unsigned char>(html[j]))) j++;
    if (j == digits) return false;
  } else {
    const size_t letters = j;
    while (j < n && std::isalnum(static_cast<unsigned char>(html[j]))) j++;
    if (j == letters) return false;
  }
  if (j >= n || html[j] != ';') return false;
  *end = j;
  return true;
}

// StarDict HTML is tag soup; expat is a strict XML parser. Produce a
// well-formed XHTML document from the fragment: wrap it in a root element,
// lowercase tag names (XML is case-sensitive and the parser matches
// lowercase), self-close void elements (<br> → <br/>), drop stray void
// closers (</br>) and <!…>/<?…> constructs, and escape '&'/'<' characters
// that are not part of markup. Structural damage this cannot repair
// (mismatched tags, unquoted attribute values) surfaces as a parse error and
// the caller falls back to the plain-text path.
bool writeNormalizedXhtml(const std::string& html, HalFile& file) {
  BufferedFileWriter out(file);
  if (!out.append("<html><body>")) return false;

  const size_t n = html.size();
  size_t i = 0;
  while (i < n) {
    const char c = html[i];
    if (c == '<' && i + 1 < n && (html[i + 1] == '!' || html[i + 1] == '?')) {
      // Comment, doctype or processing instruction: drop it entirely.
      const bool isComment = html.compare(i, 4, "<!--") == 0;
      const size_t j = isComment ? html.find("-->", i + 4) : html.find('>', i);
      i = (j == std::string::npos) ? n : j + (isComment ? 3 : 1);
      continue;
    }
    if (c == '<' && i + 1 < n && (html[i + 1] == '/' || std::isalpha(static_cast<unsigned char>(html[i + 1])))) {
      // Find the tag end, honouring quoted attribute values.
      size_t j = i + 1;
      char quote = 0;
      while (j < n) {
        const char d = html[j];
        if (quote) {
          if (d == quote) quote = 0;
        } else if (d == '"' || d == '\'') {
          quote = d;
        } else if (d == '>') {
          break;
        }
        j++;
      }
      if (j == n) {  // unterminated tag: treat the '<' as literal text
        if (!out.append("&lt;")) return false;
        i++;
        continue;
      }

      const bool closing = html[i + 1] == '/';
      const size_t nameStart = i + (closing ? 2 : 1);
      size_t nameEnd = nameStart;
      char nameBuf[16] = {};
      size_t nameLen = 0;
      while (nameEnd < j && std::isalnum(static_cast<unsigned char>(html[nameEnd]))) {
        if (nameLen < sizeof(nameBuf) - 1) {
          nameBuf[nameLen++] = static_cast<char>(std::tolower(static_cast<unsigned char>(html[nameEnd])));
        }
        nameEnd++;
      }
      const bool isVoid = isVoidElement(nameBuf, nameLen);
      if (closing && isVoid) {  // "</br>" — no XML equivalent, drop it
        i = j + 1;
        continue;
      }
      if (!out.append('<')) return false;
      if (closing && !out.append('/')) return false;
      if (!out.append(nameBuf, nameLen)) return false;
      if (!out.append(html.data() + nameEnd, j - nameEnd)) return false;  // attributes verbatim
      if (!closing && isVoid && html[j - 1] != '/' && !out.append('/')) return false;
      if (!out.append('>')) return false;
      i = j + 1;
      continue;
    }
    if (c == '<') {  // stray '<' in text ("x < y")
      if (!out.append("&lt;")) return false;
      i++;
      continue;
    }
    if (c == '&') {
      size_t entityEnd = 0;
      if (isEntityRef(html, i, &entityEnd)) {
        if (!out.append(html.data() + i, entityEnd - i + 1)) return false;
        i = entityEnd + 1;
      } else {  // bare ampersand ("Tom & Jerry")
        if (!out.append("&amp;")) return false;
        i++;
      }
      continue;
    }
    if (!out.append(c)) return false;
    i++;
  }

  return out.append("</body></html>") && out.flush();
}

}  // namespace

std::unique_ptr<Page> DictionaryPages::load(const size_t index) const {
  if (index >= offsets.size()) return nullptr;
  HalFile file;
  if (!Storage.openFileForRead("DHTML", PAGES_PATH, file) || !file.seek(offsets[index])) {
    LOG_ERR("DHTML", "Cannot read definition page %u", static_cast<unsigned>(index));
    return nullptr;
  }
  return Page::deserialize(file);
}

void DictionaryPages::clear() {
  std::vector<uint32_t>{}.swap(offsets);
  Storage.remove(PAGES_PATH);
}

bool buildDictionaryHtmlPages(GfxRenderer& renderer, const std::string& definition, const uint16_t viewportWidth,
                              const uint16_t viewportHeight, DictionaryPages& pagesOut, const size_t firstPages) {
  pagesOut.clear();
  if (const auto heap = layoutHeap();
      heap.freeBytes < MIN_STYLED_FREE_HEAP || heap.largestBlock < MIN_STYLED_MAX_ALLOC) {
    LOG_ERR("DHTML", "Low heap for styled definition (%u free, %u max block)", static_cast<unsigned>(heap.freeBytes),
            static_cast<unsigned>(heap.largestBlock));
    return false;
  }
  // The parser, its text and each page until it is on the card come from PSRAM first where that is routed (5i), as
  // a chapter build's do (Section::startBuild).
  psram::Scope psramFirst;

  {
    HalFile tmp = Storage.open(TMP_HTML_PATH, O_WRITE | O_CREAT | O_TRUNC);
    if (!tmp) {
      LOG_ERR("DHTML", "Cannot create %s", TMP_HTML_PATH);
      return false;
    }
    if (!writeNormalizedXhtml(definition, tmp)) {
      LOG_ERR("DHTML", "Short write to %s", TMP_HTML_PATH);
      return false;
    }
  }  // destructor closes the file before the parser reopens the same path

  HalFile pageFile = Storage.open(PAGES_PATH, O_WRITE | O_CREAT | O_TRUNC);
  if (!pageFile) {
    LOG_ERR("DHTML", "Cannot create %s", PAGES_PATH);
    Storage.remove(TMP_HTML_PATH);
    return false;
  }
  // The offsets outlive the parser.
  pagesOut.offsets.reserve(firstPages ? firstPages : RESERVED_PAGE_OFFSETS);

  bool ok = false;
  const char* limitReason = nullptr;
  bool enoughPages = false;  // firstPages reached: a stop that counts as success
  {
    const std::string tmpPath = TMP_HTML_PATH;  // the parser stores a reference
    // Heap-allocated as Section does — the parser object is far too large for
    // a stack local. Null epub is safe: imageRendering=2 suppresses <img>
    // handling, the only path that dereferences it.
    std::unique_ptr<ChapterHtmlSlimParser> parser;
    parser = makeUniqueNoThrow<ChapterHtmlSlimParser>(
        nullptr, tmpPath, renderer, SETTINGS.getReaderFontId(), SETTINGS.getReaderLineCompression(),
        SETTINGS.extraParagraphSpacing, SETTINGS.paragraphAlignment, viewportWidth, viewportHeight,
        SETTINGS.hyphenationEnabled, SETTINGS.focusReadingEnabled,
        [&pagesOut, &pageFile, &parser, &limitReason, &enoughPages, firstPages](std::unique_ptr<Page> page, uint16_t,
                                                                                uint16_t, uint32_t) {
          if (limitReason || enoughPages) return;
          // Name the limit that fired. The causes mean different things -- the
          // page cap says the definition is genuinely too big, the heap floor
          // says only that this moment was a bad one, and the card write that the
          // card is full or failing -- and a single "exceeded the budget" message
          // cannot tell them apart.
          const auto heap = layoutHeap();
          if (pagesOut.offsets.size() >= MAX_STYLED_PAGES) {
            limitReason = "page count";
          } else if (heap.freeBytes < MIN_STYLED_RETAIN_HEAP || heap.largestBlock < MIN_STYLED_RETAIN_ALLOC) {
            limitReason = "free heap";
          } else {
            // The page goes to the card at once and its memory with it; only its offset stays.
            const size_t at = pageFile.position();
            if (!page->serialize(pageFile) || pageFile.position() <= at) {
              limitReason = "card write";
            } else {
              pagesOut.offsets.push_back(static_cast<uint32_t>(at));
              if (firstPages > 0 && pagesOut.offsets.size() >= firstPages) {
                enoughPages = true;
                parser->requestStop();
              }
              return;
            }
          }
          LOG_ERR("DHTML", "Styled definition stopped on %s (pages=%u free=%u contig=%u)", limitReason,
                  static_cast<unsigned>(pagesOut.offsets.size()), static_cast<unsigned>(heap.freeBytes),
                  static_cast<unsigned>(heap.largestBlock));
          parser->requestStop();
        },
        /*embeddedStyle=*/false, /*contentBase=*/"", /*imageBasePath=*/"", /*imageRendering=*/2);
    if (!parser) {
      LOG_ERR("DHTML", "OOM: ChapterHtmlSlimParser");
    } else {
      parser->setTextSpacing(SETTINGS.getCharacterSpacing(), SETTINGS.wordSpacing);
      parser->setParagraphIndentSpaces(SETTINGS.paragraphIndentSpaces);
      ok = parser->parseAndBuildPages() || enoughPages;  // closes the file on both outcomes
    }
  }
  Storage.remove(TMP_HTML_PATH);
  if (!pageFile.close() && !limitReason) {
    LOG_ERR("DHTML", "Cannot finish %s", PAGES_PATH);
    limitReason = "card write";
  }

  if (!ok || limitReason || pagesOut.empty()) {
    if (!ok && !limitReason) {
      LOG_ERR("DHTML", "Definition parse/layout failed");
    } else if (!limitReason && pagesOut.empty()) {
      LOG_ERR("DHTML", "Definition produced no styled pages");
    }
    pagesOut.clear();
    return false;
  }
  return true;
}
