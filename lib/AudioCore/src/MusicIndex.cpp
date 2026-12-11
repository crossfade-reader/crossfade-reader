#include "MusicIndex.h"

#include <algorithm>
#include <cstring>

#include "Alloc.h"
#include "Text.h"

namespace audio {
namespace {

constexpr uint32_t kHeader = 64, kTrackRec = 72, kAlbumRec = 40, kArtistRec = 24;
constexpr uint16_t kVersion = 1;

void put16(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}
void put32(uint8_t* p, uint32_t v) {
  put16(p, v & 0xFFFF);
  put16(p + 2, v >> 16);
}
uint32_t get16(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8); }
uint32_t get32(const uint8_t* p) { return get16(p) | (get16(p + 2) << 16); }

int ciCompare(const char* a, const char* b) {
  for (;; a++, b++) {
    int x = static_cast<unsigned char>(*a), y = static_cast<unsigned char>(*b);
    if (x >= 'A' && x <= 'Z') x += 32;
    if (y >= 'A' && y <= 'Z') y += 32;
    if (x != y) return x < y ? -1 : 1;
    if (!x) return 0;
  }
}

int keyCompare(const char* a, const char* b) {
  char ka[104], kb[104];
  sortKey(a, ka, sizeof(ka));
  sortKey(b, kb, sizeof(kb));
  return naturalCompare(ka, kb);
}

struct Rec {
  uint32_t dir, name, title, artist, albumArtist, album;  // pool offsets
  uint32_t durationMs, coverLength, fileSize, mtime;
  uint64_t coverOffset;
  uint16_t trackNo, trackTotal, discNo, year;
  uint8_t format, coverType;
};
struct Alb {
  uint32_t name, artist;  // pool offsets
  uint32_t count, start;  // start = index into the grouping array
  uint32_t year, coverTrack, firstTrack, artistIdx, listStart;
  uint32_t sortedPos;
};
struct Art {
  uint32_t name, albumCount, trackCount, listStart;
};

// Fixed-size pages so growth never needs the old and the new copy alive at once.
template <typename T, uint32_t kPage>
class Paged {
 public:
  ~Paged() {
    for (uint32_t i = 0; i < pages_.size(); i++) release(pages_[i]);
  }
  bool push(const T& v) {
    if (n_ % kPage == 0) {
      T* p = static_cast<T*>(allocate(sizeof(T) * kPage));
      if (!p || !pages_.push(p)) {
        release(p);
        return false;
      }
    }
    pages_[n_ / kPage][n_ % kPage] = v;
    n_++;
    return true;
  }
  T& operator[](uint32_t i) { return pages_[i / kPage][i % kPage]; }
  const T& operator[](uint32_t i) const { return pages_[i / kPage][i % kPage]; }
  uint32_t size() const { return n_; }

 private:
  HookArray<T*> pages_;
  uint32_t n_ = 0;
};

// String pool in 16 KB blocks; a string never straddles a block. Offsets are (block << 14) | position and the
// file stores the blocks at a 16 KB stride, so an offset is also the offset inside the file's pool.
constexpr uint32_t kBlock = 16384;
class Pool {
 public:
  Pool() {
    char z = 0;
    add(&z, 1);  // offset 0 = empty string
  }
  ~Pool() {
    for (uint32_t i = 0; i < blocks_.size(); i++) release(blocks_[i]);
  }
  const char* str(uint32_t off) const { return blocks_[off >> 14] + (off & (kBlock - 1)); }
  uint32_t add(const char* s, uint32_t n) {  // n includes the NUL; 0xFFFFFFFF on failure
    if (n > kBlock) return 0xFFFFFFFFu;
    if (!blocks_.size() || used_ + n > kBlock) {
      char* b = static_cast<char*>(allocate(kBlock));
      if (!b || !blocks_.push(b)) {
        release(b);
        return 0xFFFFFFFFu;
      }
      std::memset(b, 0, kBlock);  // the unused tail goes into the file: keep it deterministic
      used_ = 0;
    }
    const uint32_t off = ((blocks_.size() - 1) << 14) | used_;
    std::memcpy(blocks_[blocks_.size() - 1] + used_, s, n);
    used_ += n;
    return off;
  }
  uint32_t fileSize() const { return blocks_.size() ? (blocks_.size() - 1) * kBlock + used_ : 0; }
  uint32_t blockCount() const { return blocks_.size(); }
  const char* block(uint32_t i) const { return blocks_[i]; }
  uint32_t blockBytes(uint32_t i) const { return i + 1 == blocks_.size() ? used_ : kBlock; }

