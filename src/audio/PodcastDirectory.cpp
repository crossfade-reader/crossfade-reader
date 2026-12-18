#include "PodcastDirectory.h"

#include <PsramAlloc.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#include "radio/RadioJson.h"

namespace audio::podcast::dir {

namespace json = radio::json;

namespace {

constexpr Category kCategories[] = {
    {1301, "Arts"},
    {1321, "Business"},
    {1303, "Comedy"},
    {1304, "Education"},
    {1483, "Fiction"},
    {1511, "Government"},
    {1512, "Health & Fitness"},
    {1487, "History"},
    {1305, "Kids & Family"},
    {1502, "Leisure"},
    {1310, "Music"},
    {1489, "News"},
    {1314, "Religion & Spirituality"},
    {1533, "Science"},
    {1324, "Society & Culture"},
    {1545, "Sports"},
    {1318, "Technology"},
    {1488, "True Crime"},
    {1309, "TV & Film"},
};
constexpr int kCategoryCount = static_cast<int>(sizeof(kCategories) / sizeof(kCategories[0]));

// Apple's countries for podcasts, as its chart server answers them (Montenegro, Gabon and Iraq did not, 2026-12-14).
constexpr Country kCountries[] = {
    {"al", "Albania"},
    {"dz", "Algeria"},
    {"ao", "Angola"},
    {"ai", "Anguilla"},
    {"ag", "Antigua and Barbuda"},
    {"ar", "Argentina"},
    {"am", "Armenia"},
    {"au", "Australia"},
    {"at", "Austria"},
    {"az", "Azerbaijan"},
    {"bs", "Bahamas"},
    {"bh", "Bahrain"},
    {"bb", "Barbados"},
    {"by", "Belarus"},
    {"be", "Belgium"},
    {"bz", "Belize"},
    {"bj", "Benin"},
    {"bm", "Bermuda"},
    {"bt", "Bhutan"},
    {"bo", "Bolivia"},
    {"ba", "Bosnia and Herzegovina"},
    {"bw", "Botswana"},
    {"br", "Brazil"},
    {"vg", "British Virgin Islands"},
    {"bn", "Brunei"},
    {"bg", "Bulgaria"},
    {"bf", "Burkina Faso"},
    {"kh", "Cambodia"},
    {"cm", "Cameroon"},
    {"ca", "Canada"},
    {"cv", "Cape Verde"},
    {"ky", "Cayman Islands"},
    {"td", "Chad"},
    {"cl", "Chile"},
    {"cn", "China"},
    {"co", "Colombia"},
    {"cg", "Congo"},
    {"cr", "Costa Rica"},
    {"ci", "C\xC3\xB4te d'Ivoire"},
    {"hr", "Croatia"},
    {"cy", "Cyprus"},
    {"cz", "Czechia"},
    {"dk", "Denmark"},
    {"dm", "Dominica"},
    {"do", "Dominican Republic"},
    {"ec", "Ecuador"},
    {"eg", "Egypt"},
    {"sv", "El Salvador"},
    {"ee", "Estonia"},
    {"sz", "Eswatini"},
    {"fj", "Fiji"},
    {"fi", "Finland"},
    {"fr", "France"},
    {"gm", "Gambia"},
    {"ge", "Georgia"},
    {"de", "Germany"},
    {"gh", "Ghana"},
    {"gr", "Greece"},
    {"gd", "Grenada"},
    {"gt", "Guatemala"},
    {"gw", "Guinea-Bissau"},
    {"gy", "Guyana"},
    {"hn", "Honduras"},
    {"hk", "Hong Kong"},
    {"hu", "Hungary"},
    {"is", "Iceland"},
    {"in", "India"},
    {"id", "Indonesia"},
    {"ie", "Ireland"},
    {"il", "Israel"},
    {"it", "Italy"},
    {"jm", "Jamaica"},
    {"jp", "Japan"},
    {"jo", "Jordan"},
    {"kz", "Kazakhstan"},
    {"ke", "Kenya"},
    {"xk", "Kosovo"},
    {"kw", "Kuwait"},
    {"kg", "Kyrgyzstan"},
    {"la", "Laos"},
    {"lv", "Latvia"},
    {"lb", "Lebanon"},
    {"lr", "Liberia"},
    {"ly", "Libya"},
    {"lt", "Lithuania"},
    {"lu", "Luxembourg"},
    {"mo", "Macao"},
    {"mg", "Madagascar"},
    {"mw", "Malawi"},
    {"my", "Malaysia"},
    {"mv", "Maldives"},
    {"ml", "Mali"},
    {"mt", "Malta"},
    {"mr", "Mauritania"},
    {"mu", "Mauritius"},
    {"mx", "Mexico"},
    {"fm", "Micronesia"},
    {"md", "Moldova"},
    {"mn", "Mongolia"},
    {"ms", "Montserrat"},
    {"ma", "Morocco"},
    {"mz", "Mozambique"},
    {"mm", "Myanmar"},
    {"na", "Namibia"},
    {"nr", "Nauru"},
    {"np", "Nepal"},
    {"nl", "Netherlands"},
    {"nz", "New Zealand"},
    {"ni", "Nicaragua"},
    {"ne", "Niger"},
    {"ng", "Nigeria"},
    {"mk", "North Macedonia"},
    {"no", "Norway"},
    {"om", "Oman"},
    {"pk", "Pakistan"},
    {"pw", "Palau"},
    {"pa", "Panama"},
    {"pg", "Papua New Guinea"},
    {"py", "Paraguay"},
    {"pe", "Peru"},
    {"ph", "Philippines"},
    {"pl", "Poland"},
    {"pt", "Portugal"},
    {"qa", "Qatar"},
    {"ro", "Romania"},
    {"ru", "Russia"},
    {"rw", "Rwanda"},
    {"kn", "Saint Kitts and Nevis"},
    {"lc", "Saint Lucia"},
    {"vc", "Saint Vincent and the Grenadines"},
    {"st", "S\xC3\xA3o Tom\xC3\xA9 and Pr\xC3\xADncipe"},
    {"sa", "Saudi Arabia"},
    {"sn", "Senegal"},
    {"rs", "Serbia"},
    {"sc", "Seychelles"},
    {"sl", "Sierra Leone"},
    {"sg", "Singapore"},
    {"sk", "Slovakia"},
    {"si", "Slovenia"},
    {"sb", "Solomon Islands"},
    {"za", "South Africa"},
    {"kr", "South Korea"},
    {"es", "Spain"},
    {"lk", "Sri Lanka"},
    {"sr", "Suriname"},
    {"se", "Sweden"},
    {"ch", "Switzerland"},
    {"tw", "Taiwan"},
    {"tj", "Tajikistan"},
    {"tz", "Tanzania"},
    {"th", "Thailand"},
    {"to", "Tonga"},
    {"tt", "Trinidad and Tobago"},
    {"tn", "Tunisia"},
    {"tr", "T\xC3\xBCrkiye"},
    {"tm", "Turkmenistan"},
    {"tc", "Turks and Caicos Islands"},
    {"ug", "Uganda"},
    {"ua", "Ukraine"},
    {"ae", "United Arab Emirates"},
    {"gb", "United Kingdom"},
    {"us", "United States"},
    {"uy", "Uruguay"},
    {"uz", "Uzbekistan"},
    {"vu", "Vanuatu"},
    {"ve", "Venezuela"},
    {"vn", "Vietnam"},
    {"ye", "Yemen"},
    {"zm", "Zambia"},
    {"zw", "Zimbabwe"},
};
constexpr int kCountryCount = static_cast<int>(sizeof(kCountries) / sizeof(kCountries[0]));

// I18n's language codes and the country each is mostly spoken in. Catalan and Valencian: Spain. Persian has no Apple
// country (nor do the languages not listed): the United States then.
struct LanguageCountry {
  const char* language;
  const char* country;
};
constexpr LanguageCountry kLanguageCountries[] = {
    {"EN", "us"},  {"AR", "sa"}, {"AZ", "az"}, {"BE", "by"}, {"BG", "bg"}, {"BS", "ba"}, {"CA", "es"},
    {"CAV", "es"}, {"CS", "cz"}, {"DA", "dk"}, {"DE", "de"}, {"ES", "es"}, {"FI", "fi"}, {"FR", "fr"},
    {"HE", "il"},  {"HU", "hu"}, {"ID", "id"}, {"IT", "it"}, {"KK", "kz"}, {"LT", "lt"}, {"NB", "no"},
    {"NL", "nl"},  {"PL", "pl"}, {"PT", "br"}, {"P2", "pt"}, {"RO", "ro"}, {"RU", "ru"}, {"SK", "sk"},
    {"SI", "si"},  {"SV", "se"}, {"TR", "tr"}, {"UK", "ua"}, {"VI", "vn"},
};

bool isHttp(const char* url) { return strncmp(url, "http://", 7) == 0 || strncmp(url, "https://", 8) == 0; }

const char* skipSpace(const char* p, const char* end) {
  while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
  return p;
}

// One past the value that starts at p (an object, an array, a string or a word); nullptr when it does not end there.
const char* valueEnd(const char* p, const char* end) {
  if (p >= end) return nullptr;
  if (*p == '"') return json::skipString(p, end);
  if (*p == '{' || *p == '[') {
    int depth = 0;
    while (p < end) {
      if (*p == '"') {
        p = json::skipString(p, end);
        if (!p) return nullptr;
        continue;
      }
      if (*p == '{' || *p == '[') {
        depth++;
      } else if ((*p == '}' || *p == ']') && --depth == 0) {
        return p + 1;
      }
      ++p;
    }
    return nullptr;
  }
  while (p < end && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') ++p;
  return p;
}

// The value of `key` among the object's own members ([obj, objEnd), its braces included): [vs, ve).
bool valueOf(const char* obj, const char* objEnd, const char* key, const char*& vs, const char*& ve) {
  if (obj >= objEnd || *obj != '{') return false;
  const size_t keyLen = strlen(key);
  const char* p = obj + 1;
  for (;;) {
    p = skipSpace(p, objEnd);
    if (p < objEnd && *p == ',') p = skipSpace(p + 1, objEnd);
    if (p >= objEnd || *p != '"') return false;  // its end, or not an object's member
    const char* keyEnd = json::skipString(p, objEnd);
    if (!keyEnd) return false;
    const bool match = static_cast<size_t>(keyEnd - p) == keyLen + 2 && memcmp(p + 1, key, keyLen) == 0;
    p = skipSpace(keyEnd, objEnd);
    if (p >= objEnd || *p != ':') return false;
    p = skipSpace(p + 1, objEnd);
    const char* e = valueEnd(p, objEnd);
    if (!e) return false;
    if (match) {
      vs = p;
      ve = e;
      return true;
    }
    p = e;
  }
}

// The text of `key` in the object that is the value of `outer`: {"im:name": {"label": "..."}}.
bool innerText(const char* obj, const char* objEnd, const char* outer, const char* key, char* out, const size_t cap) {
  if (cap) out[0] = '\0';
  const char* vs;
  const char* ve;
  if (!valueOf(obj, objEnd, outer, vs, ve) || *vs != '{') return false;
  return json::field(vs, ve, key, out, cap);
}

// The value of the first member named `key` at any depth (the lists sit one or two objects down in the answers).
// A list cut short by the end of the text ends there.
bool findValue(const char* p, const char* end, const char* key, const char*& vs, const char*& ve) {
  const size_t keyLen = strlen(key);
  while (p < end) {
    if (*p != '"') {
      ++p;
      continue;
    }
    const char* strEnd = json::skipString(p, end);
    if (!strEnd) return false;
    const bool match = static_cast<size_t>(strEnd - p) == keyLen + 2 && memcmp(p + 1, key, keyLen) == 0;
    const char* q = skipSpace(strEnd, end);
    p = strEnd;
    if (!match || q >= end || *q != ':') continue;
    q = skipSpace(q + 1, end);
    if (q >= end) return false;
    vs = q;
    ve = valueEnd(q, end);
    if (!ve) ve = end;
    return true;
  }
  return false;
}

// The objects of a list ([ls, le): an array, or one object where a list of one is given as the object alone).
template <typename Fn>
void eachObject(const char* ls, const char* le, Fn fn) {
  if (*ls == '{') {
    const char* p = ls;
    const char* os;
    const char* oe;
    if (json::nextObject(p, le, os, oe)) fn(os, oe);
    return;
  }
  if (*ls != '[') return;
  const char* p = ls + 1;
  const char* os;
  const char* oe;
  while (json::nextObject(p, le, os, oe)) {
    if (!fn(os, oe)) return;
  }
}

uint64_t number(const char* s) { return static_cast<uint64_t>(strtoull(s, nullptr, 10)); }

void lowerCountry(const char* in, char out[3]) {
  out[0] = out[1] = out[2] = '\0';
  for (int i = 0; i < 2 && in && in[i]; i++) {
    const char c = in[i];
    out[i] = c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c >= 'a' && c <= 'z' ? c : 'x';
  }
  if (!out[0] || !out[1]) {
    out[0] = 'u';
    out[1] = 's';
  }
}

bool fits(const int n, const size_t cap) { return n > 0 && static_cast<size_t>(n) < cap; }

// --- Apple ------------------------------------------------------------------------------------------------------

bool appleSearch(const char* text, const char* country, const int limit, char* out, const size_t cap) {
  char term[200];
  if (!urlEncode(text, term, sizeof(term)) || !term[0]) return false;
  char cc[3];
  lowerCountry(country, cc);
  return fits(
      snprintf(out, cap, "https://itunes.apple.com/search?media=podcast&entity=podcast&limit=%d&country=%s&term=%s",
               limit, cc, term),
      cap);
}

bool appleTop(const char* country, const int limit, char* out, const size_t cap) {
  char cc[3];
  lowerCountry(country, cc);
  return fits(
      snprintf(out, cap, "https://rss.marketingtools.apple.com/api/v2/%s/podcasts/top/%d/podcasts.json", cc, limit),
      cap);
}

bool appleCategoryTop(const char* country, const int category, const int limit, char* out, const size_t cap) {
  char cc[3];
  lowerCountry(country, cc);
  return fits(
      snprintf(out, cap, "https://itunes.apple.com/%s/rss/toppodcasts/limit=%d/genre=%d/json", cc, limit, category),
      cap);
}

bool appleLookup(const uint64_t id, const char* country, char* out, const size_t cap) {
  if (id == 0) return false;
  char cc[3];
  lowerCountry(country, cc);
  return fits(snprintf(out, cap, "https://itunes.apple.com/lookup?id=%llu&entity=podcast&country=%s",
                       static_cast<unsigned long long>(id), cc),
              cap);
}

// A search's or a lookup's answer: {"resultCount": n, "results": [{...}, ...]}.
int readSearch(const char* body, const size_t length, FoundList& out) {
  const char* end = body + length;
  const char* ls;
  const char* le;
  if (!findValue(body, end, "results", ls, le) || *ls != '[') return -1;
  int added = 0;
  char tmp[600];
  eachObject(ls, le, [&](const char* os, const char* oe) {
    json::field(os, oe, "kind", tmp, sizeof(tmp));
    if (tmp[0] && strcmp(tmp, "podcast") != 0) return true;
    // Without its feed's address a show cannot be subscribed to: Apple lists a few such (a show of its own service).
    json::field(os, oe, "feedUrl", tmp, sizeof(tmp));
    if (!isHttp(tmp) || strlen(tmp) >= sizeof(Found::feedUrl)) return true;
    Found* f = out.add();
    if (!f) return false;
    snprintf(f->feedUrl, sizeof(f->feedUrl), "%s", tmp);
    if (!json::field(os, oe, "collectionName", tmp, sizeof(tmp)) || !tmp[0])
      json::field(os, oe, "trackName", tmp, sizeof(tmp));
    cleanText(tmp, f->name, sizeof(f->name));
    json::field(os, oe, "artistName", tmp, sizeof(tmp));
    cleanText(tmp, f->author, sizeof(f->author));
    json::field(os, oe, "primaryGenreName", tmp, sizeof(tmp));
    cleanText(tmp, f->genre, sizeof(f->genre));
    json::field(os, oe, "collectionId", tmp, sizeof(tmp));
    f->id = number(tmp);
    json::field(os, oe, "trackCount", tmp, sizeof(tmp));
    const uint64_t episodes = number(tmp);
    f->episodes = static_cast<uint16_t>(episodes > 65535 ? 65535 : episodes);
    // A show's own mark says "notExplicit" even for explicit shows (2026-12-14): its episodes' mark and the rating
    // say it.
    json::field(os, oe, "collectionExplicitness", tmp, sizeof(tmp));
    f->explicitShow = strcmp(tmp, "explicit") == 0;
    json::field(os, oe, "trackExplicitness", tmp, sizeof(tmp));
    f->explicitShow = f->explicitShow || strcmp(tmp, "explicit") == 0;
    json::field(os, oe, "contentAdvisoryRating", tmp, sizeof(tmp));
    f->explicitShow = f->explicitShow || strncmp(tmp, "Expli", 5) == 0;
    if (!json::field(os, oe, "artworkUrl100", tmp, sizeof(tmp)) || !tmp[0]) {
      if (!json::field(os, oe, "artworkUrl600", tmp, sizeof(tmp)) || !tmp[0])
        json::field(os, oe, "artworkUrl60", tmp, sizeof(tmp));
    }
    if (strlen(tmp) < sizeof(f->artwork)) snprintf(f->artwork, sizeof(f->artwork), "%s", tmp);
    if (!f->name[0]) {
      out.pop();
      return true;
    }
    added++;
    return true;
  });
  return added;
}

// A country's top shows: {"feed": {..., "results": [{"id": "...", "name": ..., "genres": [{"name": ...}]}, ...]}}.
int readTop(const char* body, const size_t length, FoundList& out) {
  const char* end = body + length;
  const char* ls;
  const char* le;
  if (!findValue(body, end, "results", ls, le) || *ls != '[') return -1;
  int added = 0;
  char tmp[600];
  eachObject(ls, le, [&](const char* os, const char* oe) {
    Found* f = out.add();
    if (!f) return false;
    json::field(os, oe, "name", tmp, sizeof(tmp));
    cleanText(tmp, f->name, sizeof(f->name));
    json::field(os, oe, "artistName", tmp, sizeof(tmp));
    cleanText(tmp, f->author, sizeof(f->author));
    json::field(os, oe, "id", tmp, sizeof(tmp));
    f->id = number(tmp);
    json::field(os, oe, "artworkUrl100", tmp, sizeof(tmp));
    if (strlen(tmp) < sizeof(f->artwork)) snprintf(f->artwork, sizeof(f->artwork), "%s", tmp);
    // Apple spells it "Explict" in this list.
    json::field(os, oe, "contentAdvisoryRating", tmp, sizeof(tmp));
    f->explicitShow = strncmp(tmp, "Expli", 5) == 0;
    const char* gs;
    const char* ge;
    if (valueOf(os, oe, "genres", gs, ge) && *gs == '[') {
      eachObject(gs, ge, [&](const char* g, const char* gEnd) {
        json::field(g, gEnd, "name", tmp, sizeof(tmp));
        cleanText(tmp, f->genre, sizeof(f->genre));
        return false;  // the first one
      });
    }
    if (!f->name[0] || f->id == 0) {
      out.pop();
      return true;
    }
    added++;
    return true;
  });
  return added;
}

// A category's top shows (Apple's older chart): {"feed": {..., "entry": [{"im:name": {"label": ...}, ...}]}}.
int readCategory(const char* body, const size_t length, FoundList& out) {
  const char* end = body + length;
  const char* ls;
  const char* le;
  if (!findValue(body, end, "feed", ls, le) || *ls != '{') return -1;
  // A chart with no shows has no "entry" at all.
  const char* es;
  const char* ee;
  if (!findValue(ls, le, "entry", es, ee)) return 0;
  int added = 0;
  char* tmp = static_cast<char*>(psram::alloc(kAboutBytes + 200));
  if (!tmp) return -1;
  const size_t cap = kAboutBytes + 200;
  eachObject(es, ee, [&](const char* os, const char* oe) {
    Found* f = out.add();
    if (!f) return false;
    innerText(os, oe, "im:name", "label", tmp, cap);
    cleanText(tmp, f->name, sizeof(f->name));
    innerText(os, oe, "im:artist", "label", tmp, cap);
    cleanText(tmp, f->author, sizeof(f->author));
    const char* is;
    const char* ie;
    if (valueOf(os, oe, "id", is, ie) && *is == '{') {
      innerText(is, ie, "attributes", "im:id", tmp, cap);
      f->id = number(tmp);
    }
    if (valueOf(os, oe, "category", is, ie) && *is == '{') {
      innerText(is, ie, "attributes", "label", tmp, cap);
      cleanText(tmp, f->genre, sizeof(f->genre));
    }
    // The pictures, smallest first: the largest one's address (any size is made from it).
    if (valueOf(os, oe, "im:image", is, ie) && *is == '[') {
      eachObject(is, ie, [&](const char* g, const char* gEnd) {
        json::field(g, gEnd, "label", tmp, cap);
        if (strlen(tmp) < sizeof(f->artwork)) snprintf(f->artwork, sizeof(f->artwork), "%s", tmp);
        return true;
      });
    }
    if (!f->name[0] || f->id == 0) {
      out.pop();
      return true;
    }
    innerText(os, oe, "summary", "label", tmp, cap);
    out.setAbout(out.count() - 1, tmp);
    added++;
    return true;
  });
  free(tmp);
  return added;
}

int appleRead(const Answer kind, const char* body, const size_t length, FoundList& out) {
  if (!body || length == 0) return -1;
  switch (kind) {
    case Answer::Search:
      return readSearch(body, length, out);
    case Answer::Top:
      return readTop(body, length, out);
    case Answer::Category:
      return readCategory(body, length, out);
  }
  return -1;
}

constexpr Source kApple = {"Apple Podcasts", appleSearch, appleTop, appleCategoryTop, appleLookup, appleRead};

// "https://www.Host.com/path/" as "host.com/path" (into out), for sameFeed().
void feedKey(const char* url, char* out, const size_t cap) {
  if (!cap) return;
  const char* p = url ? url : "";
  while (*p == ' ') p++;
  if (strncmp(p, "https://", 8) == 0) {
    p += 8;
  } else if (strncmp(p, "http://", 7) == 0) {
    p += 7;
  }
  if (strncmp(p, "www.", 4) == 0) p += 4;
  size_t n = 0;
  bool inHost = true;
  for (; *p && n + 1 < cap; p++) {
    if (*p == '/') inHost = false;
    char c = *p;
    if (inHost && c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    out[n++] = c;
  }
  while (n > 0 && (out[n - 1] == '/' || out[n - 1] == ' ')) n--;
  out[n] = '\0';
}

}  // namespace

// --- The list ----------------------------------------------------------------------------------------------------

FoundList::~FoundList() {
  free(items_);
  free(about_);
}

bool FoundList::reserve() {
  if (!items_) items_ = static_cast<Found*>(psram::alloc(sizeof(Found) * static_cast<size_t>(capacity_)));
  return items_ != nullptr;
}

Found* FoundList::add() {
  if (!reserve() || count_ >= capacity_) return nullptr;
  Found* f = new (&items_[count_]) Found();
  if (about_) about_[count_][0] = '\0';
  count_++;
  return f;
}

void FoundList::pop() {
  if (count_ > 0) count_--;
}

const char* FoundList::about(const int i) const { return about_ && i >= 0 && i < count_ ? about_[i] : ""; }

void FoundList::setAbout(const int i, const char* text) {
  if (i < 0 || i >= count_ || !text || !text[0]) return;
  if (!about_) {
    about_ =
        static_cast<char (*)[kAboutBytes]>(psram::alloc(sizeof(char[kAboutBytes]) * static_cast<size_t>(capacity_)));
    if (!about_) return;
    for (int k = 0; k < capacity_; k++) about_[k][0] = '\0';
  }
  cleanText(text, about_[i], kAboutBytes);
}

// --- Tables ------------------------------------------------------------------------------------------------------

int categoryCount() { return kCategoryCount; }
const Category& category(const int i) { return kCategories[i < 0 || i >= kCategoryCount ? 0 : i]; }

int countryCount() { return kCountryCount; }
const Country& country(const int i) { return kCountries[i < 0 || i >= kCountryCount ? 0 : i]; }

int countryIndex(const char* code) {
  if (!code) return -1;
  for (int i = 0; i < kCountryCount; i++) {
    if (strcmp(kCountries[i].code, code) == 0) return i;
  }
  return -1;
}

const char* countryForLanguage(const char* languageCode) {
  for (const LanguageCountry& lc : kLanguageCountries) {
    if (languageCode && strcmp(lc.language, languageCode) == 0 && countryIndex(lc.country) >= 0) return lc.country;
  }
  return "us";
}

const Source& apple() { return kApple; }

// --- Text --------------------------------------------------------------------------------------------------------

bool artworkAt(const char* artwork, const int size, char* out, const size_t cap) {
  if (!cap) return false;
  out[0] = '\0';
  if (!artwork || !isHttp(artwork) || size <= 0) return false;
  const char* slash = strrchr(artwork, '/');
  // Apple's last part: "<w>x<h>" and letters, then ".jpg", ".png" or ".webp".
  const char* q = slash ? slash + 1 : "";
  bool sized = false;
  if (*q >= '0' && *q <= '9') {
    while (*q >= '0' && *q <= '9') q++;
    if (*q == 'x' && q[1] >= '0' && q[1] <= '9') {
      q++;
      while (*q >= '0' && *q <= '9') q++;
      while (*q >= 'a' && *q <= 'z') q++;
      sized = *q == '.' && (strcmp(q, ".jpg") == 0 || strcmp(q, ".png") == 0 || strcmp(q, ".webp") == 0);
    }
  }
  const bool secure = strncmp(artwork, "https://", 8) == 0;
  const char* host = artwork + (secure ? 8 : 7);
  const char* hostEnd = strchr(host, '/');
  const size_t hostLen = hostEnd ? static_cast<size_t>(hostEnd - host) : strlen(host);
  constexpr char kApplePictures[] = ".mzstatic.com";
  constexpr size_t kTail = sizeof(kApplePictures) - 1;
  const bool apple = hostLen > kTail && memcmp(host + hostLen - kTail, kApplePictures, kTail) == 0;
  int n;
  if (sized && apple) {
    n = snprintf(out, cap, "http://%.*s%dx%dbb.jpg", static_cast<int>(slash + 1 - host), host, size, size);
  } else {
    n = snprintf(out, cap, "%s", artwork);
  }
  if (!fits(n, cap)) {
    out[0] = '\0';
    return false;
  }
  return true;
}

bool sameFeed(const char* a, const char* b) {
  char ka[520];
  char kb[520];
  feedKey(a, ka, sizeof(ka));
  feedKey(b, kb, sizeof(kb));
  return ka[0] && strcmp(ka, kb) == 0;
}

bool sameName(const char* a, const char* b) {
  if (!a || !b) return false;
  while (*a == ' ') a++;
  while (*b == ' ') b++;
  size_t na = strlen(a);
  size_t nb = strlen(b);
  while (na > 0 && a[na - 1] == ' ') na--;
  while (nb > 0 && b[nb - 1] == ' ') nb--;
  if (na == 0 || na != nb) return false;
  for (size_t i = 0; i < na; i++) {
    char x = a[i];
    char y = b[i];
    if (x >= 'A' && x <= 'Z') x = static_cast<char>(x - 'A' + 'a');
    if (y >= 'A' && y <= 'Z') y = static_cast<char>(y - 'A' + 'a');
    if (x != y) return false;
  }
  return true;
}

bool urlEncode(const char* text, char* out, const size_t cap) {
  static const char* kHex = "0123456789ABCDEF";
  if (!cap) return false;
  size_t n = 0;
  for (const char* p = text ? text : ""; *p; p++) {
    const uint8_t c = static_cast<uint8_t>(*p);
    const bool plain = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '-' ||
                       c == '_' || c == '.' || c == '~';
    if (n + (plain ? 1 : 3) >= cap) {
      out[n] = '\0';
      return false;
    }
    if (plain) {
      out[n++] = static_cast<char>(c);
    } else {
      out[n++] = '%';
      out[n++] = kHex[c >> 4];
      out[n++] = kHex[c & 15];
    }
  }
  out[n] = '\0';
  return true;
}

void cleanText(const char* in, char* out, const size_t cap) {
  if (!cap) return;
  size_t n = 0;
  bool space = false;
  bool cut = false;
  for (const char* p = in ? in : ""; *p; p++) {
    const uint8_t c = static_cast<uint8_t>(*p);
    if (c < 0x20 || c == ' ') {
      space = n > 0;
      continue;
    }
    if (space) {
      if (n + 1 >= cap) {
        cut = true;
        break;
      }
      out[n++] = ' ';
      space = false;
    }
    if (n + 1 >= cap) {
      cut = true;
      break;
    }
    out[n++] = static_cast<char>(c);
  }
  if (cut && n > 0) {
    // Not in the middle of a character.
    size_t k = n - 1;
    while (k > 0 && (static_cast<uint8_t>(out[k]) & 0xC0) == 0x80) k--;
    const uint8_t lead = static_cast<uint8_t>(out[k]);
    const size_t want = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
    if (n - k < want) n = k;
  }
  while (n > 0 && out[n - 1] == ' ') n--;
  out[n] = '\0';
}

uint32_t hashText(const char* s) {
  uint32_t h = 2166136261u;
  for (const char* p = s ? s : ""; *p; p++) {
    h ^= static_cast<uint8_t>(*p);
    h *= 16777619u;
  }
  return h;
}

}  // namespace audio::podcast::dir
