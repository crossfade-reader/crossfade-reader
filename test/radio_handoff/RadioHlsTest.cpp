// Host tests for the addresses the radio's reader asks for and the numbers of a station's pieces
// (src/radio/RadioHls.h, 7a-13), against lists captured from Live365 (the listening session's id replaced).
// test/radio_handoff/run_host_tests.sh

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "radio/RadioHls.h"

namespace hls = radio::hls;

namespace {

// https://streaming.live365.com/a49833/playlist.m3u8 answers with a redirect to an edge server, whose list names one
// list per quality, absolute (captured 2026-12-14).
const char* const kMaster = R"(#EXTM3U
#EXT-X-VERSION:6
#EXT-X-STREAM-INF:BANDWIDTH=128000,CODECS="mp4a.40.34"
https://das-edge11-live365-dal03.cdnstream.com/a49833/playlist.m3u8?listeningSessionId=SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS..&listeningDownloadId=0&bitrate=128&codec=mp4a.40.34)";

// That list's own address, and what it said: pieces named from the server's root, 512-516 characters each.
const char* const kMediaUrl =
    "https://das-edge11-live365-dal03.cdnstream.com/a49833/"
    "playlist.m3u8?listeningSessionId="
    "SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS..&"
    "listeningDownloadId=0&bitrate=128&codec=mp4a.40.34";
const char* const kMedia = R"(#EXTM3U
#EXT-X-TARGETDURATION:5
#EXT-X-VERSION:6
#EXT-X-MEDIA-SEQUENCE:0
#EXT-X-DISCONTINUITY-SEQUENCE:0
#EXTINF:4.98939,Sasha Berliner - Construction
/L2E0OTgzMw../CgxDb25zdHJ1Y3Rpb24SDlNhc2hhIEJlcmxpbmVySgxDb25zdHJ1Y3Rpb25SJDE0YWE4Y2Y0LTRkYzYtNDJmOS1iNTNjLTU0ZGRiZDk1YjI5Yl9fMTc5NzI4OTM3Mi42MjgxNjMzXzQuOTg5Mzg3NzUyNDg4MjU1NV80NDEwMF9tcDRhLjQwLjM0XzAuNjI4MTYzMzM3NzA3NTE5NV8wXzA./file//var/cache/das/audio/livestream/content/ttl=600s/02/d0/02d0432dbcdfda0391e6461dff7b22c27289471dcc16fc19d6266b5c920e6c1e/JHGEHUNKJRBVNP7AJKLNB4WPVE/segment-64993.mp3?listeningSessionId=SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS..
#EXTINF:4.96327,Sasha Berliner - Construction
/L2E0OTgzMw../CgxDb25zdHJ1Y3Rpb24SDlNhc2hhIEJlcmxpbmVySgxDb25zdHJ1Y3Rpb25SJDE0YWE4Y2Y0LTRkYzYtNDJmOS1iNTNjLTU0ZGRiZDk1YjI5Yl9fMTc5NzI4OTM3Ny42MTc1NTFfNC45NjMyNjUzMDM1MjIzNDhfNDQxMDBfbXA0YS40MC4zNF81LjYxNzU1MTA4ODMzMzEzXzFfMA../file//var/cache/das/audio/livestream/content/ttl=600s/02/d0/02d0432dbcdfda0391e6461dff7b22c27289471dcc16fc19d6266b5c920e6c1e/JHGEHUNKJRBVNP7AJKLNB4WPVE/segment-64994.mp3?listeningSessionId=SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS..
#EXTINF:4.96327,Sasha Berliner - Construction
/L2E0OTgzMw../CgxDb25zdHJ1Y3Rpb24SDlNhc2hhIEJlcmxpbmVySgxDb25zdHJ1Y3Rpb25SJDE0YWE4Y2Y0LTRkYzYtNDJmOS1iNTNjLTU0ZGRiZDk1YjI5Yl9fMTc5NzI4OTM4Mi41ODA4MTY1XzQuOTYzMjY1MzAzNTIyMzQ4XzQ0MTAwX21wNGEuNDAuMzRfMTAuNTgwODE2NTA3MzM5NDc4XzJfMA../file//var/cache/das/audio/livestream/content/ttl=600s/02/d0/02d0432dbcdfda0391e6461dff7b22c27289471dcc16fc19d6266b5c920e6c1e/JHGEHUNKJRBVNP7AJKLNB4WPVE/segment-64995.mp3?listeningSessionId=SSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSSS..)";

// The lines that are not marks, as nextPiece() reads them.
std::vector<std::string> named(const char* list) {
  std::vector<std::string> out;
  std::string text(list);
  size_t at = 0;
  while (at <= text.size()) {
    size_t end = text.find('\n', at);
    if (end == std::string::npos) end = text.size();
    std::string line = text.substr(at, end - at);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    if (!line.empty() && line[0] != '#') out.push_back(line);
    at = end + 1;
  }
  return out;
}

}  // namespace