 private:
  HookArray<char*> blocks_;
  uint32_t used_ = 0;
};

}  // namespace

struct IndexWriter::Impl {
  Paged<Rec, 256> recs;
  Pool pool;
  HookArray<uint32_t> dedupe;  // open-addressing table of pool offsets (+1), best effort
  static constexpr uint32_t kSlots = 8192;

  Impl() {
    dedupe.reserve(kSlots);
    for (uint32_t i = 0; i < kSlots; i++) dedupe.push(0);
  }
  const char* str(uint32_t off) const { return pool.str(off); }

  uint32_t add(const char* s, bool dedup, uint32_t len = 0xFFFFFFFFu) {
    const uint32_t n = len == 0xFFFFFFFFu ? static_cast<uint32_t>(std::strlen(s)) : len;
    if (n == 0) return 0;
    char tmp[300];
    if (n >= sizeof(tmp)) return 0xFFFFFFFFu;
    std::memcpy(tmp, s, n);
    tmp[n] = 0;
    uint32_t slot = 0;
    if (dedup) {
      uint32_t h = 2166136261u;
      for (uint32_t i = 0; i < n; i++) h = (h ^ static_cast<uint8_t>(tmp[i])) * 16777619u;
      bool placed = false;
      for (uint32_t probe = 0; probe < 16; probe++) {
        const uint32_t sl = (h + probe) & (kSlots - 1);
        const uint32_t e = dedupe[sl];
        if (!e) {
          slot = sl;
          placed = true;
          break;
        }
        if (std::strcmp(str(e - 1), tmp) == 0) return e - 1;
      }
      if (!placed) dedup = false;
    }
    const uint32_t off = pool.add(tmp, n + 1);
    if (off != 0xFFFFFFFFu && dedup) dedupe[slot] = off + 1;
    return off;
  }
};

IndexWriter::~IndexWriter() { delete impl_; }

bool IndexWriter::addTrack(const char* path, const TrackInfo& ti, uint32_t fileSize, uint32_t mtime) {
  if (failed_ || count_ >= kIndexMaxTracks || !path || std::strlen(path) >= sizeof(IndexTrack::path)) return false;
  const char* slash = std::strrchr(path, '/');
  if (!slash) return false;  // paths are absolute: the directory is stored once per folder
  if (!impl_) {
    impl_ = new (std::nothrow) Impl();
    if (!impl_) {
      failed_ = true;
      return false;
    }
  }
  Rec r;
  std::memset(&r, 0, sizeof(r));
  // title falls back to the file name without its extension
  char fallback[96];
  const char* title = ti.title;
  if (!title[0]) {
    const char* b = slash + 1;
    const char* dot = std::strrchr(b, '.');
    size_t n = dot && dot != b ? static_cast<size_t>(dot - b) : std::strlen(b);
    if (n >= sizeof(fallback)) n = sizeof(fallback) - 1;
    std::memcpy(fallback, b, n);
    fallback[n] = 0;
    title = fallback;
  }
  const uint32_t F = 0xFFFFFFFFu;
  r.dir = impl_->add(path, true, static_cast<uint32_t>(slash - path));
  r.name = impl_->add(slash + 1, false);
  r.title = impl_->add(title, false);
  r.artist = impl_->add(ti.artist, true);
  r.albumArtist = impl_->add(ti.albumArtist, true);
  r.album = impl_->add(ti.album, true);
  if (r.dir == F || r.name == F || r.title == F || r.artist == F || r.albumArtist == F || r.album == F) {
    failed_ = true;
    return false;
  }
  r.durationMs = ti.durationMs;
  r.coverLength = ti.coverLength;
  r.coverOffset = ti.coverOffset;
  r.fileSize = fileSize;
  r.mtime = mtime;
  r.trackNo = ti.trackNo;
  r.trackTotal = ti.trackTotal;
  r.discNo = ti.discNo;
  r.year = ti.year;
  r.format = static_cast<uint8_t>(ti.format);
  r.coverType = static_cast<uint8_t>(ti.coverType);
  if (!impl_->recs.push(r)) {
    failed_ = true;
    return false;
  }
  count_++;
  return true;
}

