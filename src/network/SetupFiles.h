#pragma once

#include <CalSubscriptions.h>

#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// Editing the text of the set-up files for the Set-up page: the podcast feeds (/podcasts/feeds.txt) and the
// calendars (/data/calendars.txt). These files hold addresses that can carry a private token, so everything a page
// may see is an Entry: an id and a name, never the address. Pure text functions (no card access), tested on the
// host (test/web_setup).
namespace setupfiles {

struct Entry {
  uint32_t id = 0;   // hash of the line's address: what a removal names
  std::string name;  // a calendar's own name, a show's title, or the address's host
};

constexpr size_t MAX_FEEDS = 32;                    // audio::podcast::kMaxFeeds
constexpr size_t MAX_FEED_LEN = 500;
constexpr size_t MAX_CALENDARS = cal::kMaxCalendars;
constexpr size_t MAX_NAME_LEN = 23;                 // cal::Subscription::name holds 24 bytes

namespace detail {

struct Line {
  size_t begin;  // offset of the line's text
  size_t end;    // offset of its newline (or the text's end)
};

inline std::vector<Line> splitLines(const std::string& text) {
  std::vector<Line> lines;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    lines.push_back({pos, nl});
    pos = nl + 1;
  }
  return lines;
}

inline std::string trimmed(const std::string& s) {
  size_t a = 0, b = s.size();
  while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r')) a++;
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r')) b--;
  // A byte-order mark at the very start of a file.
  if (a == 0 && b >= 3 && static_cast<uint8_t>(s[0]) == 0xEF && static_cast<uint8_t>(s[1]) == 0xBB &&
      static_cast<uint8_t>(s[2]) == 0xBF)
    a = 3;
  return s.substr(a, b - a);
}

inline bool isComment(const std::string& line) { return line.empty() || line[0] == '#'; }

// "https://feeds.example.org/path?x" -> "feeds.example.org"; "" when it is not an http(s) address.
inline std::string hostOf(const std::string& url) {
  size_t start;
  if (url.compare(0, 8, "https://") == 0) start = 8;
  else if (url.compare(0, 7, "http://") == 0) start = 7;
  else if (url.compare(0, 9, "webcal://") == 0) start = 9;
  else return "";
  size_t end = start;
  while (end < url.size() && url[end] != '/' && url[end] != '?' && url[end] != '#' && url[end] != ':') end++;
  return url.substr(start, end - start);
}

inline bool isHttp(const std::string& url) { return url.compare(0, 8, "https://") == 0 || url.compare(0, 7, "http://") == 0; }

inline bool hasBadCharacter(const std::string& s) {
  for (const char c : s) {
    if (static_cast<uint8_t>(c) <= ' ' || c == 0x7f) return true;
  }
  return false;
}

inline uint32_t idOf(const std::string& address) { return cal::hashText(address.data(), address.size()); }

inline bool endsWithNewline(const std::string& text) { return text.empty() || text.back() == '\n'; }

// Removes the line [begin, end] with its newline.
inline void eraseLine(std::string& text, const Line& line) {
  const size_t stop = line.end < text.size() ? line.end + 1 : line.end;
  text.erase(line.begin, stop - line.begin);
}

}  // namespace detail

// ---- podcast feeds: one http(s) address per line, '#' lines are notes ----------------------------------------

// `titleFor` may give a show's title for an address (the show folders hold it); "" falls back to the host.
template <typename TitleFn>
std::vector<Entry> listFeeds(const std::string& text, TitleFn titleFor) {
  std::vector<Entry> out;
  for (const auto& line : detail::splitLines(text)) {
    const std::string url = detail::trimmed(text.substr(line.begin, line.end - line.begin));
    if (detail::isComment(url) || !detail::isHttp(url) || detail::hostOf(url).empty()) continue;
    Entry e;
    e.id = detail::idOf(url);
    e.name = titleFor(url);
    if (e.name.empty()) e.name = detail::hostOf(url);
    out.push_back(std::move(e));
  }
  return out;
}

inline size_t countFeeds(const std::string& text) {
  return listFeeds(text, [](const std::string&) { return std::string(); }).size();
}

// Why an add was refused: "" none, otherwise a short English reason for the page.
inline const char* addFeed(std::string& text, const std::string& typed) {
  const std::string url = detail::trimmed(typed);
  if (!detail::isHttp(url) || detail::hostOf(url).empty()) return "Not a feed address";
  if (url.size() > MAX_FEED_LEN || detail::hasBadCharacter(url)) return "Not a feed address";
  if (countFeeds(text) >= MAX_FEEDS) return "Too many feeds";
  for (const auto& line : detail::splitLines(text)) {
    if (detail::trimmed(text.substr(line.begin, line.end - line.begin)) == url) return "Already added";
  }
  if (!detail::endsWithNewline(text)) text += '\n';
  text += url;
  text += '\n';
  return "";
}

