#pragma once

#include <cstdint>

// 7a-18: downloads in the background. Audiobooks' downloads and Podcasts' downloads and Update ran inside a screen
// opened over their app, on the main task: taps and the wheel were dead during a Wi-Fi join (16 s) and sluggish
// after, pausing an audiobook made the queue take over the screen, and leaving the app paused it. Now they run on a
// task of their own (its stack in PSRAM, as the radio's reader task's), whatever screen is open: the main loop never
// waits for a join, a handshake or a transfer, no screen is taken over, and the pages that show a download read how
// it stands on their own ticks.
//
// Who may touch what:
//   - The radio's network (Wi-Fi's sockets, its one secure connection) is taken under the radio's lease
//     (RadioDevice.cpp): the main task (Find, the station list, the console) and this task each hold it in turn. A
//     main-task request that wants it while a download holds it gets it at the download's next piece (the download
//     goes on from its part afterwards).
//   - Wi-Fi is turned on and off on the main task only (it reads the PHY's calibration from flash, which a task with a
//     PSRAM stack must not): a download that finds it off asks the main loop to join, step by step, and waits.
//   - The card: every HalStorage call holds the card's own mutex (lib/hal/HalStorage.cpp), so two tasks never meet
//     inside the file system; each file is written by one task at a time (a download's own file, its queue's file under
//     the render lock).
//   - The queues and what the screens draw from them: changed under the render lock, by either task, as before.
//     The podcast index is changed on the main task only (onMain()): its pages read it outside any lock.
//   - Never wait for the main task while holding the radio's lease or the render lock: the main task may be waiting
//     for either.
//
// Sleep (main.cpp enterDeepSleep() and the quiet restarts call background::shutdown()): the download in progress
// stops at its next piece, its part kept, and its queue is saved paused (7a-20: until Download now). On USB power a
// running download keeps the reader awake; on battery the reader sleeps as it always does.
//
// Builds without the radio's network code (radio::card::available() false) never start the task.
namespace radio::bg {

struct Job {
  const char* name = "";
  // The download task: the job's work, when it has some; it returns once that is done or stopped.
  void (*run)() = nullptr;
  // Main task, every pass of its loop (outside the render lock): the job's rules (the audio paused, a chapter came).
  void (*tick)() = nullptr;
  // Main task: deep sleep or a restart is near; the task has stopped (or did not in time): the job saves what goes on
  // at wake.
  void (*sleeping)() = nullptr;
  // True while the job works (joining, a transfer, between two files of one run). Any task.
  bool (*busy)() = nullptr;
};

// At start-up (before the main loop). False: no room.
bool add(const Job& job);
// Main task: every job's run() is called on the task (made the first time) now, one after the other, again while any
// of them was started meanwhile.
void start();
// Any job works now.
bool busy();
// Main task: the card is about to be handed to a computer (USB drive): whatever runs stops at its next piece and its
// files are closed first (up to 4 s); what it was doing is saved to go on at the next start (or when its app is next
// opened). Later start()s work as before.
void stopForCard();
// The calling task is the download task.
bool onTask();

// --- The download task's side ---
// Deep sleep or a restart is near: whatever runs stops at its next piece.
bool sleepAsked();
// Audio plays or a play was asked for (published by the main task every pass): downloads give way to it.
bool audioWanted();
// fn(ctx) on the main task at its next pass, then returns. On the main task itself it runs at once.
void onMain(void (*fn)(void* ctx), void* ctx);

}  // namespace radio::bg