bool IndexWriter::finish() {
  if (failed_) return false;
  if (!impl_) {
    impl_ = new (std::nothrow) Impl();
    if (!impl_) return false;
  }
  Impl& I = *impl_;
  const uint32_t n = I.recs.size();
  // Everything below works on insertion indexes ("ins"); `rank` turns one into its track id (path order).
  HookArray<uint32_t> byPath, rank, grp, songs, albumNameOff, trackAlbum;
  HookArray<Alb> albs;
  HookArray<Art> arts;
  HookArray<uint32_t> albOrder, byArtist, artGroupOfAlbum, artOrder, artPos, albList, artList;
  if (!byPath.reserve(n + 1) || !rank.reserve(n + 1) || !grp.reserve(n + 1) || !songs.reserve(n + 1) ||
      !albumNameOff.reserve(n + 1) || !trackAlbum.reserve(n + 1))
    return false;

  // 1) track ids = (directory, file name) order
  for (uint32_t i = 0; i < n; i++) {
    byPath.push(i);
    rank.push(0);
    trackAlbum.push(0);
  }
  std::sort(byPath.data(), byPath.data() + n, [&](uint32_t a, uint32_t b) {
    const int c = std::strcmp(I.str(I.recs[a].dir), I.str(I.recs[b].dir));
    if (c) return c < 0;
    return std::strcmp(I.str(I.recs[a].name), I.str(I.recs[b].name)) < 0;
  });
  for (uint32_t id = 0; id < n; id++) rank[byPath[id]] = id;

  // 2) album grouping: (album artist or artist, album or folder name)
  auto albumArtistOf = [&](uint32_t ins) {
    return I.recs[ins].albumArtist ? I.recs[ins].albumArtist : I.recs[ins].artist;
  };
  for (uint32_t i = 0; i < n; i++) {
    const Rec& r = I.recs[i];
    uint32_t nameOff = r.album;
    if (!nameOff) {
      // folder name = last component of the directory
      const char* dir = I.str(r.dir);
      const char* end = dir + std::strlen(dir);
      const char* start = end;
      while (start > dir && start[-1] != '/') start--;
      if (end > start) {
        nameOff = I.add(start, true, static_cast<uint32_t>(end - start));
        if (nameOff == 0xFFFFFFFFu) return false;
      }
    }
    albumNameOff.push(nameOff);
    grp.push(i);
  }
  std::sort(grp.data(), grp.data() + n, [&](uint32_t a, uint32_t b) {
    const int c = ciCompare(I.str(albumArtistOf(a)), I.str(albumArtistOf(b)));
    if (c) return c < 0;
    const int d = ciCompare(I.str(albumNameOff[a]), I.str(albumNameOff[b]));
    if (d) return d < 0;
    return rank[a] < rank[b];  // deterministic whichever order the tracks were added in
  });
  for (uint32_t i = 0; i < n;) {
    uint32_t j = i + 1;
    const uint32_t a = grp[i];
    while (j < n && ciCompare(I.str(albumArtistOf(grp[j])), I.str(albumArtistOf(a))) == 0 &&
           ciCompare(I.str(albumNameOff[grp[j]]), I.str(albumNameOff[a])) == 0)
      j++;
    Alb al;
    std::memset(&al, 0, sizeof(al));
    al.name = albumNameOff[a];
    al.artist = albumArtistOf(a);
    al.start = i;
    al.count = j - i;
    al.coverTrack = kIndexNone;
    // within the album: disc, track, natural file name
    std::sort(grp.data() + i, grp.data() + j, [&](uint32_t x, uint32_t y) {
      const Rec &rx = I.recs[x], &ry = I.recs[y];
      if (rx.discNo != ry.discNo) return rx.discNo < ry.discNo;
      if (rx.trackNo != ry.trackNo) return rx.trackNo < ry.trackNo;
      const int c = naturalCompare(I.str(rx.name), I.str(ry.name));
      if (c) return c < 0;
      return rank[x] < rank[y];
    });
    al.firstTrack = rank[grp[i]];
    uint32_t year = 0;
    for (uint32_t k = i; k < j; k++) {
      const Rec& r = I.recs[grp[k]];
      if (r.year && (!year || r.year < year)) year = r.year;
      if (al.coverTrack == kIndexNone && r.coverType != 0) al.coverTrack = rank[grp[k]];
    }
    al.year = year;
    if (!albs.push(al)) return false;
    i = j;
  }
  const uint32_t nAlb = albs.size();

  // 3) sort albums by key -> sorted position
  if (!albOrder.reserve(nAlb + 1)) return false;
  for (uint32_t i = 0; i < nAlb; i++) albOrder.push(i);
  std::sort(albOrder.data(), albOrder.data() + nAlb, [&](uint32_t a, uint32_t b) {
    int c = keyCompare(I.str(albs[a].name), I.str(albs[b].name));
    if (c) return c < 0;
    c = keyCompare(I.str(albs[a].artist), I.str(albs[b].artist));
    if (c) return c < 0;
    return a < b;
  });
  for (uint32_t i = 0; i < nAlb; i++) albs[albOrder[i]].sortedPos = i;

  // 4) artists (by album-level artist name, case-insensitive), sorted by key
  if (!byArtist.reserve(nAlb + 1) || !artGroupOfAlbum.reserve(nAlb + 1)) return false;
  for (uint32_t i = 0; i < nAlb; i++) {
    byArtist.push(i);
    artGroupOfAlbum.push(0);
  }
  std::sort(byArtist.data(), byArtist.data() + nAlb, [&](uint32_t a, uint32_t b) {
    const int c = ciCompare(I.str(albs[a].artist), I.str(albs[b].artist));
    return c ? c < 0 : a < b;
  });
  for (uint32_t i = 0; i < nAlb;) {
    uint32_t j = i + 1;
    while (j < nAlb && ciCompare(I.str(albs[byArtist[j]].artist), I.str(albs[byArtist[i]].artist)) == 0) j++;
    Art ar;
    std::memset(&ar, 0, sizeof(ar));
    ar.name = albs[byArtist[i]].artist;
    ar.albumCount = j - i;
    for (uint32_t k = i; k < j; k++) {
      ar.trackCount += albs[byArtist[k]].count;
      artGroupOfAlbum[byArtist[k]] = arts.size();
    }
    if (!arts.push(ar)) return false;
    i = j;
  }
  const uint32_t nArt = arts.size();
  if (!artOrder.reserve(nArt + 1) || !artPos.reserve(nArt + 1)) return false;
  for (uint32_t i = 0; i < nArt; i++) {
    artOrder.push(i);
    artPos.push(0);
  }
  std::sort(artOrder.data(), artOrder.data() + nArt, [&](uint32_t a, uint32_t b) {
    const int c = keyCompare(I.str(arts[a].name), I.str(arts[b].name));
    return c ? c < 0 : a < b;
  });
  for (uint32_t i = 0; i < nArt; i++) artPos[artOrder[i]] = i;
  for (uint32_t i = 0; i < nAlb; i++) albs[i].artistIdx = artPos[artGroupOfAlbum[i]];

  // 5) artist -> albums by year then name (year 0 last)
  if (!artList.reserve(nAlb + 1)) return false;
  for (uint32_t pos = 0; pos < nArt; pos++) {
    Art& ar = arts[artOrder[pos]];
    const uint32_t start = artList.size();
    for (uint32_t i = 0; i < nAlb; i++)
      if (artGroupOfAlbum[i] == artOrder[pos]) artList.push(albs[i].sortedPos);
    std::sort(artList.data() + start, artList.data() + artList.size(), [&](uint32_t pa, uint32_t pb) {
      const Alb& a = albs[albOrder[pa]];
      const Alb& b = albs[albOrder[pb]];
      const uint32_t ya = a.year ? a.year : 0xFFFF, yb = b.year ? b.year : 0xFFFF;
      if (ya != yb) return ya < yb;
      const int c = keyCompare(I.str(a.name), I.str(b.name));
      return c ? c < 0 : pa < pb;
    });
    ar.listStart = start;
  }

  // 6) album -> tracks list in sorted album order (track ids)
  if (!albList.reserve(n + 1)) return false;
  for (uint32_t pos = 0; pos < nAlb; pos++) {
    Alb& al = albs[albOrder[pos]];
    al.listStart = albList.size();
    for (uint32_t k = 0; k < al.count; k++) albList.push(rank[grp[al.start + k]]);
  }

  // 7) songs by title (stored as track ids)
  for (uint32_t i = 0; i < n; i++) songs.push(i);
  std::sort(songs.data(), songs.data() + n, [&](uint32_t a, uint32_t b) {
    const Rec &ra = I.recs[a], &rb = I.recs[b];
    int c = keyCompare(I.str(ra.title), I.str(rb.title));
    if (c) return c < 0;
    c = keyCompare(I.str(ra.artist), I.str(rb.artist));
    if (c) return c < 0;
    return rank[a] < rank[b];
  });
  for (uint32_t i = 0; i < nAlb; i++)
    for (uint32_t k = 0; k < albs[i].count; k++) trackAlbum[grp[albs[i].start + k]] = albs[i].sortedPos;

  // ---- write -----------------------------------------------------------------------------------------------
  const uint32_t offTracks = kHeader;
  const uint32_t offAlbums = offTracks + n * kTrackRec;
  const uint32_t offArtists = offAlbums + nAlb * kAlbumRec;
  const uint32_t offSongs = offArtists + nArt * kArtistRec;
  const uint32_t offAlbumList = offSongs + n * 4;
  const uint32_t offArtistList = offAlbumList + n * 4;
  const uint32_t offPool = offArtistList + nAlb * 4;
  const uint32_t poolBytes = I.pool.fileSize();
  const uint32_t total = offPool + poolBytes;

  uint8_t buf[512];
  uint32_t fill = 0;
  bool ok = true;
  auto flush = [&]() {
    if (fill && !sink_.write(buf, fill)) ok = false;
    fill = 0;
  };
  auto emit = [&](const uint8_t* p, uint32_t len) {
    while (len) {
      uint32_t c = sizeof(buf) - fill;
      if (c > len) c = len;
      std::memcpy(buf + fill, p, c);
      fill += c;
      p += c;
      len -= c;
      if (fill == sizeof(buf)) flush();
    }
  };

  uint8_t h[kHeader] = {};
  std::memcpy(h, "PMIX", 4);
  put16(h + 4, kVersion);
  put16(h + 6, kHeader);
  put32(h + 8, n);
  put32(h + 12, nAlb);
  put32(h + 16, nArt);
  put32(h + 20, poolBytes);
  put32(h + 24, offTracks);
  put32(h + 28, offAlbums);
  put32(h + 32, offArtists);
  put32(h + 36, offSongs);
  put32(h + 40, offAlbumList);
  put32(h + 44, offArtistList);
  put32(h + 48, offPool);
  put32(h + 52, total);
  if (!sink_.seek(0)) return false;
  emit(h, kHeader);

  for (uint32_t id = 0; id < n; id++) {
    const uint32_t ins = byPath[id];
    const Rec& r = I.recs[ins];
    uint8_t b[kTrackRec] = {};
    put32(b + 0, r.dir);
    put32(b + 4, r.name);
    put32(b + 8, r.title);
    put32(b + 12, r.artist);
    put32(b + 16, r.albumArtist);
    put32(b + 20, r.album);
    const uint32_t ap = trackAlbum[ins];
    put32(b + 24, ap);
    put32(b + 28, albs[albOrder[ap]].artistIdx);
    put32(b + 32, r.durationMs);
    put32(b + 36, static_cast<uint32_t>(r.coverOffset));
    put32(b + 40, static_cast<uint32_t>(r.coverOffset >> 32));
    put32(b + 44, r.coverLength);
    put32(b + 48, r.fileSize);
    put32(b + 52, r.mtime);
    put16(b + 56, r.trackNo);
    put16(b + 58, r.trackTotal);
    put16(b + 60, r.discNo);
    put16(b + 62, r.year);
    b[64] = r.format;
    b[65] = r.coverType;
    emit(b, kTrackRec);
  }
  for (uint32_t pos = 0; pos < nAlb; pos++) {
    const Alb& al = albs[albOrder[pos]];
    uint8_t b[kAlbumRec] = {};
    put32(b + 0, al.name);
    put32(b + 4, al.artist);
    put32(b + 8, al.count);
    put32(b + 12, al.listStart);
    put32(b + 16, al.firstTrack);
    put32(b + 20, al.coverTrack);
    put32(b + 24, al.artistIdx);
    put16(b + 28, al.year);
    emit(b, kAlbumRec);
  }
  for (uint32_t pos = 0; pos < nArt; pos++) {
    const Art& ar = arts[artOrder[pos]];
    uint8_t b[kArtistRec] = {};
    put32(b + 0, ar.name);
    put32(b + 4, ar.albumCount);
    put32(b + 8, ar.trackCount);
    put32(b + 12, ar.listStart);
    emit(b, kArtistRec);
  }
  uint8_t w[4];
  for (uint32_t i = 0; i < n; i++) {
    put32(w, rank[songs[i]]);
    emit(w, 4);
  }
  for (uint32_t i = 0; i < n; i++) {
    put32(w, albList[i]);
    emit(w, 4);
  }
  for (uint32_t i = 0; i < nAlb; i++) {
    put32(w, artList[i]);
    emit(w, 4);
  }
  for (uint32_t bi = 0; bi < I.pool.blockCount(); bi++) {
    const uint32_t len = I.pool.blockBytes(bi);
    // blocks keep their 16 KB stride in the file; only the last one is short
    emit(reinterpret_cast<const uint8_t*>(I.pool.block(bi)), len);
  }
  flush();
  return ok;
}

