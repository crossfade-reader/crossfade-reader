#pragma once

#include <string.h>
#include <strings.h>

#include <string>

// Files no web request (file manager, WebDAV, plugin endpoints) or plugin
// manifest may read, list, write or delete: credential stores, and CrossFade's
// files that hold a secret or personal data. Each entry is a prefix, so a
// store's temp/backup siblings and a folder's contents are covered too; "*"
// stands for one path component.
namespace protectedpaths {

inline constexpr const char* SENSITIVE_FILES[] = {
    // Passwords, tokens and keys obfuscated with a device key: WifiCredentialStore, OpdsServerStore,
    // KOReaderCredentialStore, OpdsTokenStore, LcpPassphraseStore, LcpDevice.
    "/.crosspoint/wifi.json",
    "/.crosspoint/opds.json",
    "/.crosspoint/koreader.json",
    "/.crosspoint/opds_tokens.json",
    "/.crosspoint/lcp_passphrases.json",
    "/.crosspoint/lcp_device.json",
    // CrossFade's files from here on: the Library and the file browser leave them out too (CrossFadeFiles.h).
    // CosmosStore: birth details, the weather place, the stops, the day's reading.
    "/.crosspoint/cosmos",
    // The FreeAstroAPI key.
    "/cosmos/freeastro-key.txt",
    // Calendar subscriptions (private .ics addresses), with the misnamed copies CalendarStore looks for, and the
    // fetched events, settings and status.
    "/data/calendars.",
    "/data/calendar.txt",
    "/calendars.",
    "/.crosspoint/crossfade/calendar",
    // Podcast subscriptions: a feed's address, and an episode's, can carry a private token.
    "/podcasts/feeds.txt",
    "/podcasts/*/show.bin",
    "/podcasts/*/episodes.bin",
    // Diagnostic logs: earbud addresses, network names, what was played.
    "/audio-log",
    "/audio-link",
    "/audio-trace",
    "/crash_report.txt",
};

// Set-up files the user may put on the card through the file transfer page
// while there is none: written once, never read back, replaced or deleted over
// the network (USB or the device's own screens do that).
inline constexpr const char* CREATE_ONLY_FILES[] = {"/cosmos/freeastro-key.txt", "/data/calendars.txt",
                                                    "/podcasts/feeds.txt"};

enum class Match { None, Above, Covered };

// Whether canonical `path` is covered by `entry` (starts with it, any case:
// FAT names are case-insensitive), or is a folder `entry` lies inside.
inline Match matchEntry(const char* path, const char* entry) {
  const auto lower = [](const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; };
  while (*entry) {
    if (!*path) return *entry == '/' ? Match::Above : Match::None;
    if (*entry == '*') {
      while (*path && *path != '/') path++;
      entry++;
      continue;
    }
    if (lower(*path) != lower(*entry)) return Match::None;
    path++;
    entry++;
  }
  return Match::Covered;
}

// SdFat also opens a name by its generated 8.3 alias (".crosspoint" is
// CROSSP~1), which no spelling check can map back to the long name.
inline bool isShortAlias(const char* first, const char* last) {
  const char* tilde = static_cast<const char*>(memchr(first, '~', static_cast<size_t>(last - first)));
  if (!tilde || tilde + 1 >= last || tilde[1] < '0' || tilde[1] > '9') return false;
  const char* dot = static_cast<const char*>(memchr(first, '.', static_cast<size_t>(last - first)));
  const size_t base = static_cast<size_t>((dot ? dot : last) - first);
  const size_t ext = dot ? static_cast<size_t>(last - dot - 1) : 0;
  return base <= 8 && ext <= 3;
}

// The path SdFat would open, in `canon` ("//", "/./" and ".." would otherwise
// dodge the prefix match while still opening the same file). False when a
// component is an 8.3 alias in a folder that holds a protected entry: it may
// be that entry.
inline bool canonicalise(const char* path, std::string& canon) {
  canon.clear();
  canon.reserve(strlen(path) + 1);
  for (const char* seg = path; *seg;) {
    while (*seg == '/') seg++;
    const char* end = strchr(seg, '/');
    const size_t len = end ? static_cast<size_t>(end - seg) : strlen(seg);
    if (len == 2 && seg[0] == '.' && seg[1] == '.') {
      const size_t slash = canon.rfind('/');
      canon.erase(slash == std::string::npos ? 0 : slash);
    } else {
      // SdFat skips leading spaces and drops trailing dots and spaces when it
      // opens a name, so compare the name it would actually open.
      const char* first = seg;
      const char* last = seg + len;
      while (first < last && *first == ' ') first++;
      while (last > first && (last[-1] == '.' || last[-1] == ' ')) last--;
      if (isShortAlias(first, last)) {
        for (const char* file : SENSITIVE_FILES) {
          if (matchEntry(canon.c_str(), file) != Match::None) return false;
        }
      }
      if (first < last) {
        canon += '/';
        canon.append(first, static_cast<size_t>(last - first));
      }
    }
    seg += len;
  }
  return true;
}

inline bool isSensitivePath(const char* path) {
  std::string canon;
  if (!canonicalise(path, canon)) return true;
  for (const char* file : SENSITIVE_FILES) {
    if (matchEntry(canon.c_str(), file) == Match::Covered) return true;
  }
  return false;
}

// A set-up file the file transfer page may create while it is not there.
inline bool isCreateOnlyPath(const char* path) {
  std::string canon;
  if (!canonicalise(path, canon)) return false;
  for (const char* file : CREATE_ONLY_FILES) {
    if (strcasecmp(canon.c_str(), file) == 0) return true;
  }
  return false;
}

// Any component hidden (dot-named, as SdFat reads it: leading spaces skipped),
// not only the last: "/.crosspoint/x/y.txt" is a hidden file too.
inline bool hasHiddenComponent(const char* path) {
  for (const char* p = path; *p; p++) {
    if (p != path && p[-1] != '/') continue;
    const char* name = p;
    while (*name == ' ') name++;
    if (*name == '.') return true;
  }
  return false;
}

// A plugin-supplied path (web request or device.json): absolute, no parent
// refs, not a protected file.
inline bool isPluginPath(const std::string& p) {
  return p.size() > 1 && p[0] == '/' && p.find("..") == std::string::npos && !isSensitivePath(p.c_str());
}

}  // namespace protectedpaths