// Takes out every line whose address has this id. False when none had.
inline bool removeFeed(std::string& text, const uint32_t id) {
  bool removed = false;
  auto lines = detail::splitLines(text);
  for (size_t i = lines.size(); i-- > 0;) {
    const std::string url = detail::trimmed(text.substr(lines[i].begin, lines[i].end - lines[i].begin));
    if (detail::isComment(url) || !detail::isHttp(url) || detail::hostOf(url).empty()) continue;
    if (detail::idOf(url) == id) {
      detail::eraseLine(text, lines[i]);
      removed = true;
    }
  }
  return removed;
}

// ---- calendars: "Name = address" or a bare address per line, up to six -------------------------------------

// What the line reads as, through the firmware's own parser: false when it is not an accepted calendar.
inline bool readCalendarLine(const std::string& line, cal::Subscription& out) {
  cal::Subscription subs[1];
  const int n = cal::parseSubscriptions(line.c_str(), line.size(), subs, 1);
  if (n != 1) return false;
  out = subs[0];
  return true;
}

inline std::vector<Entry> listCalendars(const std::string& text) {
  std::vector<Entry> out;
  for (const auto& line : detail::splitLines(text)) {
    const std::string s = detail::trimmed(text.substr(line.begin, line.end - line.begin));
    if (detail::isComment(s)) continue;
    cal::Subscription sub;
    if (!readCalendarLine(s, sub)) continue;
    Entry e;
    e.id = sub.id;
    e.name = sub.name[0] ? std::string(sub.name) : detail::hostOf(sub.url);
    out.push_back(std::move(e));
  }
  return out;
}

inline const char* addCalendar(std::string& text, const std::string& typedName, const std::string& typedAddress) {
  std::string name = detail::trimmed(typedName);
  const std::string address = detail::trimmed(typedAddress);
  // The name sits left of '=' in the file: no '=', no line breaks, and it must fit the device's name field.
  for (char& c : name) {
    if (c == '=' || c == '\r' || c == '\n' || c == '\t') c = ' ';
  }
  name = detail::trimmed(name);
  if (name.size() > MAX_NAME_LEN) {
    name.resize(MAX_NAME_LEN);
    while (!name.empty() && (static_cast<uint8_t>(name.back()) & 0xC0) == 0x80) name.pop_back();  // not mid-character
    if (!name.empty() && static_cast<uint8_t>(name.back()) >= 0xC0) name.pop_back();
  }
  if (address.empty() || detail::hasBadCharacter(address) || detail::hostOf(address).empty())
    return "Not a calendar address";
  const std::string line = name.empty() ? address : name + " = " + address;
  cal::Subscription sub;
  if (!readCalendarLine(line, sub)) return "Not a calendar address";
  const auto existing = listCalendars(text);
  if (existing.size() >= MAX_CALENDARS) return "Too many calendars";
  for (const auto& e : existing) {
    if (e.id == sub.id) return "Already added";
  }
  if (!detail::endsWithNewline(text)) text += '\n';
  text += line;
  text += '\n';
  return "";
}

inline bool removeCalendar(std::string& text, const uint32_t id) {
  bool removed = false;
  auto lines = detail::splitLines(text);
  for (size_t i = lines.size(); i-- > 0;) {
    const std::string s = detail::trimmed(text.substr(lines[i].begin, lines[i].end - lines[i].begin));
    if (detail::isComment(s)) continue;
    cal::Subscription sub;
    if (readCalendarLine(s, sub) && sub.id == id) {
      detail::eraseLine(text, lines[i]);
      removed = true;
    }
  }
  return removed;
}

// ---- the horoscope key ----------------------------------------------------------------------------------------

constexpr size_t MAX_KEY_LEN = 150;

// What was typed, without spaces and line breaks; false when nothing is left, it is too long, or it holds a
// character a key never has.
inline bool cleanKey(const std::string& typed, std::string& out) {
  out.clear();
  for (const char c : typed) {
    if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
    if (static_cast<uint8_t>(c) < 0x21 || static_cast<uint8_t>(c) > 0x7e) {
      out.clear();
      return false;
    }
    out += c;
  }
  if (out.empty() || out.size() > MAX_KEY_LEN) {
    out.clear();
    return false;
  }
  return true;
}

}  // namespace setupfiles
