#pragma once

// 7a-17: Audiobooks' downloads from LibriVox (mock-up "Audiobooks & Find" frames 5b-5f, 6a-6d). The app's one queue
// (DownloadQueue.h), kept on the card so it outlives leaving the app and a restart, and the work that brings the
// books in on the radio's Wi-Fi beside the earbuds (radio/CardDownload.h): one book at a time, its chapters in order,
// each into "<file>.part" and put in place when whole, so the book is in the Audiobooks list (and plays) once its
// first chapter is on the card.
// 7a-18: the work runs on the download task (radio/BackgroundTask.h), whatever screen is open, and goes on when the
// app is left; the app's pages read how it stands on their ticks. Pausing the audio starts what waited for it without
// opening anything; a play stops it at the next piece (its part kept) and what was coming in waits for the audio.
//
// On the card:
//   /audiobooks/<Author> - <Title>/chapters.tsv   the book's chapter list with each chapter's address
//                                                  (audio/BookChapterList.h), written before the first file
//   /audiobooks/<Author> - <Title>/cover.jpg      the page's cover (archive.org's 180 x 180 tile)
//   /audiobooks/<Author> - <Title>/07 - <title>.mp3  the chapters (".part" and ".part.len" while one comes in)
//   /.crosspoint/apps/audiobooks/downloads.bin     the queue (DownloadQueue.h Saved: LibriVox numbers, folder names,
//                                                  titles, counts and states; no address, nothing private)
//
// The queue is changed under the render lock (by the main task or the download task), so a frame never sees half of
// a change; queue() is read by the screens under it. Nothing here holds internal RAM: the queue and the work's state
// are in PSRAM.

#include "audio/AudioConfig.h"

#if CROSSFADE_AUDIO

#include <cstddef>
#include <cstdint>

#include "DownloadQueue.h"
#include "LibriVox.h"

namespace apps::audiobooks::downloads {

// Read from the card the first time (once per start-up): whatever a run was doing when the device went down is
// paused (Queue::interrupted(); 7a-20: nothing goes on by itself, each book waits for Download now).
void load();
dlq::Queue& queue();
// After every change.
void save();
// Counts the changes: the screens redraw when it has moved on.
uint32_t version();
// The chapter coming in now: how far it is (0..1000), for the bars.
int chapterPermille();

// Download on a book's page: its folder (/audiobooks/<Author> - <Title>, or the one it was begun in before), its
// chapter list and its cover (pageCover, the page's picture on the card, copied; "" none) on the card, then the book
// in the queue. folder: the folder's name under /audiobooks.
enum class Added : uint8_t { Starts, Waits, Already, Full, CardError, NotOffered };
Added add(const librivox::Book& book, const char* pageCover, bool audioPlaying, char* folder, size_t cap);

// What the audiobooks take on the card and what is free on it, as kept (7a-20: counted once per start-up on the
// download task, never on the main loop; the chapters that come are taken off it). False: not known yet (the count is
// asked for when ask, which only the main task's ticks do; version() moves on when it is in).
bool cardFigures(uint64_t& books, uint64_t& free, bool ask = false);
// A book was deleted: the figures are counted again when next asked for.
void figuresChanged();

// --- The work on the download task (7a-18), main task ---
// The books queued come in now, in the background.
void start();
// The download task is on the queue (joining, a chapter, between two).
bool running();
// The X on the book coming in, or that book deleted: it stops at its next piece (its chapter's part goes).
void stopRunning();
// Pause downloads: every book stops where it is (the one coming in at its next piece).
void pauseAll();
// 7a-20: Download now, or a paused book's page: every book is queued (one marked Running with no run too) and the
// queue goes on; always logged, with why ("Download now", "the book's page"). Returns how many are queued.
int startAll(const char* why);
// A book deleted while it came in: its files go once the download task has let go of it. deleting(): it waits for
// that (its row is not made again meanwhile).
void deleteWhenLetGo(const char* bookPath);
bool deleting(const char* bookPath);
// A chapter came, or a book's download ended, in a folder under /audiobooks: each such change counts. changeSeq() is
// the count now; changeAt(seq) the folder of change seq (false: too old, or not there yet).
uint32_t changeSeq();
bool changeAt(uint32_t seq, char* folder, size_t cap);
// The book coming in: its time left at the speed measured (radio/DownloadRules.h), and whether it is known yet.
bool timeLeft(uint32_t& seconds);

}  // namespace apps::audiobooks::downloads

#endif  // CROSSFADE_AUDIO
