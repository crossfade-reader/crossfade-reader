#include "MemCensus.h"

#if CF_TEST_TOOLS && !defined(SIMULATOR)

#include <Arduino.h>
#include <Logging.h>
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <cstdarg>
#include <cstring>

namespace memcensus {
namespace {

struct Block {
  uint32_t addr;
  uint32_t size;
};

struct TaskRow {
  char name[configMAX_TASK_NAME_LEN + 1];
  uint32_t stackBase;
  uint32_t record;  // the task's handle: its record (TCB)
  uint32_t stackSize;  // 0: not found in a heap (a static stack)
  uint32_t neverUsed;
  int core;
  unsigned prio;
};

constexpr size_t kMaxBlocks = 3000;
constexpr size_t kMaxTasks = 48;
constexpr uint32_t kBigBlock = 1024;
constexpr uint32_t kDiffShown = 256;
constexpr int kMaxDiffLines = 40;

// The census's own lists, PSRAM, made at the first call and kept (about 70 KB).
Block* g_now = nullptr;
Block* g_prev = nullptr;
Block* g_diff = nullptr;
TaskRow* g_tasks = nullptr;
TaskStatus_t* g_status = nullptr;
size_t g_nowCount = 0;
size_t g_prevCount = 0;
size_t g_taskCount = 0;
bool g_overflow = false;
uint32_t g_usedBytes = 0;
int g_calls = 0;
uint32_t g_stepFree = 0;

// One line, then a short pause: the serial port drops what does not leave within 1 ms (main.cpp setTxTimeoutMs).
void out(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void out(const char* fmt, ...) {
  char buf[200];
  va_list args;
  va_start(args, fmt);
  vsnprintf(buf, sizeof(buf), fmt, args);
  va_end(args);
  logSerial.printf("[MEMMAP] %s\n", buf);
  delay(3);
}

// Heap walks run with the heap locked: these only write into the lists made beforehand.
bool collectUsed(walker_heap_into_t, walker_block_info_t b, void*) {
  if (!b.used) return true;
  g_usedBytes += b.size;
  if (g_nowCount < kMaxBlocks)
    g_now[g_nowCount++] = {static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.ptr)), static_cast<uint32_t>(b.size)};
  else
    g_overflow = true;
  return true;
}
bool sizeStacks(walker_heap_into_t, walker_block_info_t b, void*) {
  if (!b.used) return true;
  const uint32_t start = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.ptr));
  for (size_t i = 0; i < g_taskCount; i++) {
    TaskRow& t = g_tasks[i];
    if (t.stackSize == 0 && t.stackBase >= start && t.stackBase < start + b.size) t.stackSize = b.size;
  }
  return true;
}

bool makeLists() {
  if (g_now) return true;
  g_now = static_cast<Block*>(heap_caps_malloc(kMaxBlocks * sizeof(Block), MALLOC_CAP_SPIRAM));
  g_prev = static_cast<Block*>(heap_caps_malloc(kMaxBlocks * sizeof(Block), MALLOC_CAP_SPIRAM));
  g_diff = static_cast<Block*>(heap_caps_malloc(kMaxBlocks * sizeof(Block), MALLOC_CAP_SPIRAM));
  g_tasks = static_cast<TaskRow*>(heap_caps_malloc(kMaxTasks * sizeof(TaskRow), MALLOC_CAP_SPIRAM));
  g_status = static_cast<TaskStatus_t*>(heap_caps_malloc(kMaxTasks * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM));
  if (g_now && g_prev && g_diff && g_tasks && g_status) return true;
  out("no PSRAM for the census's lists");
  heap_caps_free(g_now);
  heap_caps_free(g_prev);
  heap_caps_free(g_diff);
  heap_caps_free(g_tasks);
  heap_caps_free(g_status);
  g_now = g_prev = g_diff = nullptr;
  g_tasks = nullptr;
  g_status = nullptr;
  return false;
}

void readTasks() {
  const UBaseType_t n = uxTaskGetSystemState(g_status, kMaxTasks, nullptr);
  g_taskCount = 0;
  for (UBaseType_t i = 0; i < n && g_taskCount < kMaxTasks; i++) {
    const TaskStatus_t& s = g_status[i];
    TaskRow& t = g_tasks[g_taskCount++];
    snprintf(t.name, sizeof(t.name), "%s", s.pcTaskName ? s.pcTaskName : "?");
    t.stackBase = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(s.pxStackBase));
    t.record = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(s.xHandle));
    t.stackSize = 0;
    t.neverUsed = s.usStackHighWaterMark;  // bytes on this port (StackType_t is uint8_t)
    t.core = s.xCoreID == tskNO_AFFINITY ? -1 : static_cast<int>(s.xCoreID);
    t.prio = s.uxBasePriority;
  }
}