// ---- reader ---------------------------------------------------------------------------------------------------

bool IndexReader::rd(uint64_t off, void* dst, uint32_t n) { return f_ && f_->readAt(off, dst, n); }
uint32_t IndexReader::u32At(uint64_t off) {
  uint8_t b[4];
  return rd(off, b, 4) ? get32(b) : kIndexNone;
}

bool IndexReader::open(AudioFile* f) {
  f_ = f;
  nTracks_ = nAlbums_ = nArtists_ = 0;
  uint8_t h[kHeader];
  if (!f || f->size() < kHeader || !f->readAt(0, h, kHeader)) return false;
  if (std::memcmp(h, "PMIX", 4) != 0 || get16(h + 4) != kVersion || get16(h + 6) != kHeader) return false;
  const uint32_t n = get32(h + 8), na = get32(h + 12), nr = get32(h + 16);
  poolSize_ = get32(h + 20);
  offTracks_ = get32(h + 24);
  offAlbums_ = get32(h + 28);
  offArtists_ = get32(h + 32);
  offSongs_ = get32(h + 36);
  offAlbumList_ = get32(h + 40);
  offArtistList_ = get32(h + 44);
  offPool_ = get32(h + 48);
  if (get32(h + 52) != f->size() || offPool_ + static_cast<uint64_t>(poolSize_) != f->size()) return false;
  if (n > kIndexMaxTracks || offAlbums_ != offTracks_ + n * kTrackRec || offArtists_ != offAlbums_ + na * kAlbumRec ||
      offSongs_ != offArtists_ + nr * kArtistRec || offAlbumList_ != offSongs_ + n * 4 ||
      offArtistList_ != offAlbumList_ + n * 4 || offPool_ != offArtistList_ + na * 4)
    return false;
  nTracks_ = n;
  nAlbums_ = na;
  nArtists_ = nr;
  return true;
}

