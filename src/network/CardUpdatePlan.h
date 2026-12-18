#pragma once

// Firmware updates by way of the SD card (build 7b): the parts with no hardware in them. Shared by the app
// (network/CardUpdater.cpp) and by the installer in the factory slot (card-installer/), and host-tested
// (test/card_update).
//
// A reader with one app slot cannot write a new image beside the one that runs. So the app downloads the image to the
// card and checks it; the installer, a small program of its own in the factory slot, checks it again, copies it into
// the app slot, reads the copy back and boots it. Until the copy is checked the reader keeps booting the installer,
// so a power cut at any point only makes it start over. What the two hand each other lives in kDir:
//   firmware.bin     the new image (firmware.bin.part while it comes in)
//   firmware.sha256  its SHA-256 as sha256sum writes it, for a person checking the card
//   job              written last, just before the restart into the installer: what to install
//   attempts         how many copies the installer has started for this job
//   result           the installer's last word; the app reads it, and clears the folder, at its next start

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace cardupdate {

inline constexpr char kDir[] = "/.crosspoint/crossfade/update";
inline constexpr char kImagePath[] = "/.crosspoint/crossfade/update/firmware.bin";
inline constexpr char kPartPath[] = "/.crosspoint/crossfade/update/firmware.bin.part";
inline constexpr char kSumPath[] = "/.crosspoint/crossfade/update/firmware.sha256";
inline constexpr char kJobPath[] = "/.crosspoint/crossfade/update/job";
inline constexpr char kAttemptsPath[] = "/.crosspoint/crossfade/update/attempts";
inline constexpr char kResultPath[] = "/.crosspoint/crossfade/update/result";
// Everything the update keeps in kDir, for clearing it.
inline constexpr const char* kAllPaths[] = {kPartPath, kImagePath, kSumPath, kJobPath, kAttemptsPath, kResultPath};

// The release's checksum list, beside its firmware assets.
inline constexpr char kSumsAssetName[] = "SHA256SUMS.txt";

inline constexpr size_t kShaLen = 32;
inline constexpr size_t kShaHexLen = 2 * kShaLen;

// Copies the installer starts on its own for one job. Each one erases the app slot, so a card that fails mid-copy,
// or a battery that browns out under the erase, cannot wear the flash in a loop: past this the installer copies only
// when a person wakes the reader with the power button (InstallerFacts::userWake), one copy per wake.
inline constexpr uint32_t kAutoAttempts = 3;

// --- Hex ----------------------------------------------------------------------------------------------------------

inline void toHex(const uint8_t* data, const size_t len, char* out) {
  static constexpr char kDigits[] = "0123456789abcdef";
  for (size_t i = 0; i < len; i++) {
    out[2 * i] = kDigits[data[i] >> 4];
    out[2 * i + 1] = kDigits[data[i] & 0x0F];
  }
  out[2 * len] = '\0';
}

inline int hexValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Exactly kShaHexLen hex digits at `text` (either case), not followed by another hex digit.
inline bool parseSha(const char* text, const size_t len, uint8_t out[kShaLen]) {
  if (len < kShaHexLen) return false;
  for (size_t i = 0; i < kShaLen; i++) {
    const int hi = hexValue(text[2 * i]);
    const int lo = hexValue(text[2 * i + 1]);
    if (hi < 0 || lo < 0) return false;
    out[i] = static_cast<uint8_t>(hi << 4 | lo);
  }
  return len == kShaHexLen || hexValue(text[kShaHexLen]) < 0;
}

// --- Lines --------------------------------------------------------------------------------------------------------

// Calls fn(line, lineLen) for each line of `text` (LF or CRLF; the last line needs no newline).
template <typename Fn>
void forEachLine(const char* text, const size_t len, Fn&& fn) {
  size_t start = 0;
  while (start < len) {
    size_t end = start;
    while (end < len && text[end] != '\n') end++;
    size_t lineLen = end - start;
    if (lineLen > 0 && text[start + lineLen - 1] == '\r') lineLen--;
    fn(text + start, lineLen);
    start = end + 1;
  }
}

inline bool startsWith(const char* line, const size_t len, const char* prefix) {
  const size_t n = strlen(prefix);
  return len >= n && memcmp(line, prefix, n) == 0;
}

// --- SHA256SUMS.txt -----------------------------------------------------------------------------------------------

// `name`'s SHA-256 from a checksum list: sha256sum's "<hex>  <name>" (text mode) or "<hex> *<name>" (binary mode),
// or the BSD "SHA256 (<name>) = <hex>". False when no line names it.
inline bool findSum(const char* text, const size_t len, const char* name, uint8_t out[kShaLen]) {
  const size_t nameLen = strlen(name);
  bool found = false;
  forEachLine(text, len, [&](const char* line, const size_t lineLen) {
    if (found) return;
    if (startsWith(line, lineLen, "SHA256 (")) {
      const size_t open = 8;
      if (lineLen < open + nameLen + 4 + kShaHexLen) return;
      if (memcmp(line + open, name, nameLen) != 0 || memcmp(line + open + nameLen, ") = ", 4) != 0) return;
      const size_t hexAt = open + nameLen + 4;
      found = lineLen - hexAt == kShaHexLen && parseSha(line + hexAt, kShaHexLen, out);
      return;
    }
    if (lineLen < kShaHexLen + 2 + nameLen || line[kShaHexLen] != ' ') return;
    const char mode = line[kShaHexLen + 1];
    if (mode != ' ' && mode != '*') return;
    const size_t nameAt = kShaHexLen + 2;
    if (lineLen - nameAt != nameLen || memcmp(line + nameAt, name, nameLen) != 0) return;
    found = parseSha(line, kShaHexLen, out);
  });
  return found;
}

// --- Why an update stopped ----------------------------------------------------------------------------------------

// Kept in the result file as its token, so the numbers may change; the tokens may not.
enum class Reason : uint8_t {
  None,
  NoCard,      // the installer could not mount the card
  NoJob,       // no job file: nothing was asked
  BadJob,      // a job file that does not parse, or names another reader
  NoImage,     // firmware.bin missing or unreadable
  Size,        // firmware.bin is not the size the job says
  Sha256,      // firmware.bin's SHA-256 is not the job's
  Image,       // not a whole ESP32 app image (magic, segments, checksum, its own SHA-256)
  Chip,        // built for another chip
  Board,       // built for another reader
  TooLarge,    // larger than the app slot
  CardWrite,   // the attempt count could not be written, so no copy was started
  Erase,       // erasing the app slot failed
  Write,       // writing the app slot failed
  Verify,      // the copy read back is not the image
  BootSelect,  // the boot selection (otadata) could not be written
  GaveUp,      // the automatic attempts are used up
  NotRun,      // (app) a job was left but the installer never answered
};

inline const char* reasonToken(const Reason r) {
  switch (r) {
    case Reason::None:
      return "none";
    case Reason::NoCard:
      return "no-card";
    case Reason::NoJob:
      return "no-job";
    case Reason::BadJob:
      return "bad-job";
    case Reason::NoImage:
      return "no-image";
    case Reason::Size:
      return "size";
    case Reason::Sha256:
      return "sha256";
    case Reason::Image:
      return "image";
    case Reason::Chip:
      return "chip";
    case Reason::Board:
      return "board";
    case Reason::TooLarge:
      return "too-large";
    case Reason::CardWrite:
      return "card-write";
    case Reason::Erase:
      return "erase";
    case Reason::Write:
      return "write";
    case Reason::Verify:
      return "verify";
    case Reason::BootSelect:
      return "boot-select";
    case Reason::GaveUp:
      return "gave-up";
    case Reason::NotRun:
      return "not-run";
  }
  return "?";
}

inline bool reasonFromToken(const char* text, const size_t len, Reason& out) {
  for (uint8_t i = 0; i <= static_cast<uint8_t>(Reason::NotRun); i++) {
    const Reason r = static_cast<Reason>(i);
    const char* token = reasonToken(r);
    if (strlen(token) == len && memcmp(token, text, len) == 0) {
      out = r;
      return true;
    }
  }
  return false;
}

// --- Board tag ----------------------------------------------------------------------------------------------------

// The prefix of the board tag every CrossPoint image carries (network/FirmwareBoardTag.h): the tag is
// "CROSSPOINT-BOARD-V1:<board>;". Its first character does not recur in it, which keeps the scanner's restart exact.
inline constexpr char kBoardTagMagic[] = "CROSSPOINT-BOARD-V1:";

// Finds a board tag in a stream and notes one that names another board. Untagged images pass, as in
// board_tag::Scanner: only a tag naming a different board is refused.
class TagScanner {
 public:
  TagScanner(const char* board, const size_t boardLen) : board_(board), boardLen_(boardLen) {}

  void feed(const uint8_t* data, const size_t len) {
    if (mismatch_ || !board_) return;
    for (size_t i = 0; i < len; i++) {
      const char c = static_cast<char>(data[i]);
      if (capturing_) {
        if (c == ';') {
          capturing_ = false;
          found_[nameLen_] = '\0';
          if (nameLen_ != boardLen_ || memcmp(found_, board_, nameLen_) != 0) {
            mismatch_ = true;
            return;
          }
          matched_ = true;
        } else if (nameLen_ < kMaxName && c > 0x20 && c < 0x7F) {
          found_[nameLen_++] = c;
        } else {
          capturing_ = false;  // overlong or not printable: a chance match of the prefix, not a tag
        }
        continue;
      }
      if (c == kBoardTagMagic[magicMatched_]) {
        if (++magicMatched_ == kMagicLen) {
          magicMatched_ = 0;
          capturing_ = true;
          nameLen_ = 0;
        }
      } else {
        magicMatched_ = (c == kBoardTagMagic[0]) ? 1 : 0;
      }
    }
  }

  bool mismatch() const { return mismatch_; }
  // A tag naming this board was seen.
  bool matched() const { return matched_; }
  // The name in the last tag seen ("" before any).
  const char* found() const { return found_; }

 private:
  static constexpr size_t kMagicLen = sizeof(kBoardTagMagic) - 1;
  static constexpr size_t kMaxName = 23;
  const char* board_;
  size_t boardLen_;
  char found_[kMaxName + 1] = {};
  size_t nameLen_ = 0;
  size_t magicMatched_ = 0;
  bool capturing_ = false;
  bool mismatch_ = false;
  bool matched_ = false;
};

// --- ESP32 app image ----------------------------------------------------------------------------------------------

enum class ImageCheck : uint8_t {
  Ok,
  Short,        // the bytes ended before the image did
  BadMagic,     // no 0xE9 image header
  WrongChip,    // chip_id is not the expected one
  BadSegments,  // no segments, too many, or one running past the end
  TooLarge,     // larger than the slot it is for
  BadChecksum,  // the XOR checksum after the segments does not match
  BadSize,      // a file longer or shorter than its image
  WrongBoard,   // the board tag names another reader
};

inline const char* imageCheckName(const ImageCheck c) {
  switch (c) {
    case ImageCheck::Ok:
      return "ok";
    case ImageCheck::Short:
      return "short";
    case ImageCheck::BadMagic:
      return "bad-magic";
    case ImageCheck::WrongChip:
      return "wrong-chip";
    case ImageCheck::BadSegments:
      return "bad-segments";
    case ImageCheck::TooLarge:
      return "too-large";
    case ImageCheck::BadChecksum:
      return "bad-checksum";
    case ImageCheck::BadSize:
      return "bad-size";
    case ImageCheck::WrongBoard:
      return "wrong-board";
  }
  return "?";
}

inline Reason reasonFor(const ImageCheck c) {
  switch (c) {
    case ImageCheck::Ok:
      return Reason::None;
    case ImageCheck::WrongChip:
      return Reason::Chip;
    case ImageCheck::WrongBoard:
      return Reason::Board;
    case ImageCheck::TooLarge:
      return Reason::TooLarge;
    case ImageCheck::BadSize:
      return Reason::Size;
    default:
      return Reason::Image;
  }
}

// Walks an ESP32 app image as its bytes stream past, without holding it: the 24-byte header (magic, segment count,
// chip_id at 12, hash_appended at 23), each segment's 8-byte header and data, the padding whose last byte is the XOR
// checksum of the segment data, and, when hash_appended, the 32-byte SHA-256 of everything before it. The image's
// own SHA-256 is left to the caller, who hashes the bytes handed to `body` and compares the result with trailer().
class ImageWalker {
 public:
  using BodyFn = void (*)(void* ctx, const uint8_t* data, size_t len);

  struct Expect {
    uint16_t chip = 0xFFFF;       // 0xFFFF: any chip
    const char* board = nullptr;  // nullptr: no board tag check
    size_t boardLen = 0;
    size_t limit = 0;     // the largest image the slot takes (0: no limit)
    size_t fileSize = 0;  // a file's exact size (0: the image says where it ends, as in a flash slot)
  };

  explicit ImageWalker(const Expect& expect, BodyFn body = nullptr, void* ctx = nullptr)
      : expect_(expect), body_(body), ctx_(ctx), tags_(expect.board, expect.boardLen) {
    if (expect_.fileSize != 0 && expect_.limit != 0 && expect_.fileSize > expect_.limit) fail(ImageCheck::TooLarge);
  }

  // Feeds the next bytes. False once a problem is found: the caller may stop reading. Bytes after the end of the
  // image are a problem for a file (fileSize set) and ignored for a slot; ended() says when the image is complete.
  bool feed(const uint8_t* data, const size_t len) {
    size_t i = 0;
    while (i < len && state_ != State::Failed) {
      if (state_ == State::End) {
        if (expect_.fileSize != 0) fail(ImageCheck::BadSize);
        break;
      }
      const size_t n = len - i;
      switch (state_) {
        case State::Header:
          i += takeHeader(data + i, n, kHeaderLen);
          if (have_ == kHeaderLen) startImage();
          break;
        case State::SegHeader:
          i += takeHeader(data + i, n, kSegHeaderLen);
          if (have_ == kSegHeaderLen) startSegment();
          break;
        case State::SegData: {
          const size_t take = n < segLeft_ ? n : segLeft_;
          for (size_t k = 0; k < take; k++) checksum_ ^= data[i + k];
          passBody(data + i, take);
          segLeft_ -= take;
          i += take;
          if (segLeft_ == 0) nextSegment();
          break;
        }
        case State::Pad: {
          const size_t take = n < padLeft_ ? n : padLeft_;
          passBody(data + i, take);
          padLeft_ -= take;
          i += take;
          if (padLeft_ == 0) {
            if (data[i - 1] != checksum_) {
              fail(ImageCheck::BadChecksum);
              break;
            }
            state_ = hashAppended_ ? State::Trailer : State::End;
          }
          break;
        }
        case State::Trailer: {
          const size_t want = kShaLen - have_;
          const size_t take = n < want ? n : want;
          memcpy(trailer_ + have_, data + i, take);
          have_ += take;
          pos_ += take;
          i += take;
          if (have_ == kShaLen) state_ = State::End;
          break;
        }
        default:
          break;
      }
    }
    return state_ != State::Failed;
  }

  // After the last byte: Ok, or what is wrong.
  ImageCheck finish() const {
    if (state_ == State::Failed) return problem_;
    if (state_ != State::End) return ImageCheck::Short;
    if (expect_.fileSize != 0 && pos_ != expect_.fileSize) return ImageCheck::BadSize;
    return ImageCheck::Ok;
  }

  bool ended() const { return state_ == State::End; }
  bool failed() const { return state_ == State::Failed; }
  // The image's whole length, trailer included (valid once ended()).
  size_t imageSize() const { return pos_; }
  bool hashAppended() const { return hashAppended_; }
  // The SHA-256 the image carries (valid once ended() and hashAppended()).
  const uint8_t* trailer() const { return trailer_; }
  uint16_t chip() const { return chip_; }
  const TagScanner& tags() const { return tags_; }

 private:
  static constexpr size_t kHeaderLen = 24;
  static constexpr size_t kSegHeaderLen = 8;
  static constexpr uint8_t kMagic = 0xE9;
  static constexpr uint8_t kChecksumSeed = 0xEF;
  static constexpr uint8_t kMaxSegments = 16;  // ESP_IMAGE_MAX_SEGMENTS

  enum class State : uint8_t { Header, SegHeader, SegData, Pad, Trailer, End, Failed };

  size_t takeHeader(const uint8_t* data, const size_t n, const size_t want) {
    const size_t take = n < want - have_ ? n : want - have_;
    memcpy(head_ + have_, data, take);
    passBody(data, take);
    have_ += take;
    return take;
  }

  void passBody(const uint8_t* data, const size_t len) {
    if (len == 0) return;
    pos_ += len;
    if (body_) body_(ctx_, data, len);
    tags_.feed(data, len);
    if (tags_.mismatch()) fail(ImageCheck::WrongBoard);
  }

  // The furthest the image may reach.
  size_t bound() const {
    if (expect_.fileSize != 0) return expect_.fileSize;
    return expect_.limit != 0 ? expect_.limit : SIZE_MAX;
  }

  void fail(const ImageCheck why) {
    if (state_ == State::Failed) return;
    problem_ = why;
    state_ = State::Failed;
  }

  void startImage() {
    have_ = 0;
    if (head_[0] != kMagic) return fail(ImageCheck::BadMagic);
    segments_ = head_[1];
    chip_ = static_cast<uint16_t>(head_[12] | head_[13] << 8);
    hashAppended_ = head_[23] != 0;
    if (expect_.chip != 0xFFFF && chip_ != expect_.chip) return fail(ImageCheck::WrongChip);
    if (segments_ == 0 || segments_ > kMaxSegments) return fail(ImageCheck::BadSegments);
    state_ = State::SegHeader;
  }

  void startSegment() {
    have_ = 0;
    uint32_t len = 0;
    memcpy(&len, head_ + 4, sizeof(len));  // little-endian on the chip and on the hosts the tests run on
    if (len > bound() || pos_ > bound() - len) return fail(ImageCheck::BadSegments);
    segLeft_ = len;
    state_ = State::SegData;
    if (segLeft_ == 0) nextSegment();
  }

  void nextSegment() {
    if (++segmentsSeen_ < segments_) {
      state_ = State::SegHeader;
      return;
    }
    // The checksum byte ends a 16-byte block: pad to the next multiple of 16 after pos_.
    const size_t padEnd = (pos_ + 16) & ~static_cast<size_t>(15);
    const size_t total = padEnd + (hashAppended_ ? kShaLen : 0);
    if (expect_.limit != 0 && total > expect_.limit) return fail(ImageCheck::TooLarge);
    if (expect_.fileSize != 0 && total != expect_.fileSize) return fail(ImageCheck::BadSize);
    padLeft_ = padEnd - pos_;
    state_ = State::Pad;
  }

  Expect expect_;
  BodyFn body_;
  void* ctx_;
  TagScanner tags_;
  State state_ = State::Header;
  ImageCheck problem_ = ImageCheck::Ok;
  uint8_t head_[kHeaderLen] = {};
  size_t have_ = 0;
  size_t pos_ = 0;
  uint8_t segments_ = 0;
  uint8_t segmentsSeen_ = 0;
  size_t segLeft_ = 0;
  size_t padLeft_ = 0;
  uint8_t checksum_ = kChecksumSeed;
  bool hashAppended_ = false;
  uint16_t chip_ = 0xFFFF;
  uint8_t trailer_[kShaLen] = {};
};

// --- The job ------------------------------------------------------------------------------------------------------

// What the app asks the installer to install. Plain text, key=value, so a person can read it off the card.
struct Job {
  uint32_t size = 0;
  uint8_t sha[kShaLen] = {};
  char board[24] = {};
  char version[40] = {};
};

inline constexpr char kJobHeader[] = "crossfade-update-job 1";

namespace detail {

inline void copyField(char* out, const size_t cap, const char* text, const size_t len) {
  const size_t n = len < cap - 1 ? len : cap - 1;
  memcpy(out, text, n);
  out[n] = '\0';
}

// A decimal number taking the whole of `text`.
inline bool parseU32(const char* text, const size_t len, uint32_t& out) {
  if (len == 0 || len > 10) return false;
  uint64_t v = 0;
  for (size_t i = 0; i < len; i++) {
    if (text[i] < '0' || text[i] > '9') return false;
    v = v * 10 + static_cast<uint64_t>(text[i] - '0');
  }
  if (v > UINT32_MAX) return false;
  out = static_cast<uint32_t>(v);
  return true;
}

// "key=value": calls fn(key, keyLen, value, valueLen) for each such line after the first (the header).
template <typename Fn>
bool forEachField(const char* text, const size_t len, const char* header, Fn&& fn) {
  bool first = true;
  bool headerOk = false;
  forEachLine(text, len, [&](const char* line, const size_t lineLen) {
    if (first) {
      first = false;
      headerOk = lineLen == strlen(header) && memcmp(line, header, lineLen) == 0;
      return;
    }
    if (!headerOk) return;
    const char* eq = static_cast<const char*>(memchr(line, '=', lineLen));
    if (!eq) return;
    const size_t keyLen = static_cast<size_t>(eq - line);
    fn(line, keyLen, eq + 1, lineLen - keyLen - 1);
  });
  return headerOk;
}

inline bool keyIs(const char* key, const size_t len, const char* name) {
  return strlen(name) == len && memcmp(key, name, len) == 0;
}

}  // namespace detail

// The job as text; the length written, or 0 when `cap` is too small.
inline size_t formatJob(const Job& job, char* out, const size_t cap) {
  char hex[kShaHexLen + 1];
  toHex(job.sha, kShaLen, hex);
  const int n = snprintf(out, cap, "%s\nsize=%lu\nsha256=%s\nboard=%s\nversion=%s\n", kJobHeader,
                         static_cast<unsigned long>(job.size), hex, job.board, job.version);
  return n > 0 && static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : 0;
}

// size, sha256 and board are required; version is for the logs and the result.
inline bool parseJob(const char* text, const size_t len, Job& out) {
  out = Job{};
  bool size = false;
  bool sha = false;
  bool board = false;
  const bool header =
      detail::forEachField(text, len, kJobHeader, [&](const char* k, size_t kl, const char* v, size_t vl) {
        if (detail::keyIs(k, kl, "size")) {
          size = detail::parseU32(v, vl, out.size) && out.size > 0;
        } else if (detail::keyIs(k, kl, "sha256")) {
          sha = vl == kShaHexLen && parseSha(v, vl, out.sha);
        } else if (detail::keyIs(k, kl, "board")) {
          board = vl > 0 && vl < sizeof(out.board);
          detail::copyField(out.board, sizeof(out.board), v, vl);
        } else if (detail::keyIs(k, kl, "version")) {
          detail::copyField(out.version, sizeof(out.version), v, vl);
        }
      });
  return header && size && sha && board;
}

// --- Attempts -----------------------------------------------------------------------------------------------------

inline size_t formatAttempts(const uint32_t attempts, char* out, const size_t cap) {
  const int n = snprintf(out, cap, "%lu\n", static_cast<unsigned long>(attempts));
  return n > 0 && static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : 0;
}

// No file: none yet. A file that does not read as a number counts as all used up, so a damaged count can never
// give the installer more copies than kAutoAttempts.
inline uint32_t parseAttempts(const bool present, const char* text, const size_t len) {
  if (!present) return 0;
  size_t n = len;
  while (n > 0 && (text[n - 1] == '\n' || text[n - 1] == '\r')) n--;
  uint32_t v = 0;
  return detail::parseU32(text, n, v) ? v : kAutoAttempts;
}

// --- The result ---------------------------------------------------------------------------------------------------

enum class Outcome : uint8_t {
  Installed,  // the new image is in the app slot and boots
  Failed,     // nothing was erased; the app that was there boots again
  Waiting,    // the app slot is no longer whole and the card cannot finish the copy: the installer waits
};

inline const char* outcomeToken(const Outcome o) {
  switch (o) {
    case Outcome::Installed:
      return "installed";
    case Outcome::Failed:
      return "failed";
    case Outcome::Waiting:
      return "waiting";
  }
  return "?";
}

struct Result {
  Outcome outcome = Outcome::Failed;
  Reason reason = Reason::None;
  uint32_t attempts = 0;
  char version[40] = {};
};

inline constexpr char kResultHeader[] = "crossfade-update-result 1";

inline size_t formatResult(const Result& r, char* out, const size_t cap) {
  const int n =
      snprintf(out, cap, "%s\noutcome=%s\nreason=%s\nattempts=%lu\nversion=%s\n", kResultHeader,
               outcomeToken(r.outcome), reasonToken(r.reason), static_cast<unsigned long>(r.attempts), r.version);
  return n > 0 && static_cast<size_t>(n) < cap ? static_cast<size_t>(n) : 0;
}

inline bool parseResult(const char* text, const size_t len, Result& out) {
  out = Result{};
  bool outcome = false;
  const bool header =
      detail::forEachField(text, len, kResultHeader, [&](const char* k, size_t kl, const char* v, size_t vl) {
        if (detail::keyIs(k, kl, "outcome")) {
          for (const Outcome o : {Outcome::Installed, Outcome::Failed, Outcome::Waiting}) {
            if (detail::keyIs(v, vl, outcomeToken(o))) {
              out.outcome = o;
              outcome = true;
            }
          }
        } else if (detail::keyIs(k, kl, "reason")) {
          if (!reasonFromToken(v, vl, out.reason)) out.reason = Reason::None;
        } else if (detail::keyIs(k, kl, "attempts")) {
          if (!detail::parseU32(v, vl, out.attempts)) out.attempts = 0;
        } else if (detail::keyIs(k, kl, "version")) {
          detail::copyField(out.version, sizeof(out.version), v, vl);
        }
      });
  return header && outcome;
}

// --- The installer's decision -------------------------------------------------------------------------------------

enum class Step : uint8_t {
  BootApp,   // leave the app slot as it is and boot it (a result says why, unless nothing was asked)
  Install,   // record one more attempt, then erase the app slot and copy the image in
  Finalize,  // the app slot already holds the image: clear the job and boot it
  Wait,      // the app slot is not whole and cannot be finished now: sleep until the power button
};

inline const char* stepName(const Step s) {
  switch (s) {
    case Step::BootApp:
      return "boot-app";
    case Step::Install:
      return "install";
    case Step::Finalize:
      return "finalize";
    case Step::Wait:
      return "wait";
  }
  return "?";
}

// What the installer knows when it decides, all of it found again at each start: nothing it decides on is kept
// only in memory, so a power cut anywhere leads back here.
struct InstallerFacts {
  bool cardMounted = false;
  bool jobPresent = false;
  bool jobValid = false;
  Reason imageProblem = Reason::None;  // None: firmware.bin is the job's image and fits this reader
  bool appValid = false;               // the app slot holds a whole image whose own SHA-256 matches
  bool appIsStaged = false;            // ... and it is the job's image
  uint32_t attempts = 0;               // copies already started for this job
  bool userWake = false;               // this start came from the power button (or power on), not a reset
};

struct InstallerDecision {
  Step step;
  Reason reason;
};

inline InstallerDecision decide(const InstallerFacts& f) {
  // Every refusal ends the same way: an app slot that is still whole boots; one that is not waits for the card.
  const auto refuse = [&f](const Reason why) {
    return InstallerDecision{f.appValid ? Step::BootApp : Step::Wait, why};
  };
  if (!f.cardMounted) return refuse(Reason::NoCard);
  if (!f.jobPresent) return refuse(Reason::NoJob);
  if (!f.jobValid) return refuse(Reason::BadJob);
  if (f.imageProblem != Reason::None) return refuse(f.imageProblem);
  if (f.appIsStaged) return {Step::Finalize, Reason::None};
  if (f.attempts >= kAutoAttempts && !f.userWake) return refuse(Reason::GaveUp);
  return {Step::Install, Reason::None};
}

// --- The app's side -----------------------------------------------------------------------------------------------

enum class Path : uint8_t {
  TwoSlot,  // a second OTA slot: the image streams into it (OtaUpdater's own path)
  Card,     // one slot, and the installer can be put in the factory slot: by way of the card
  None,     // neither: this reader cannot update itself
};

// secondSlot: the next update partition is not the running one.
inline Path choosePath(const bool secondSlot, const bool cardPossible) {
  if (secondSlot) return Path::TwoSlot;
  return cardPossible ? Path::Card : Path::None;
}

// Below this charge, and with no external power, an update does not begin (before anything is downloaded): the copy
// erases the running firmware, and a reader that dies halfway waits in the installer until it is charged.
inline constexpr uint16_t kMinBatteryPercent = 20;

// percentKnown: the board reads its battery and this reading worked. A reader that cannot tell is not held back, and
// neither is one on external power, whatever the battery says.
inline bool batteryAllowsUpdate(const bool percentKnown, const uint16_t percent, const bool externalPower) {
  if (externalPower || !percentKnown) return true;
  return percent >= kMinBatteryPercent;
}

// --- Console (development builds) ---------------------------------------------------------------------------------

// "CMD:UPDATE URL <address> [<sha256>]" or "CMD:UPDATE FILE <path on the card> [<sha256>]": an update from anywhere,
// whatever its version, so the whole path can be tried without publishing a release. No spaces in the path, and not
// inside kDir, which the update clears before it starts.
struct ConsoleRequest {
  bool fromCard = false;
  char where[384] = {};
  bool haveSha = false;
  uint8_t sha[kShaLen] = {};
};

inline bool parseConsole(const char* words, ConsoleRequest& out) {
  out = ConsoleRequest{};
  const char* parts[4] = {};
  size_t lens[4] = {};
  size_t count = 0;
  for (const char* p = words; *p;) {
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (!*p) break;
    const char* start = p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') p++;
    if (count == 4) return false;
    parts[count] = start;
    lens[count++] = static_cast<size_t>(p - start);
  }
  if (count < 2 || count > 3) return false;
  const auto is = [](const char* word, const size_t len, const char* name) {
    if (strlen(name) != len) return false;
    for (size_t i = 0; i < len; i++) {
      const char c = (word[i] >= 'a' && word[i] <= 'z') ? static_cast<char>(word[i] - 32) : word[i];
      if (c != name[i]) return false;
    }
    return true;
  };
  if (is(parts[0], lens[0], "FILE")) {
    out.fromCard = true;
    if (parts[1][0] != '/') return false;
    // FAT names ignore case: "/.CrossPoint/..." is the same folder.
    constexpr size_t dirLen = sizeof(kDir) - 1;
    bool inDir = lens[1] >= dirLen && (lens[1] == dirLen || parts[1][dirLen] == '/');
    for (size_t i = 0; inDir && i < dirLen; i++) {
      const char a = parts[1][i] >= 'A' && parts[1][i] <= 'Z' ? static_cast<char>(parts[1][i] + 32) : parts[1][i];
      inDir = a == kDir[i];
    }
    if (inDir) return false;
  } else if (!is(parts[0], lens[0], "URL") ||
             !(startsWith(parts[1], lens[1], "http://") || startsWith(parts[1], lens[1], "https://"))) {
    return false;
  }
  if (lens[1] >= sizeof(out.where)) return false;
  memcpy(out.where, parts[1], lens[1]);
  out.where[lens[1]] = '\0';
  if (count == 3) {
    if (lens[2] != kShaHexLen || !parseSha(parts[2], lens[2], out.sha)) return false;
    out.haveSha = true;
  }
  return true;
}

// What the app does at start-up with what the installer left.
struct BootReport {
  bool installed = false;    // the installer reports this image installed
  bool showFailure = false;  // tell the person the update did not install
  Reason reason = Reason::None;
};

// result: the parsed result file, or nullptr when there is none (or it does not parse).
inline BootReport bootReport(const Result* result, const bool jobPresent) {
  BootReport report;
  if (result) {
    report.reason = result->reason;
    report.installed = result->outcome == Outcome::Installed;
    // A result without a running app to read it (Waiting) is history once an app runs again: nothing to show.
    report.showFailure = result->outcome == Outcome::Failed;
    return report;
  }
  if (jobPresent) {
    // The app wrote a job and restarted, and here it is again without a word from the installer: the boot selection
    // was not switched, or the reader did not start the installer.
    report.showFailure = true;
    report.reason = Reason::NotRun;
  }
  return report;
}

}  // namespace cardupdate