// The list of lists names its one list whole; it becomes the address the pieces are named against.
TEST(RadioHls, TheMasterListNamesTheMediaListWhole) {
  const std::vector<std::string> lists = named(kMaster);
  ASSERT_EQ(lists.size(), 1u);
  char out[hls::kAddressMax + 1];
  size_t needed = 0;
  ASSERT_TRUE(
      hls::resolve("https://streaming.live365.com/a49833/playlist.m3u8", lists[0].c_str(), out, sizeof(out), needed));
  EXPECT_STREQ(out, kMediaUrl);
  EXPECT_EQ(strlen(out), 234u);
}

// 7a-13: Live365's pieces, named from the server's root, are about 560 characters whole. They were cut at 500 (the
// piece's buffer) and never opened; now they fit, and one that would not is said, not cut.
TEST(RadioHls, LiveThreeSixtyFivePiecesFitWhole) {
  const std::vector<std::string> pieces = named(kMedia);
  ASSERT_EQ(pieces.size(), 3u);
  const std::string root = "https://das-edge11-live365-dal03.cdnstream.com";
  for (const std::string& name : pieces) {
    EXPECT_GE(name.size(), 512u);
    EXPECT_EQ(name[0], '/');
    char out[hls::kAddressMax + 1];
    size_t needed = 0;
    ASSERT_TRUE(hls::resolve(kMediaUrl, name.c_str(), out, sizeof(out), needed));
    EXPECT_EQ(std::string(out), root + name);
    EXPECT_GT(strlen(out), 500u);
    EXPECT_TRUE(hls::isHttp(out));
    // The 7a-12 buffer (500): not cut short any more, but refused, with the length it needed.
    char old[500];
    EXPECT_FALSE(hls::resolve(kMediaUrl, name.c_str(), old, sizeof(old), needed));
    EXPECT_EQ(needed, root.size() + name.size());
    EXPECT_STREQ(old, "");
  }
}

TEST(RadioHls, AddressesUpToTheLimitAreKeptWholeAndLongerOnesAreRefused) {
  const std::string base = "http://example.invalid/live/list.m3u8?token=abc";
  const std::string root = "http://example.invalid";
  char out[hls::kAddressMax + 1];
  size_t needed = 0;
  // Exactly kAddressMax characters whole.
  const std::string fits = "/" + std::string(hls::kAddressMax - root.size() - 1, 'a');
  ASSERT_TRUE(hls::resolve(base.c_str(), fits.c_str(), out, sizeof(out), needed));
  EXPECT_EQ(strlen(out), hls::kAddressMax);
  // One more: refused.
  const std::string over = fits + "b";
  EXPECT_FALSE(hls::resolve(base.c_str(), over.c_str(), out, sizeof(out), needed));
  EXPECT_EQ(needed, hls::kAddressMax + 1);
  EXPECT_STREQ(out, "");
  // An absolute name over the limit.
  const std::string absolute = "https://example.invalid/" + std::string(hls::kAddressMax, 'x');
  EXPECT_FALSE(hls::resolve(base.c_str(), absolute.c_str(), out, sizeof(out), needed));
  EXPECT_EQ(needed, absolute.size());
}