bool IndexReader::readString(uint32_t off, char* dst, size_t cap) {
  if (!cap) return false;
  dst[0] = 0;
  if (off >= poolSize_) return false;
  size_t len = 0;
  uint8_t chunk[48];
  uint32_t pos = off;
  while (pos < poolSize_) {
    uint32_t want = poolSize_ - pos;
    if (want > sizeof(chunk)) want = sizeof(chunk);
    if (!rd(offPool_ + static_cast<uint64_t>(pos), chunk, want)) return false;
    for (uint32_t i = 0; i < want; i++) {
      if (chunk[i] == 0) {
        dst[len] = 0;
        return true;
      }
      if (len + 1 < cap) dst[len++] = static_cast<char>(chunk[i]);
    }
    pos += want;
  }
  dst[len] = 0;
  return true;
}

uint32_t IndexReader::trackIdAt(uint32_t pos) {
  if (pos >= nTracks_) return kIndexNone;
  return u32At(offSongs_ + static_cast<uint64_t>(pos) * 4);
}

bool IndexReader::getTrack(uint32_t pos, IndexTrack& out) {
  const uint32_t id = trackIdAt(pos);
  return id != kIndexNone && getTrackById(id, out);
}

bool IndexReader::getTrackById(uint32_t id, IndexTrack& out) {
  if (id >= nTracks_) return false;
  uint8_t b[kTrackRec];
  if (!rd(offTracks_ + static_cast<uint64_t>(id) * kTrackRec, b, kTrackRec)) return false;
  // path = directory + "/" + file name
  char name[sizeof(out.path)];
  readString(get32(b + 0), out.path, sizeof(out.path));
  readString(get32(b + 4), name, sizeof(name));
  const size_t dl = std::strlen(out.path);
  if (dl + 1 + std::strlen(name) < sizeof(out.path)) {
    out.path[dl] = '/';
    std::strcpy(out.path + dl + 1, name);
  }
  readString(get32(b + 8), out.title, sizeof(out.title));
  readString(get32(b + 12), out.artist, sizeof(out.artist));
  readString(get32(b + 16), out.albumArtist, sizeof(out.albumArtist));
  readString(get32(b + 20), out.album, sizeof(out.album));
  out.albumIdx = get32(b + 24);
  out.artistIdx = get32(b + 28);
  out.durationMs = get32(b + 32);
  out.coverOffset = static_cast<uint64_t>(get32(b + 36)) | (static_cast<uint64_t>(get32(b + 40)) << 32);
  out.coverLength = get32(b + 44);
  out.fileSize = get32(b + 48);
  out.mtime = get32(b + 52);
  out.trackNo = static_cast<uint16_t>(get16(b + 56));
  out.trackTotal = static_cast<uint16_t>(get16(b + 58));
  out.discNo = static_cast<uint16_t>(get16(b + 60));
  out.year = static_cast<uint16_t>(get16(b + 62));
  out.format = static_cast<Format>(b[64]);
  out.coverType = static_cast<CoverType>(b[65]);
  return true;
}

