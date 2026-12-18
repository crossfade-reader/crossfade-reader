#pragma once

#include "audio/AudioConfig.h"

// 6t-1, development builds (CF_TEST_TOOLS) only: where internal RAM goes. Print-only; nothing is moved or kept
// beyond the census's own lists in PSRAM.
//   step(): one [MEMSTEP] line of internal RAM after a start-up step (setup() in main.cpp).
//   print(): CMD:MEMMAP. Every task (its stack: where, how big, how much never used), every internal RAM block of
//            1 KB or more (largest first, task stacks and task records named) and a count of the smaller ones;
//            from the second call on, the blocks that appeared and went since the previous call. Main task.
namespace memcensus {

//   brief(): 7a-20, a few [MEMMAP] lines: free and largest, the five largest free blocks with their addresses, and
//            the used blocks of 1 KB or more in address order (named when the task list knows them). Main task.
#if CF_TEST_TOOLS && !defined(SIMULATOR)
void step(const char* name);
void print();
void brief(const char* when);
#else
inline void step(const char*) {}
inline void print() {}
inline void brief(const char*) {}
#endif

}  // namespace memcensus
