#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <Arduino.h>
#include <HalStorage.h>

#include <cstdio>
#include <cstring>

#include "PodcastDownloads.h"
#include "audio/AudioLog.h"
#include "audio/PodcastLibrary.h"
#include "network/NetSession.h"

namespace apps::podcasts::downloads {

namespace {

dl::List g_list;
bool g_loaded = false;
uint32_t g_version = 0;
// The episode whose X was tapped while it came in.
net::DownloadRef g_cancelled{};
bool g_cancelPending = false;

// A play asked for during a session, kept across the session's restart (RTC memory is not cleared by a restart;
// anything at all after a power-on: the mark and the sum are checked).
constexpr uint32_t kPlayMark = 0x50504C59u;  // "PPLY"
struct PlayAfter {
  uint32_t mark;
  net::DownloadRef ref;
  uint32_t sum;
};
RTC_NOINIT_ATTR PlayAfter g_playAfter;

uint32_t playSum(const PlayAfter& p) {
  uint32_t h = 2166136261u;
  const auto* b = reinterpret_cast<const uint8_t*>(&p.ref);
  for (size_t i = 0; i < sizeof(p.ref); i++) {
    h ^= b[i];
    h *= 16777619u;
  }
  return h ^ p.mark;
}

void logList(const char* why) {
  int running = 0, queued = 0, waiting = 0, paused = 0;
  for (int i = 0; i < g_list.count(); i++) {
    switch (g_list.stateAt(i)) {
      case dl::State::Running:
        running++;
        break;
      case dl::State::Queued:
        queued++;
        break;
      case dl::State::Waiting:
        waiting++;
        break;
      case dl::State::Paused:
        paused++;
        break;
    }
  }
  audio::log::line("podcasts: download list %s: %d (running %d, queued %d, waiting %d, paused %d)", why, g_list.count(),
                   running, queued, waiting, paused);
}

}  // namespace

dl::List& list() { return g_list; }

void load() {
  if (g_loaded) return;
  g_loaded = true;
  dl::List::Saved saved;
  HalFile f = Storage.open(kFile, O_RDONLY);
  if (!f) {
    // A save that lost power before its rename left the finished copy as .tmp.
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s.tmp", kFile);
    f = Storage.open(tmp, O_RDONLY);
  }
  if (!f) return;  // nothing waits: the usual case
  const int got = f.read(&saved, sizeof(saved));
  f.close();
  if (got != static_cast<int>(sizeof(saved)) || !g_list.restore(saved)) {
    audio::log::line("podcasts: download list on the card is not readable: started empty");
    g_list.clear();
    return;
  }
  g_list.afterStartUp();
  logList("read (paused until Download now)");
}

uint32_t version() { return g_version; }

void save() {
  g_version++;
  char tmp[64];
  snprintf(tmp, sizeof(tmp), "%s.tmp", kFile);
  if (g_list.empty()) {
    if (Storage.exists(kFile)) Storage.remove(kFile);
    if (Storage.exists(tmp)) Storage.remove(tmp);
    return;
  }
  dl::List::Saved saved;
  g_list.save(saved);
  Storage.mkdir(audio::podcast::kDir);
  HalFile f = Storage.open(tmp, O_WRONLY | O_CREAT | O_TRUNC);
  if (!f) {
    audio::log::line("podcasts: download list: cannot write %s", tmp);
    return;
  }
  const size_t wrote = f.write(reinterpret_cast<const uint8_t*>(&saved), sizeof(saved));
  f.flush();
  f.close();
  if (wrote != sizeof(saved)) {
    Storage.remove(tmp);
    audio::log::line("podcasts: download list: short write");
    return;
  }
  // FAT rename does not replace an existing file.
  if (Storage.exists(kFile)) Storage.remove(kFile);
  if (!Storage.rename(tmp, kFile)) audio::log::line("podcasts: download list: cannot rename");
}

void reconcile() {
  const audio::podcast::Library& lib = audio::podcast::Library::get();
  if (!lib.loaded()) return;
  bool changed = false;
  for (int i = g_list.count() - 1; i >= 0; i--) {
    const net::DownloadRef ref = g_list.at(i).ref;
    int row = -1;
    for (int s = 0; s < lib.showCount(); s++) {
      if (strcmp(lib.show(s).folder, ref.folder) == 0) row = lib.findRow(static_cast<uint16_t>(s), ref.id);
    }
    if (row >= 0 && !lib.row(row).downloaded()) continue;
    g_list.drop(ref.folder, ref.id);
    changed = true;
  }
  if (changed) {
    save();
    logList("checked against the index");
  }
}

bool fillSession() {
  g_list.startAll();
  net::DownloadQueue& q = net::downloads();
  q.clear();
  for (int i = 0; i < g_list.count(); i++) q.tap(g_list.at(i).ref.folder, g_list.at(i).ref.id, false);
  save();
  logList("to the session");
  return !g_list.empty();
}

void sessionAdd(const char* folder, const uint32_t id) {
  if (net::downloads().tap(folder, id, false) == net::DownloadQueue::Tap::Starts) {
    net::request(net::kJobDownloads, net::Trigger::User);  // taken by the session that is running
  }
}

void sessionRemove(const char* folder, const uint32_t id) { net::downloads().remove(folder, id); }

void cancelRunning(const char* folder, const uint32_t id) {
  snprintf(g_cancelled.folder, sizeof(g_cancelled.folder), "%s", folder ? folder : "");
  g_cancelled.id = id;
  g_cancelPending = true;
}

bool takeCancelled(const char* folder, const uint32_t id) {
  if (!g_cancelPending || !net::sameDownload(g_cancelled, folder, id)) return false;
  g_cancelPending = false;
  return true;
}

void keepPlayForReturn(const char* folder, const uint32_t id) {
  memset(&g_playAfter, 0, sizeof(g_playAfter));
  snprintf(g_playAfter.ref.folder, sizeof(g_playAfter.ref.folder), "%s", folder ? folder : "");
  g_playAfter.ref.id = id;
  g_playAfter.mark = kPlayMark;
  g_playAfter.sum = playSum(g_playAfter);
}

bool takePlayForReturn(net::DownloadRef& out) {
  const bool ok = g_playAfter.mark == kPlayMark && g_playAfter.sum == playSum(g_playAfter) &&
                  memchr(g_playAfter.ref.folder, '\0', sizeof(g_playAfter.ref.folder)) != nullptr;
  if (ok) out = g_playAfter.ref;
  g_playAfter.mark = 0;
  return ok;
}

}  // namespace apps::podcasts::downloads

#endif  // CROSSFADE_AUDIO