bool IndexReader::getAlbum(uint32_t i, IndexAlbum& out) {
  if (i >= nAlbums_) return false;
  uint8_t b[kAlbumRec];
  if (!rd(offAlbums_ + static_cast<uint64_t>(i) * kAlbumRec, b, kAlbumRec)) return false;
  readString(get32(b + 0), out.name, sizeof(out.name));
  readString(get32(b + 4), out.artist, sizeof(out.artist));
  out.trackCount = get32(b + 8);
  out.firstTrack = get32(b + 16);
  out.coverTrack = get32(b + 20);
  out.artistIdx = get32(b + 24);
  out.year = static_cast<uint16_t>(get16(b + 28));
  return true;
}

bool IndexReader::getArtist(uint32_t i, IndexArtist& out) {
  if (i >= nArtists_) return false;
  uint8_t b[kArtistRec];
  if (!rd(offArtists_ + static_cast<uint64_t>(i) * kArtistRec, b, kArtistRec)) return false;
  readString(get32(b + 0), out.name, sizeof(out.name));
  out.albumCount = get32(b + 4);
  out.trackCount = get32(b + 8);
  return true;
}

int IndexReader::albumTracks(uint32_t albumIdx, uint32_t* outIds, int max, uint32_t skip) {
  if (albumIdx >= nAlbums_ || max <= 0) return 0;
  uint8_t b[kAlbumRec];
  if (!rd(offAlbums_ + static_cast<uint64_t>(albumIdx) * kAlbumRec, b, kAlbumRec)) return 0;
  const uint32_t count = get32(b + 8), start = get32(b + 12);
  if (skip >= count) return 0;
  uint32_t n = count - skip;
  if (n > static_cast<uint32_t>(max)) n = static_cast<uint32_t>(max);
  uint8_t tmp[64];
  uint32_t done = 0;
  while (done < n) {
    uint32_t c = n - done;
    if (c > sizeof(tmp) / 4) c = sizeof(tmp) / 4;
    if (!rd(offAlbumList_ + static_cast<uint64_t>(start + skip + done) * 4, tmp, c * 4)) break;
    for (uint32_t i = 0; i < c; i++) outIds[done + i] = get32(tmp + i * 4);
    done += c;
  }
  return static_cast<int>(done);
}

