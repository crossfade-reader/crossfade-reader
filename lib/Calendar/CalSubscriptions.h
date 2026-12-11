#pragma once

// The subscriptions file (/data/calendars.txt): one calendar per line, either a bare address or "Name = address".
// Addresses start with https:// or webcal:// (read as https://); http:// is taken as https:// too. Blank lines and
// lines starting with # are ignored.
//
// The file is typed or pasted by a person, so the reading is forgiving: Windows, Unix and old Mac line endings, a
// byte-order mark, non-breaking spaces, straight or "smart" quotes (or < >) around a name or an address, and
// "Name: address" or "Name address" where the '=' was left out. What cannot be read is reported line by line in a
// SubscriptionTally, never silently skipped. A tally holds no address: only line numbers, hosts and names.

#include <cstddef>
#include <cstdint>

namespace cal {

constexpr int kMaxCalendars = 6;

struct Subscription {
  char name[24] = {};   // "" when the line gave none
  char url[400] = {};   // always https://
  uint32_t id = 0;      // hash of the address: what the saved on/off choice and the learned name are kept under
};

// What became of one line of the file.
enum class LineResult : uint8_t {
  Accepted,
  AcceptedHttp,   // accepted: its http:// was read as https://
  NotAnAddress,   // no '=' and no address in the line
  NotHttps,       // what follows the '=' is not an https://, webcal:// or http:// address
  EmptyHost,      // "https://" with nothing, or a '/', after it
  BadCharacter,   // a space or a control character inside the address
  TooLong,        // the address does not fit (over 390 characters)
  TooMany,        // a good line after the sixth calendar
};
inline bool accepted(const LineResult r) { return r == LineResult::Accepted || r == LineResult::AcceptedHttp; }
// For the log: "accepted", "accepted, http read as https", "not an address", "not https or webcal", "no host",
// "bad character", "too long", "too many".
const char* lineResultText(LineResult result);

struct SubscriptionTally {
  static constexpr int kMaxLines = 12;
  struct Line {
    uint16_t number = 0;  // 1-based line of the file
    LineResult result = LineResult::Accepted;
    char name[24] = {};   // the line's name, when it gave one
    char host[48] = {};   // the address's host, when it had one ("calendar.google.com"); never the rest of it
  };
  int lines = 0;     // lines that are not blank and not comments
  int accepted = 0;  // == the calendars returned
  int rejected = 0;
  bool rtf = false;  // the file is a rich-text document ("{\rtf"), not plain text: nothing was read from it
  Line line[kMaxLines];  // the first kMaxLines of them, in file order
  int lineCount = 0;
};

// Parses the file's text; returns how many calendars were found (<= max; further good lines are TooMany).
int parseSubscriptions(const char* text, size_t length, Subscription* out, int max, SubscriptionTally* tally = nullptr);

// FNV-1a, 32 bits (never 0).
uint32_t hashText(const char* text, size_t length);

}  // namespace cal
