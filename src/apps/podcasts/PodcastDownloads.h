#pragma once

// The Podcasts app's Downloading group (6i): the one list (DownloadList.h) for the app and its Wi-Fi sessions, kept on
// the card so it outlives leaving the app and a restart, and handed to a session's own queue (net::downloads()) when
// one starts.
//
// On the card: /podcasts/downloads.bin (DownloadList.h Saved: show folder names, episode ids and states; no feed or
// episode address, nothing private), written through a .tmp copy and a rename, removed when the group is empty. The
// file browser leaves it out (lib/FsHelpers/CrossFadeFiles.h); it holds no secret, so it is not one of the web's
// protected files (src/network/ProtectedPaths.h). PodcastLibrary::load() reads folders only and passes it by.
//
// Main task, except list() for the screen's reads (render task, the render lock held); every change is made with
// the render lock held, so a frame never sees half of one.

#include <cstdint>

#include "DownloadList.h"
#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

namespace apps::podcasts::downloads {

constexpr const char* kFile = "/podcasts/downloads.bin";

// Read from the card the first time (once per start-up): whatever a session was doing when the device went down is
// paused (DownloadList afterStartUp(); 7a-20: nothing goes on by itself, it waits for Download now).
void load();
// After the index is (re)built: entries whose episode has left it, or that are on the card already, are dropped.
void reconcile();
dl::List& list();
// After every change.
void save();
// Counts the changes (save() calls): the screen rebuilds its rows when it has moved on.
uint32_t version();

// A session is about to start: every entry is queued, the session's own queue holds the same, oldest first. False:
// there is nothing to download.
bool fillSession();
// A tap while a session runs: the session's queue follows the list.
void sessionAdd(const char* folder, uint32_t id);
void sessionRemove(const char* folder, uint32_t id);

// The X on the episode that is coming in: its part is deleted once the transfer has stopped (takeCancelled(), from
// the download job).
void cancelRunning(const char* folder, uint32_t id);
bool takeCancelled(const char* folder, uint32_t id);

// A play asked for while a session ran ("audio wins"): the episode plays when the session is over, after its
// restart (kept in RTC memory) or at once when there was none.
void keepPlayForReturn(const char* folder, uint32_t id);
bool takePlayForReturn(net::DownloadRef& out);

}  // namespace apps::podcasts::downloads

#endif  // CROSSFADE_AUDIO