// Names against the list's folder: before its query, after its last '/'; the port kept when it is not the scheme's.
TEST(RadioHls, NamesAreResolvedAgainstTheListsFolder) {
  char out[hls::kAddressMax + 1];
  size_t needed = 0;
  ASSERT_TRUE(hls::resolve("http://h.invalid/a/b/list.m3u8?x=1/2", "p1.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "http://h.invalid/a/b/p1.ts");
  ASSERT_TRUE(hls::resolve("https://h.invalid:8443/a/list.m3u8", "p1.aac?s=2", out, sizeof(out), needed));
  EXPECT_STREQ(out, "https://h.invalid:8443/a/p1.aac?s=2");
  ASSERT_TRUE(hls::resolve("https://h.invalid:443/a/list.m3u8", "/root/p1.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "https://h.invalid/root/p1.ts");
  ASSERT_TRUE(hls::resolve("http://h.invalid", "p1.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "http://h.invalid/p1.ts");
  ASSERT_TRUE(hls::resolve("http://h.invalid?list", "p1.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "http://h.invalid/p1.ts");
  ASSERT_TRUE(hls::resolve("http://h.invalid/list.m3u8", "HTTPS://other.invalid/p.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "HTTPS://other.invalid/p.ts");
  // A base that is not an address: nothing (the station cannot be played), but not "too long".
  ASSERT_TRUE(hls::resolve("ftp://h.invalid/list.m3u8", "p1.ts", out, sizeof(out), needed));
  EXPECT_STREQ(out, "");
}

TEST(RadioHls, AddressesAreSplitIntoHostPortAndPath) {
  char host[96];
  uint16_t port = 0;
  const char* path = nullptr;
  bool secure = false;
  ASSERT_TRUE(hls::splitUrl(kMediaUrl, host, sizeof(host), port, path, secure));
  EXPECT_STREQ(host, "das-edge11-live365-dal03.cdnstream.com");
  EXPECT_EQ(port, 443);
  EXPECT_TRUE(secure);
  EXPECT_EQ(strncmp(path, "/a49833/playlist.m3u8?listeningSessionId=", 41), 0);
  ASSERT_TRUE(hls::splitUrl("http://h.invalid:8000?x", host, sizeof(host), port, path, secure));
  EXPECT_STREQ(host, "h.invalid");
  EXPECT_EQ(port, 8000);
  EXPECT_FALSE(secure);
  EXPECT_STREQ(path, "?x");
  EXPECT_FALSE(hls::splitUrl("http://user:pw@h.invalid/", host, sizeof(host), port, path, secure));
  EXPECT_FALSE(hls::splitUrl("ftp://h.invalid/", host, sizeof(host), port, path, secure));
  const std::string longHost = "http://" + std::string(96, 'h') + "/";
  EXPECT_FALSE(hls::splitUrl(longHost.c_str(), host, sizeof(host), port, path, secure));
}

// 7a-13: Live365 numbers each listening session's pieces from 0 (the list above), and grows from 3 to 4 pieces. A
// station opened again gets a new session: its list is followed from its start, not waited for.
TEST(RadioHls, AListThatNumbersItsPiecesFromZeroAgainIsFollowedAsANewOne) {
  EXPECT_FALSE(hls::startedOver(3, 0, 3));  // every piece read: the next is waited for
  EXPECT_FALSE(hls::startedOver(4, 1, 4));
  EXPECT_FALSE(hls::startedOver(6, 0, 3));  // a list three pieces late: waited for
  EXPECT_TRUE(hls::startedOver(7, 0, 3));
  EXPECT_TRUE(hls::startedOver(412, 0, 3));      // a new session after trouble
  EXPECT_FALSE(hls::startedOver(1000, 998, 4));  // the station's own numbers, going on
  EXPECT_FALSE(hls::startedOver(1003, 998, 4));  // a list a piece late
  EXPECT_FALSE(hls::startedOver(900, 998, 4));   // behind the list: "fell behind", pieces skipped
}

// ---- A piece's start (7a-13): its ID3 tag left out, its codec told ----
namespace {

// The first bytes of captured pieces (2026-12-14): Live365 KJAZZ 88.1 (a49833) and its HD2 (a45189). Each starts with
// an ID3v2.4 tag (Apple's PRIV timestamp, the title, the artist) padded with zeros to 1148 / 1134 bytes, then MPEG 1
// layer III frames (44.1 kHz, 128 kbit/s, joint stereo).
const uint8_t kKjazzTag[] = {
    0x49, 0x44, 0x33, 0x04, 0x00, 0x00, 0x00, 0x00, 0x08, 0x72, 0x50, 0x52, 0x49, 0x56, 0x00, 0x00, 0x00, 0x35,
    0x00, 0x00, 0x63, 0x6f, 0x6d, 0x2e, 0x61, 0x70, 0x70, 0x6c, 0x65, 0x2e, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d,
    0x69, 0x6e, 0x67, 0x2e, 0x74, 0x72, 0x61, 0x6e, 0x73, 0x70, 0x6f, 0x72, 0x74, 0x53, 0x74, 0x72, 0x65, 0x61,
    0x6d, 0x54, 0x69, 0x6d, 0x65, 0x73, 0x74, 0x61, 0x6d, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb6,
    0x30, 0x54, 0x49, 0x54, 0x32, 0x00, 0x00, 0x00, 0x12, 0x00, 0x00, 0x00, 0x52, 0x61, 0x79, 0x20, 0x42, 0x72,
    0x6f, 0x77, 0x6e, 0x27, 0x73, 0x20, 0x53, 0x68, 0x6f, 0x65, 0x73, 0x54, 0x50, 0x45, 0x31, 0x00, 0x00, 0x00,
    0x0d, 0x00, 0x00, 0x00, 0x54, 0x68, 0x6f, 0x6d, 0x20, 0x52, 0x6f, 0x74, 0x65, 0x6c, 0x6c, 0x61,
};
constexpr size_t kKjazzTagLength = 1148;
const uint8_t kKjazzFrame[] = {0xff, 0xfb, 0x92, 0x44, 0xeb, 0x80, 0x03, 0x54};

const uint8_t kHd2Tag[] = {
    0x49, 0x44, 0x33, 0x04, 0x00, 0x00, 0x00, 0x00, 0x08, 0x64, 0x50, 0x52, 0x49, 0x56, 0x00, 0x00, 0x00, 0x35, 0x00,
    0x00, 0x63, 0x6f, 0x6d, 0x2e, 0x61, 0x70, 0x70, 0x6c, 0x65, 0x2e, 0x73, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x69, 0x6e,
    0x67, 0x2e, 0x74, 0x72, 0x61, 0x6e, 0x73, 0x70, 0x6f, 0x72, 0x74, 0x53, 0x74, 0x72, 0x65, 0x61, 0x6d, 0x54, 0x69,
    0x6d, 0x65, 0x73, 0x74, 0x61, 0x6d, 0x70, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xb5, 0xc1, 0x54, 0x49, 0x54,
    0x32, 0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x4f, 0x6c, 0x65, 0x6f, 0x54, 0x50, 0x45, 0x31, 0x00, 0x00, 0x00,
    0x0c, 0x00, 0x00, 0x00, 0x4d, 0x69, 0x6c, 0x65, 0x73, 0x20, 0x44, 0x61, 0x76, 0x69, 0x73,
};
constexpr size_t kHd2TagLength = 1134;
const uint8_t kHd2Frame[] = {0xff, 0xfb, 0x92, 0x64, 0xff, 0x82, 0xf5, 0xe4};

// FIP (Radio France), a piece of its HLS stream: a transport stream; and the ADTS frames inside it (AAC-LC, 48 kHz),
// which the test puts behind a Live365 tag as a piece of packed AAC.
const uint8_t kFipTs[] = {0x47, 0x41, 0x00, 0x31, 0x53, 0x50, 0xe5, 0xf9,
                          0x91, 0x40, 0x7e, 0x00, 0xff, 0xff, 0xff, 0xff};
const uint8_t kFipAdts[] = {0xff, 0xf1, 0x4c, 0x80, 0x0a, 0xdf, 0xfc, 0x21,
                            0x47, 0xd8, 0xc7, 0xc7, 0x1e, 0x7d, 0x31, 0xc0};

// A piece: its tag (the captured bytes, zero padded to its length) and what follows.
std::vector<uint8_t> piece(const uint8_t* tag, const size_t tagSize, const size_t tagLength, const uint8_t* rest,
                           const size_t restSize) {
  std::vector<uint8_t> p(tag, tag + tagSize);
  p.resize(tagLength, 0);
  p.insert(p.end(), rest, rest + restSize);
  return p;
}

struct Split {
  std::vector<uint8_t> sound;
  hls::Codec codec = hls::Codec::Unknown;
  uint64_t tagBytes = 0;
};

// The piece fed as the reader would, in reads of `read` bytes (0: sizes 1, 2, 3, ... in turn).
Split split(const std::vector<uint8_t>& p, const size_t read) {
  Split out;
  hls::PieceStart start;
  start.begin();
  auto sound = [&](const uint8_t* d, size_t n) {
    EXPECT_TRUE(start.soundBegun());  // the codec is known before the first sound byte
    out.sound.insert(out.sound.end(), d, d + n);
  };
  size_t at = 0;
  size_t step = 1;
  while (at < p.size()) {
    size_t n = read ? read : step++;
    if (n > p.size() - at) n = p.size() - at;
    start.feed(p.data() + at, n, sound);
    at += n;
  }
  start.end(sound);
  out.codec = start.codec();
  out.tagBytes = start.tagBytes();
  return out;
}

}  // namespace

// Live365's pieces: the tag is left out whole and the MP3 frame header after it says MP3, whatever the reads' sizes.
TEST(RadioHls, LiveThreeSixtyFivePiecesAreMp3BehindTheirTag) {
  const std::vector<uint8_t> kjazz =
      piece(kKjazzTag, sizeof(kKjazzTag), kKjazzTagLength, kKjazzFrame, sizeof(kKjazzFrame));
  const std::vector<uint8_t> hd2 = piece(kHd2Tag, sizeof(kHd2Tag), kHd2TagLength, kHd2Frame, sizeof(kHd2Frame));
  EXPECT_EQ(hls::id3TagLength(kjazz.data()), kKjazzTagLength);
  EXPECT_EQ(hls::id3TagLength(hd2.data()), kHd2TagLength);
  for (const size_t read :
       {size_t{2048}, size_t{1}, size_t{3}, size_t{7}, size_t{10}, size_t{11}, size_t{1148}, size_t{1149}, size_t{0}}) {
    const Split k = split(kjazz, read);
    EXPECT_EQ(k.codec, hls::Codec::Mp3);
    EXPECT_EQ(k.tagBytes, kKjazzTagLength);
    EXPECT_EQ(k.sound, std::vector<uint8_t>(kKjazzFrame, kKjazzFrame + sizeof(kKjazzFrame)));
    const Split h = split(hd2, read);
    EXPECT_EQ(h.codec, hls::Codec::Mp3);
    EXPECT_EQ(h.tagBytes, kHd2TagLength);
    EXPECT_EQ(h.sound, std::vector<uint8_t>(kHd2Frame, kHd2Frame + sizeof(kHd2Frame)));
  }
}

// Packed AAC (ADTS frames behind the same kind of tag): AAC, the tag left out too.
TEST(RadioHls, PackedAacIsAacBehindItsTag) {
  const std::vector<uint8_t> aac = piece(kKjazzTag, sizeof(kKjazzTag), kKjazzTagLength, kFipAdts, sizeof(kFipAdts));
  for (const size_t read : {size_t{2048}, size_t{1}, size_t{0}}) {
    const Split s = split(aac, read);
    EXPECT_EQ(s.codec, hls::Codec::Aac);
    EXPECT_EQ(s.sound, std::vector<uint8_t>(kFipAdts, kFipAdts + sizeof(kFipAdts)));
  }
  EXPECT_TRUE(hls::adtsHeader(kFipAdts));
  EXPECT_FALSE(hls::mp3Header(kFipAdts));
}

// A transport stream is told by its first byte (the reader takes its packets apart as before); its bytes are no frame.
TEST(RadioHls, ATransportStreamIsToldByItsFirstByte) {
  EXPECT_TRUE(hls::transportStream(kFipTs[0]));
  EXPECT_FALSE(hls::transportStream(kKjazzTag[0]));
  EXPECT_FALSE(hls::transportStream(kKjazzFrame[0]));
  EXPECT_FALSE(hls::transportStream(kFipAdts[0]));
  EXPECT_EQ(hls::codecAt(kFipTs, sizeof(kFipTs)), hls::Codec::Unknown);
}

// A tag longer than the reader's first read (2 KB), a tag with a footer, and two tags one after the other.
TEST(RadioHls, TagsOfAnySizeAreLeftOut) {
  std::vector<uint8_t> big = {'I', 'D', '3', 4, 0, 0, 0, 0, 0x40, 0x00};  // 8192 bytes of body
  EXPECT_EQ(hls::id3TagLength(big.data()), 8202u);
  big.resize(8202, 0x55);
  big.insert(big.end(), kKjazzFrame, kKjazzFrame + sizeof(kKjazzFrame));
  for (const size_t read : {size_t{2048}, size_t{1}, size_t{0}}) {
    const Split s = split(big, read);
    EXPECT_EQ(s.codec, hls::Codec::Mp3);
    EXPECT_EQ(s.tagBytes, 8202u);
    EXPECT_EQ(s.sound.size(), sizeof(kKjazzFrame));
  }
  std::vector<uint8_t> footer = {'I', 'D', '3', 4, 0, 0x10, 0, 0, 0, 20};
  EXPECT_EQ(hls::id3TagLength(footer.data()), 40u);
  footer.resize(40, 0);
  footer.insert(footer.end(), kFipAdts, kFipAdts + sizeof(kFipAdts));
  EXPECT_EQ(split(footer, 2048).codec, hls::Codec::Aac);
  EXPECT_EQ(split(footer, 2048).tagBytes, 40u);
  std::vector<uint8_t> two = piece(kHd2Tag, sizeof(kHd2Tag), kHd2TagLength, nullptr, 0);
  const std::vector<uint8_t> second = piece(kKjazzTag, sizeof(kKjazzTag), kKjazzTagLength, kKjazzFrame, 4);
  two.insert(two.end(), second.begin(), second.end());
  const Split s = split(two, 0);
  EXPECT_EQ(s.codec, hls::Codec::Mp3);
  EXPECT_EQ(s.tagBytes, kHd2TagLength + kKjazzTagLength);
  EXPECT_EQ(s.sound.size(), 4u);
}

// No tag: nothing is left out. Garbage, or "ID3" that is not a tag's header: kept as it is (the decoder finds its way),
// codec unknown. A piece shorter than a tag's header: its bytes come out at its end.
TEST(RadioHls, WhatIsNotATagIsKept) {
  const std::vector<uint8_t> bare(kKjazzFrame, kKjazzFrame + sizeof(kKjazzFrame));
  for (const size_t read : {size_t{2048}, size_t{1}, size_t{2}}) {
    const Split s = split(bare, read);
    EXPECT_EQ(s.codec, hls::Codec::Mp3);
    EXPECT_EQ(s.tagBytes, 0u);
    EXPECT_EQ(s.sound, bare);
  }
  const std::vector<uint8_t> garbage = {0x00, 0x12, 0xff, 0xfb, 0x92, 0x44, 0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
  const Split g = split(garbage, 0);
  EXPECT_EQ(g.codec, hls::Codec::Unknown);
  EXPECT_EQ(g.sound, garbage);
  const std::vector<uint8_t> notTag = {'I', 'D', '3', 4, 0, 0, 0x80, 0, 0, 0, 0xff, 0xfb, 0x92, 0x44};
  const Split n = split(notTag, 3);
  EXPECT_EQ(n.tagBytes, 0u);
  EXPECT_EQ(n.sound, notTag);
  const std::vector<uint8_t> tiny = {'I', 'D', '3', 4, 0};
  EXPECT_EQ(split(tiny, 1).sound, tiny);
  const std::vector<uint8_t> shortFrame = {0xff, 0xfb, 0x92};  // under a header's 4 bytes
  const Split f = split(shortFrame, 2048);
  EXPECT_EQ(f.codec, hls::Codec::Unknown);
  EXPECT_EQ(f.sound, shortFrame);
  // A tag that says it is longer than the piece: all of it is left out.
  std::vector<uint8_t> cut = piece(kKjazzTag, sizeof(kKjazzTag), 600, nullptr, 0);
  EXPECT_TRUE(split(cut, 2048).sound.empty());
}

// MP3 frame headers: the fields must exist.
TEST(RadioHls, Mp3FrameHeadersMustBeValid) {
  const uint8_t mpeg1[] = {0xff, 0xfb, 0x92, 0x44};
  const uint8_t mpeg2[] = {0xff, 0xf3, 0x64, 0xc4};   // MPEG 2 layer III, 24 kHz
  const uint8_t mpeg25[] = {0xff, 0xe3, 0x50, 0xc4};  // MPEG 2.5 layer III
  EXPECT_TRUE(hls::mp3Header(mpeg1));
  EXPECT_TRUE(hls::mp3Header(mpeg2));
  EXPECT_TRUE(hls::mp3Header(mpeg25));
  const uint8_t reservedVersion[] = {0xff, 0xeb, 0x92, 0x44};
  const uint8_t layer2[] = {0xff, 0xfd, 0x92, 0x44};
  const uint8_t freeRate[] = {0xff, 0xfb, 0x02, 0x44};
  const uint8_t badRate[] = {0xff, 0xfb, 0xf2, 0x44};
  const uint8_t badSampleRate[] = {0xff, 0xfb, 0x9e, 0x44};
  const uint8_t noSync[] = {0xff, 0x1b, 0x92, 0x44};
  for (const uint8_t* p : {reservedVersion, layer2, freeRate, badRate, badSampleRate, noSync}) {
    EXPECT_FALSE(hls::mp3Header(p));
  }
  EXPECT_EQ(hls::codecAt(mpeg1, 3), hls::Codec::Unknown);  // too few bytes
  EXPECT_EQ(hls::codecAt(kFipAdts, 6), hls::Codec::Unknown);
}

// Three Live365 pieces one after the other, each with its own tag: what reaches the ring is the frames alone, joined.
TEST(RadioHls, EveryPiecesTagIsLeftOut) {
  std::vector<uint8_t> ring;
  hls::PieceStart start;
  auto sound = [&](const uint8_t* d, size_t n) { ring.insert(ring.end(), d, d + n); };
  for (int i = 0; i < 3; i++) {
    const std::vector<uint8_t> p =
        piece(kKjazzTag, sizeof(kKjazzTag), kKjazzTagLength, kKjazzFrame, sizeof(kKjazzFrame));
    start.begin();
    for (size_t at = 0; at < p.size(); at += 2048)
      start.feed(p.data() + at, std::min<size_t>(2048, p.size() - at), sound);
    start.end(sound);
    EXPECT_EQ(start.codec(), hls::Codec::Mp3);
  }
  ASSERT_EQ(ring.size(), 3 * sizeof(kKjazzFrame));
  for (int i = 0; i < 3; i++)
    EXPECT_EQ(memcmp(ring.data() + i * sizeof(kKjazzFrame), kKjazzFrame, sizeof(kKjazzFrame)), 0);
}
