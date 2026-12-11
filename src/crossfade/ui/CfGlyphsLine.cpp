#include "CfGlyphsLine.h"

#include <cstdio>
#include <cstring>

namespace cf::glyph {

namespace {

char lower(const char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }
char upper(const char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 32) : c; }

// Letters and digits only, lower case: "Hammersmith & City" and "hammersmith-city" both give "hammersmithcity".
void fold(const char* s, char* out, const size_t cap) {
  size_t n = 0;
  for (; s && *s && n + 1 < cap; ++s) {
    const char c = lower(*s);
    if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[n++] = c;
  }
  out[n] = '\0';
}

struct London {
  const char* key;  // the folded TfL line id (also the folded name, but for the two below)
  const char* name;
  const char* abbr;
};
const London kLondon[] = {
    {"bakerloo", "Bakerloo", "BAK"},
    {"central", "Central", "CEN"},
    {"circle", "Circle", "CIR"},
    {"district", "District", "DIS"},
    {"hammersmithcity", "Hammersmith & City", "H&C"},
    {"jubilee", "Jubilee", "JUB"},
    {"metropolitan", "Metropolitan", "MET"},
    {"northern", "Northern", "NOR"},
    {"piccadilly", "Piccadilly", "PIC"},
    {"victoria", "Victoria", "VIC"},
    {"waterloocity", "Waterloo & City", "W&C"},
    {"elizabeth", "Elizabeth", "ELZ"},
    {"elizabethline", "Elizabeth", "ELZ"},
    {"dlr", "DLR", "DLR"},
    {"londonoverground", "Overground", "OVG"},
    {"liberty", "Liberty", "LIB"},
    {"lioness", "Lioness", "LIO"},
    {"mildmay", "Mildmay", "MIL"},
    {"suffragette", "Suffragette", "SUF"},
    {"weaver", "Weaver", "WEA"},
    {"windrush", "Windrush", "WIN"},
    {"tram", "Tram", "TRM"},
};

LineMark subway(const char* route) {
  LineMark m;
  char r[8];
  size_t n = 0;
  for (; route[n] && n + 1 < sizeof(r); ++n) r[n] = upper(route[n]);
  r[n] = '\0';
  if (n == 0 || route[n]) return m;  // empty, or too long to be a route
  if (strcmp(r, "GS") == 0 || strcmp(r, "FS") == 0 || strcmp(r, "H") == 0) {
    snprintf(m.text, sizeof(m.text), "S");
  } else if (strcmp(r, "SI") == 0 || strcmp(r, "SIR") == 0) {
    snprintf(m.text, sizeof(m.text), "SI");
  } else if (n == 2 && r[1] == 'X') {
    snprintf(m.text, sizeof(m.text), "%c", r[0]);  // an express ("6X", "7X", "FX"): the line's own mark
  } else if (n <= 2) {
    snprintf(m.text, sizeof(m.text), "%s", r);
  } else {
    return m;
  }
  m.shape = LineMark::Shape::Disc;
  return m;
}

LineMark london(const char* line) {
  LineMark m;
  char key[24];
  fold(line, key, sizeof(key));
  if (!key[0]) return m;
  m.shape = LineMark::Shape::Bar;
  for (const London& l : kLondon) {
    if (strcmp(key, l.key) == 0) {
      snprintf(m.text, sizeof(m.text), "%s", l.abbr);
      snprintf(m.full, sizeof(m.full), "%s", l.name);
      return m;
    }
  }
  // A line the table does not have: its name as given with the first letter raised, and its first three letters.
  snprintf(m.full, sizeof(m.full), "%s", line);
  m.full[0] = upper(m.full[0]);
  for (int i = 0; i < 3 && key[i]; ++i) {
    m.text[i] = upper(key[i]);
    m.text[i + 1] = '\0';
  }
  return m;
}

// The plain mark: up to four letters or digits of the code, in capitals.
LineMark plain(const char* code) {
  LineMark m;
  size_t n = 0;
  for (const char* p = code; *p && n + 1 < sizeof(m.text); ++p) {
    const char c = upper(*p);
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '&') m.text[n++] = c;
  }
  m.text[n] = '\0';
  if (n > 0) m.shape = LineMark::Shape::Bar;
  return m;
}

}  // namespace

LineMark lineMark(const int style, const char* line, const char* feedRoute) {
  const char* name = line && *line ? line : feedRoute && *feedRoute ? feedRoute : "";
  if (style == 1) return subway(name);
  if (style == 3) return london(name);
  if (style == 4) return plain(name);
  return LineMark{};
}

}  // namespace cf::glyph
