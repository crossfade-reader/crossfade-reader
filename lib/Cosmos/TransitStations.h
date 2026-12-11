#pragma once

// A system's station list (/transit/<key>.stn on the SD card; the format is written down in
// scripts/transit/stnfile.py, which also builds the files). Searched and read one line at a time through a small
// buffer, so the file is never held in memory: a search keeps only the few rows a screen shows.
// Pure: the bytes come through a ByteSource (the SD card on the device, memory in the host tests).

#include <cstddef>
#include <cstdint>

namespace cosmos::transit {

struct ByteSource {
  void* context = nullptr;
  // Reads up to cap bytes at offset; returns how many (0 at the end, below 0 on an error).
  int (*read)(void* context, uint32_t offset, char* out, int cap) = nullptr;
};

struct ListHeader {
  char key[24] = {};     // the system the list is for
  char built[12] = {};   // "2026-12-04"
  uint32_t stations = 0;
};
// False when the source is not a station list this build reads.
bool readListHeader(const ByteSource& source, ListHeader& out);

// A station as a list row shows it.
struct StationRow {
  uint32_t offset = 0;  // of its S line: what readStation() takes
  char name[40] = {};
  char marks[40] = {};  // its lines' marks, space separated
  float km = -1;        // from the place asked about (nearestStations); -1 otherwise
};

// What a typed text searches by: ASCII letters and digits in lower case, single spaces ("Times Sq-" -> "times sq").
void foldQuery(const char* typed, char* out, size_t cap);

// The stations matching a query (as foldQuery writes it): first those whose name starts with it, then those where
// every word of it starts a word of the name; each group in the file's (alphabetical) order. Fills out with the
// matches from the skip-th on, max at most; total (when given) gets how many match in all. Returns how many were
// filled, or -1 when the source cannot be read. An empty query matches every station.
int searchStations(const ByteSource& source, const char* query, int skip, StationRow* out, int max,
                   int* total = nullptr);
// The stations nearest a place, nearest first (those with no position are left out). Returns how many, or -1.
int nearestStations(const ByteSource& source, float latitude, float longitude, StationRow* out, int max);

struct StationInfo {
  char name[40] = {};
  char id[48] = {};
  uint8_t lines = 0;
};
struct LineInfo {
  char id[40] = {};
  char mark[5] = {};
  char name[40] = {};
  char feed[12] = {};
  uint8_t directions = 0;
};
struct DirectionInfo {
  char code[16] = {};
  char label[28] = {};
  char detail[64] = {};
  char match[120] = {};
  char ends[160] = {};
};
// The station whose S line is at offset, its index-th line and that line's index-th direction. False when there is
// none there.
bool readStation(const ByteSource& source, uint32_t offset, StationInfo& out);
bool readLine(const ByteSource& source, uint32_t offset, int line, LineInfo& out);
bool readDirection(const ByteSource& source, uint32_t offset, int line, int direction, DirectionInfo& out);

}  // namespace cosmos::transit