int IndexReader::artistAlbums(uint32_t artistIdx, uint32_t* out, int max, uint32_t skip) {
  if (artistIdx >= nArtists_ || max <= 0) return 0;
  uint8_t b[kArtistRec];
  if (!rd(offArtists_ + static_cast<uint64_t>(artistIdx) * kArtistRec, b, kArtistRec)) return 0;
  const uint32_t count = get32(b + 4), start = get32(b + 12);
  if (skip >= count) return 0;
  uint32_t n = count - skip;
  if (n > static_cast<uint32_t>(max)) n = static_cast<uint32_t>(max);
  uint8_t tmp[64];
  uint32_t done = 0;
  while (done < n) {
    uint32_t c = n - done;
    if (c > sizeof(tmp) / 4) c = sizeof(tmp) / 4;
    if (!rd(offArtistList_ + static_cast<uint64_t>(start + skip + done) * 4, tmp, c * 4)) break;
    for (uint32_t i = 0; i < c; i++) out[done + i] = get32(tmp + i * 4);
    done += c;
  }
  return static_cast<int>(done);
}

int64_t IndexReader::findTrackByPath(const char* path) {
  const char* slash = path ? std::strrchr(path, '/') : nullptr;
  if (!slash || std::strlen(path) >= sizeof(IndexTrack::path)) return -1;
  char qdir[sizeof(IndexTrack::path)];
  const size_t dl = static_cast<size_t>(slash - path);
  std::memcpy(qdir, path, dl);
  qdir[dl] = 0;
  const char* qname = slash + 1;
  int64_t lo = 0, hi = static_cast<int64_t>(nTracks_) - 1;
  char dir[sizeof(IndexTrack::path)], name[sizeof(IndexTrack::path)];
  while (lo <= hi) {
    const int64_t mid = (lo + hi) / 2;
    uint8_t b[8];
    if (!rd(offTracks_ + static_cast<uint64_t>(mid) * kTrackRec, b, 8)) return -1;
    if (!readString(get32(b), dir, sizeof(dir)) || !readString(get32(b + 4), name, sizeof(name))) return -1;
    int c = std::strcmp(dir, qdir);
    if (c == 0) c = std::strcmp(name, qname);
    if (c == 0) return mid;
    if (c < 0)
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  return -1;
}

bool IndexReader::trackUnchanged(uint32_t id, uint32_t fileSize, uint32_t mtime) {
  if (id >= nTracks_) return false;
  uint8_t b[8];
  if (!rd(offTracks_ + static_cast<uint64_t>(id) * kTrackRec + 48, b, 8)) return false;
  return get32(b) == fileSize && get32(b + 4) == mtime;
}

}  // namespace audio