// What a block of internal RAM is, when the task list knows.
const char* label(const Block& b, char* buf, size_t len) {
  for (size_t i = 0; i < g_taskCount; i++) {
    const TaskRow& t = g_tasks[i];
    if (t.stackBase >= b.addr && t.stackBase < b.addr + b.size) {
      snprintf(buf, len, "stack of %s", t.name);
      return buf;
    }
    if (t.record >= b.addr && t.record < b.addr + b.size) {
      snprintf(buf, len, "task record of %s", t.name);
      return buf;
    }
  }
  return "";
}

bool byAddr(const Block& a, const Block& b) { return a.addr < b.addr || (a.addr == b.addr && a.size < b.size); }
bool bySizeDown(const Block& a, const Block& b) { return a.size > b.size; }

// The blocks in one list and not in the other (both sorted by address), into g_diff; their total in bytes.
size_t onlyIn(const Block* a, size_t na, const Block* b, size_t nb, uint32_t& bytes) {
  size_t i = 0, j = 0, k = 0;
  bytes = 0;
  while (i < na) {
    while (j < nb && byAddr(b[j], a[i])) j++;
    const bool same = j < nb && b[j].addr == a[i].addr && b[j].size == a[i].size;
    if (!same) {
      g_diff[k++] = a[i];
      bytes += a[i].size;
    }
    i++;
  }
  return k;
}

void printDiff(const char* sign, const char* what, size_t count, uint32_t bytes) {
  out("%s %u blocks, %lu bytes", what, (unsigned)count, (unsigned long)bytes);
  std::sort(g_diff, g_diff + count, bySizeDown);
  char buf[48];
  int shown = 0;
  uint32_t smallBytes = 0;
  size_t smallCount = 0;
  for (size_t i = 0; i < count; i++) {
    if (g_diff[i].size < kDiffShown || shown >= kMaxDiffLines) {
      smallBytes += g_diff[i].size;
      smallCount++;
      continue;
    }
    out("  %s %6lu  0x%08lx  %s", sign, (unsigned long)g_diff[i].size, (unsigned long)g_diff[i].addr,
        label(g_diff[i], buf, sizeof(buf)));
    shown++;
  }
  if (smallCount) out("  %s and %u smaller ones, %lu bytes", sign, (unsigned)smallCount, (unsigned long)smallBytes);
}

}  // namespace

void step(const char* name) {
  const uint32_t freeNow = static_cast<uint32_t>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  logSerial.printf("[MEMSTEP] %lu ms %s: internal RAM free %lu (%+ld since the last step), largest %lu | PSRAM free %lu\n",
                   static_cast<unsigned long>(millis()), name, static_cast<unsigned long>(freeNow),
                   g_stepFree ? static_cast<long>(freeNow) - static_cast<long>(g_stepFree) : 0L,
                   static_cast<unsigned long>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)),
                   static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
  g_stepFree = freeNow;
}

// 7a-20: the compact census, a few lines: the largest free blocks (where they are: the earbuds' stream needs an 8 KB
// one) and the used blocks of 1 KB or more, named where the task list knows them.
namespace {
constexpr int kFreeShown = 5;
Block g_free[kFreeShown];
bool collectFree(walker_heap_into_t, walker_block_info_t b, void*) {
  if (b.used) return true;
  const Block f{static_cast<uint32_t>(reinterpret_cast<uintptr_t>(b.ptr)), static_cast<uint32_t>(b.size)};
  for (int i = 0; i < kFreeShown; i++) {
    if (f.size <= g_free[i].size) continue;
    for (int k = kFreeShown - 1; k > i; k--) g_free[k] = g_free[k - 1];
    g_free[i] = f;
    break;
  }
  return true;
}
}  // namespace

