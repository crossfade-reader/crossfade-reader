// ID3v2 / ID3v1 tag reading (internal).
#pragma once
#include "TrackInfo.h"

namespace audio {

const char* id3GenreName(int idx);  // ID3v1 genre table (0..79), nullptr if out of range
// Total size of an ID3v2 tag at offset 0 (header + body + footer), 0 if there is none.
uint32_t id3v2TotalSize(AudioFile& f);
// Fills tags and chapters from the ID3v2 tag at offset 0. Returns false if there is no tag.
bool readId3v2(AudioFile& f, TrackInfo& out, Chapter* chapters, int maxChapters, int& chapterCount);
// Fills only the fields that are still empty. Returns false if there is no ID3v1 tag.
bool readId3v1(AudioFile& f, TrackInfo& out);
// Parses "3/12" style numbers.
void parseNumberPair(const char* s, uint16_t& a, uint16_t& b);
// Year = first 4 digits of the text, 0 if none.
uint16_t parseYear(const char* s);

}  // namespace audio