void brief(const char* when) {
  if (!makeLists()) return;
  readTasks();
  g_nowCount = 0;
  g_usedBytes = 0;
  g_overflow = false;
  for (Block& f : g_free) f = Block{0, 0};
  heap_caps_walk(MALLOC_CAP_INTERNAL, collectUsed, nullptr);
  heap_caps_walk(MALLOC_CAP_INTERNAL, collectFree, nullptr);
  out("brief at %lu s, %s: internal RAM free %u, largest %u, lowest ever %u; %u blocks used",
      static_cast<unsigned long>(millis() / 1000), when, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL), (unsigned)g_nowCount);
  char line[200];
  int w = snprintf(line, sizeof(line), "  free, largest first:");
  for (const Block& f : g_free) {
    if (f.size == 0) break;
    w += snprintf(line + w, w < static_cast<int>(sizeof(line)) ? sizeof(line) - w : 0, " %lu@%05lx",
                  (unsigned long)f.size, (unsigned long)(f.addr & 0xFFFFF));
  }
  out("%s", line);
  // The used blocks of 1 KB or more, in address order: what sits between the free ones.
  std::sort(g_now, g_now + g_nowCount, byAddr);
  w = snprintf(line, sizeof(line), "  used >= 1 KB:");
  char name[48];
  for (size_t i = 0; i < g_nowCount; i++) {
    const Block& b = g_now[i];
    if (b.size < kBigBlock) continue;
    const char* l = label(b, name, sizeof(name));
    const char* shortName = strncmp(l, "stack of ", 9) == 0 ? l + 9 : l[0] ? l : "?";
    char item[64];
    const int n = snprintf(item, sizeof(item), " %s %lu@%05lx", shortName, (unsigned long)b.size,
                           (unsigned long)(b.addr & 0xFFFFF));
    if (w + n >= static_cast<int>(sizeof(line))) {
      out("%s", line);
      w = snprintf(line, sizeof(line), "   ");
    }
    memcpy(line + w, item, static_cast<size_t>(n) + 1);
    w += n;
  }
  out("%s", line);
}

void print() {
  if (!makeLists()) return;
  g_calls++;
  readTasks();
  g_nowCount = 0;
  g_usedBytes = 0;
  g_overflow = false;
  heap_caps_walk(MALLOC_CAP_INTERNAL, collectUsed, nullptr);
  heap_caps_walk(MALLOC_CAP_SPIRAM, sizeStacks, nullptr);
  heap_caps_walk(MALLOC_CAP_INTERNAL, sizeStacks, nullptr);
  std::sort(g_now, g_now + g_nowCount, byAddr);

  out("census #%d at %lu s | internal RAM: %lu bytes used in %u blocks%s; free %u, largest free %u, lowest ever %u",
      g_calls, static_cast<unsigned long>(millis() / 1000), (unsigned long)g_usedBytes, (unsigned)g_nowCount,
      g_overflow ? " (list full: more not listed)" : "", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
      (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));

  out("tasks (%u): name / core / priority / stack in / stack size / never used", (unsigned)g_taskCount);
  uint32_t internalStacks = 0;
  for (size_t i = 0; i < g_taskCount; i++) {
    const TaskRow& t = g_tasks[i];
    const void* base = reinterpret_cast<const void*>(static_cast<uintptr_t>(t.stackBase));
    const bool psram = esp_ptr_external_ram(base);
    if (!psram && t.stackSize) internalStacks += t.stackSize;
    out("  %-16s %2d %2u  %-8s %6lu %6lu", t.name, t.core, t.prio, psram ? "PSRAM" : "internal",
        (unsigned long)t.stackSize, (unsigned long)t.neverUsed);
  }
  out("task stacks in internal RAM: %lu bytes (a size of 0: a stack that is not in a heap)", (unsigned long)internalStacks);

  // Largest first, for the listing; the address order comes back for the comparison below.
  std::sort(g_now, g_now + g_nowCount, bySizeDown);
  out("internal RAM blocks of %lu bytes or more, largest first: size / address / what", (unsigned long)kBigBlock);
  uint32_t smallBytes = 0;
  size_t smallCount = 0, under64 = 0, under256 = 0;
  char buf[48];
  for (size_t i = 0; i < g_nowCount; i++) {
    const Block& b = g_now[i];
    if (b.size >= kBigBlock) {
      out("  %6lu  0x%08lx  %s", (unsigned long)b.size, (unsigned long)b.addr, label(b, buf, sizeof(buf)));
      continue;
    }
    smallBytes += b.size;
    smallCount++;
    if (b.size < 64) under64++;
    else if (b.size < 256) under256++;
  }
  out("smaller blocks: %u, %lu bytes (under 64 B: %u, 64-255 B: %u, 256-1023 B: %u)", (unsigned)smallCount,
      (unsigned long)smallBytes, (unsigned)under64, (unsigned)under256, (unsigned)(smallCount - under64 - under256));
  std::sort(g_now, g_now + g_nowCount, byAddr);

  if (g_calls > 1) {
    out("since census #%d:", g_calls - 1);
    uint32_t bytes = 0;
    size_t count = onlyIn(g_now, g_nowCount, g_prev, g_prevCount, bytes);
    printDiff("+", "appeared:", count, bytes);
    count = onlyIn(g_prev, g_prevCount, g_now, g_nowCount, bytes);
    printDiff("-", "went:", count, bytes);
  }
  std::swap(g_now, g_prev);
  g_prevCount = g_nowCount;
  out("end of census #%d", g_calls);
}

}  // namespace memcensus

#endif
