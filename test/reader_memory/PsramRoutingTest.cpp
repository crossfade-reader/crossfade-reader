// The routed build of lib/Memory/PsramAlloc.h and src/PsramNew.cpp, on the host: compiled with ESP_PLATFORM and
// BOARD_HAS_PSRAM as every reader is (PsramSwitch.h), against the stand-ins in esp_stubs/. Two pretend heaps: a small
// "internal" one (the C library's malloc, with an internal heap's figures) and a large "PSRAM" one
// (heap_caps_malloc with MALLOC_CAP_SPIRAM, which the test can take away or run down). The current task is each
// thread's own, or one the test names.
#include <PsramAlloc.h>
#include <esp_heap_caps.h>
#include <freertos/task.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#if defined(__APPLE__)
#include <malloc/malloc.h>
#else
#include <malloc.h>
#endif

static_assert(CROSSFADE_PSRAM_INDEXING == 1, "a build with ESP_PLATFORM and BOARD_HAS_PSRAM routes");
static_assert(psram::kRouted, "a build with ESP_PLATFORM and BOARD_HAS_PSRAM routes");

namespace {

// The pretend PSRAM. Its blocks come from malloc too, but are listed here with their size so the test can tell which
// heap a pointer came from. A fixed table: this bookkeeping runs inside operator new and must not allocate.
constexpr int kBlocks = 4096;
constexpr size_t kPsramTotal = 8 * 1024 * 1024;
struct PretendPsram {
  bool present = true;
  size_t room = kPsramTotal;         // left
  size_t largest = 4 * 1024 * 1024;  // the largest block it reports (never more than room)
  void* block[kBlocks] = {};
  size_t size[kBlocks] = {};
};
std::mutex g_lock;
PretendPsram g_psram;

// The small heap's figures (the C library's malloc is that heap).
constexpr size_t kInternalFree = 18 * 1024;
constexpr size_t kInternalLargest = 8 * 1024;
constexpr size_t kInternalMinimum = 15 * 1024;

int findBlock(const void* p) {  // with g_lock held
  if (!p) return -1;
  for (int i = 0; i < kBlocks; i++) {
    if (g_psram.block[i] == p) return i;
  }
  return -1;
}

// A block leaves the pretend PSRAM (freed, or moved by the C library's realloc).
void forget(const void* p) {
  std::lock_guard<std::mutex> lock(g_lock);
  const int i = findBlock(p);
  if (i < 0) return;
  g_psram.room += g_psram.size[i];
  g_psram.block[i] = nullptr;
  g_psram.size[i] = 0;
}
bool inPsram(const void* p) {
  std::lock_guard<std::mutex> lock(g_lock);
  return findBlock(p) >= 0;
}
// The firmware gives psram::alloc / grow blocks back with free().
void release(void* p) {
  forget(p);
  std::free(p);
}
size_t usableSize(void* p) {
#if defined(__APPLE__)
  return malloc_size(p);
#else
  return malloc_usable_size(p);
#endif
}

void configure(const bool present, const size_t room = kPsramTotal, const size_t largest = 4 * 1024 * 1024) {
  std::lock_guard<std::mutex> lock(g_lock);
  g_psram.present = present;
  g_psram.room = room;
  g_psram.largest = largest;
}

// The current task: each thread's own, unless the test names one.
thread_local char t_threadTask;
thread_local TaskHandle_t t_named = nullptr;
char g_namedTasks[psram::ScopeTable::kSlots + 1];
void nameTask(const int i) { t_named = i < 0 ? nullptr : reinterpret_cast<TaskHandle_t>(&g_namedTasks[i]); }

bool sameBytes(const void* p, const int value, const size_t n) {
  const auto* b = static_cast<const unsigned char*>(p);
  return std::all_of(b, b + n, [value](const unsigned char c) { return c == static_cast<unsigned char>(value); });
}

}  // namespace

// ESP-IDF's heap_caps over the two pretend heaps.
extern "C" {
void* heap_caps_malloc(const size_t bytes, const uint32_t caps) {
  if (!(caps & MALLOC_CAP_SPIRAM)) return std::malloc(bytes);
  std::lock_guard<std::mutex> lock(g_lock);
  if (!g_psram.present || bytes > g_psram.room) return nullptr;
  for (int i = 0; i < kBlocks; i++) {
    if (g_psram.block[i]) continue;
    void* p = std::malloc(bytes == 0 ? 1 : bytes);
    if (!p) return nullptr;
    g_psram.block[i] = p;
    g_psram.size[i] = bytes;
    g_psram.room -= bytes;
    return p;
  }
  return nullptr;  // the table is full: as if PSRAM were
}
// As ESP-IDF: a new block from a heap with these caps, the old one copied and freed; null leaves the old one alone.
void* heap_caps_realloc(void* ptr, const size_t bytes, const uint32_t caps) {
  if (!(caps & MALLOC_CAP_SPIRAM)) return std::realloc(ptr, bytes);
  if (bytes == 0) {
    release(ptr);
    return nullptr;
  }
  size_t old = 0;
  {
    std::lock_guard<std::mutex> lock(g_lock);
    const int i = findBlock(ptr);
    old = i >= 0 ? g_psram.size[i] : (ptr ? usableSize(ptr) : 0);
  }
  void* fresh = heap_caps_malloc(bytes, caps);
  if (!fresh) return nullptr;
  if (ptr) {
    std::memcpy(fresh, ptr, std::min(old, bytes));
    release(ptr);
  }
  return fresh;
}
size_t heap_caps_get_total_size(const uint32_t caps) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (caps & MALLOC_CAP_SPIRAM) return g_psram.present ? kPsramTotal : 0;
  return 320 * 1024;
}
size_t heap_caps_get_free_size(const uint32_t caps) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (caps & MALLOC_CAP_SPIRAM) return g_psram.present ? g_psram.room : 0;
  return kInternalFree;
}
size_t heap_caps_get_largest_free_block(const uint32_t caps) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (caps & MALLOC_CAP_SPIRAM) return g_psram.present ? std::min(g_psram.largest, g_psram.room) : 0;
  return kInternalLargest;
}
size_t heap_caps_get_minimum_free_size(const uint32_t caps) {
  std::lock_guard<std::mutex> lock(g_lock);
  if (caps & MALLOC_CAP_SPIRAM) return g_psram.present ? g_psram.room : 0;
  return kInternalMinimum;
}
TaskHandle_t xTaskGetCurrentTaskHandle(void) {
  return t_named ? t_named : reinterpret_cast<TaskHandle_t>(&t_threadTask);
}
}  // extern "C"

// operator delete stays the toolchain's free() on the reader; here it also strikes the block from the PSRAM list, so
// a later block at the same address is not taken for a PSRAM one.
void operator delete(void* p) noexcept { release(p); }
void operator delete[](void* p) noexcept { release(p); }
void operator delete(void* p, std::size_t) noexcept { release(p); }
void operator delete[](void* p, std::size_t) noexcept { release(p); }

TEST(PsramRouting, OutsideAScopeNewTakesTheNormalHeap) {
  configure(true);
  EXPECT_FALSE(psram::scopeActive());
  int* a = new int(7);
  EXPECT_FALSE(inPsram(a));
  char* b = new char[300];
  EXPECT_FALSE(inPsram(b));
  int* c = new (std::nothrow) int(1);
  EXPECT_FALSE(inPsram(c));
  std::vector<int> v(1000, 1);
  EXPECT_FALSE(inPsram(v.data()));
  delete a;
  delete[] b;
  delete c;
}

TEST(PsramRouting, InsideAScopeNewTriesPsramFirst) {
  configure(true);
  int* kept = nullptr;
  {
    psram::Scope scope;
    EXPECT_TRUE(psram::scopeActive());
    int* a = new int(7);
    EXPECT_TRUE(inPsram(a));
    char* b = new char[300];
    EXPECT_TRUE(inPsram(b));
    int* c = new (std::nothrow) int(1);
    EXPECT_TRUE(inPsram(c));
    char* d = new (std::nothrow) char[50];
    EXPECT_TRUE(inPsram(d));
    void* e = ::operator new(16);  // the operator new src/PsramNew.cpp replaces
    EXPECT_TRUE(inPsram(e));
    {
      std::vector<int> v;
      for (int i = 0; i < 1000; i++) v.push_back(i);  // every regrowth too
      EXPECT_TRUE(inPsram(v.data()));
      EXPECT_EQ(v[999], 999);
      const std::string s(200, 'x');
      EXPECT_TRUE(inPsram(s.data()));
    }
    {
      psram::Scope inner;  // scopes nest
      int* f = new int(2);
      EXPECT_TRUE(inPsram(f));
      delete f;
    }
    EXPECT_TRUE(psram::scopeActive());  // the outer one still holds
    kept = new int(3);
    EXPECT_TRUE(inPsram(kept));
    delete a;
    delete[] b;
    delete c;
    delete[] d;
    ::operator delete(e);
  }
  EXPECT_FALSE(psram::scopeActive());
  int* after = new int(4);
  EXPECT_FALSE(inPsram(after));
  delete after;
  delete kept;  // taken inside the scope, given back outside it
  void* zero = psram::newBytes(0);  // operator new(0) still returns a block
  EXPECT_TRUE(zero != nullptr);
  std::free(zero);
}

TEST(PsramRouting, AllocAndGrowTryPsramFirstWithoutAScope) {
  configure(true);
  void* p = psram::alloc(100);
  ASSERT_TRUE(p != nullptr);
  EXPECT_TRUE(inPsram(p));
  std::memset(p, 0x5a, 100);
  p = psram::grow(p, 5000);
  ASSERT_TRUE(p != nullptr);
  EXPECT_TRUE(inPsram(p));
  EXPECT_TRUE(sameBytes(p, 0x5a, 100));
  release(p);
  void* q = std::malloc(64);  // a block from the normal heap
  std::memset(q, 0x33, 64);
  q = psram::grow(q, 128);
  ASSERT_TRUE(q != nullptr);
  EXPECT_TRUE(inPsram(q));
  EXPECT_TRUE(sameBytes(q, 0x33, 64));
  EXPECT_TRUE(psram::grow(q, 0) == nullptr);  // gives the block back, as realloc(p, 0) does there
  EXPECT_FALSE(inPsram(q));
  const void* data = nullptr;
  {
    std::vector<int, psram::Allocator<int>> v(500, 1);
    data = v.data();
    EXPECT_TRUE(inPsram(data));
  }
  forget(data);  // the allocator gave it back with free()
}

TEST(PsramRouting, OtherTasksKeepTheNormalHeap) {
  configure(true);
  bool otherInPsram = true;
  bool otherActive = true;
  int* mine = nullptr;
  {
    psram::Scope scope;  // on this task only
    mine = new int(1);
    EXPECT_TRUE(inPsram(mine));
    std::thread([&] {
      int* p = new int(2);
      otherInPsram = inPsram(p);
      otherActive = psram::scopeActive();
      delete p;
    }).join();
  }
  EXPECT_FALSE(otherInPsram);
  EXPECT_FALSE(otherActive);
  delete mine;

  // The other way round: a scope on another task leaves this one alone.
  std::atomic<int> stage{0};
  bool theirsInPsram = false;
  std::thread other([&] {
    psram::Scope scope;
    int* p = new int(3);
    theirsInPsram = inPsram(p);
    delete p;
    stage = 1;
    while (stage.load() != 2) std::this_thread::yield();
  });
  while (stage.load() != 1) std::this_thread::yield();
  EXPECT_TRUE(psram::g_scopes.anyActive());
  EXPECT_FALSE(psram::scopeActive());
  int* ours = new int(4);
  EXPECT_FALSE(inPsram(ours));
  delete ours;
  stage = 2;
  other.join();
  EXPECT_TRUE(theirsInPsram);
  EXPECT_FALSE(psram::g_scopes.anyActive());
}

TEST(PsramRouting, WithoutPsramEverythingFallsBackToTheNormalHeap) {
  configure(false);
  EXPECT_EQ(heap_caps_get_total_size(MALLOC_CAP_SPIRAM), 0u);
  {
    psram::Scope scope;
    EXPECT_TRUE(psram::scopeActive());
    int* a = new int(1);
    ASSERT_TRUE(a != nullptr);
    EXPECT_FALSE(inPsram(a));
    delete a;
    char* b = new (std::nothrow) char[4000];
    ASSERT_TRUE(b != nullptr);
    EXPECT_FALSE(inPsram(b));
    delete[] b;
    std::vector<int> v(5000, 3);
    EXPECT_FALSE(inPsram(v.data()));
    EXPECT_EQ(v[4999], 3);
    void* p = psram::alloc(256);
    ASSERT_TRUE(p != nullptr);
    EXPECT_FALSE(inPsram(p));
    std::memset(p, 7, 256);
    p = psram::grow(p, 9000);
    ASSERT_TRUE(p != nullptr);
    EXPECT_FALSE(inPsram(p));
    EXPECT_TRUE(sameBytes(p, 7, 256));
    std::free(p);
  }
  const auto heap = psram::bulkHeap();  // the heap these allocations came from: internal RAM
  EXPECT_EQ(heap.freeBytes, kInternalFree);
  EXPECT_EQ(heap.largestBlock, kInternalLargest);
  configure(true);
}

TEST(PsramRouting, WhenPsramRunsOutTheNormalHeapTakesOver) {
  configure(true, 1024, 1024);
  {
    psram::Scope scope;
    char* small = new char[100];
    EXPECT_TRUE(inPsram(small));
    char* big = new char[4000];  // more than is left
    ASSERT_TRUE(big != nullptr);
    EXPECT_FALSE(inPsram(big));
    void* p = psram::alloc(3000);
    ASSERT_TRUE(p != nullptr);
    EXPECT_FALSE(inPsram(p));
    std::free(p);
    void* q = psram::alloc(200);
    EXPECT_TRUE(inPsram(q));
    std::memset(q, 9, 200);
    void* before = q;
    q = psram::grow(q, 6000);  // no room for it in PSRAM: the C library's realloc
    ASSERT_TRUE(q != nullptr);
    forget(before);
    EXPECT_FALSE(inPsram(q));
    EXPECT_TRUE(sameBytes(q, 9, 200));
    std::free(q);
    configure(true, 0, 0);  // nothing left at all
    int* n = new int(5);
    ASSERT_TRUE(n != nullptr);
    EXPECT_FALSE(inPsram(n));
    delete n;
    const auto heap = psram::bulkHeap();  // still PSRAM's figures: that is the heap the gates must see run out
    EXPECT_EQ(heap.freeBytes, 0u);
    EXPECT_EQ(heap.largestBlock, 0u);
    delete[] small;
    delete[] big;
  }
  configure(true);
}

TEST(PsramRouting, AFifthTaskInAScopeGetsTheNormalHeap) {
  configure(true);
  constexpr int kTasks = psram::ScopeTable::kSlots + 1;
  std::optional<psram::Scope> scopes[kTasks];
  for (int i = 0; i < kTasks; i++) {
    nameTask(i);
    scopes[i].emplace();
  }
  nameTask(kTasks - 1);  // its scope found the four slots taken
  EXPECT_FALSE(psram::scopeActive());
  int* p = new int(1);
  EXPECT_FALSE(inPsram(p));
  delete p;
  for (int i = 0; i < kTasks - 1; i++) {
    nameTask(i);
    EXPECT_TRUE(psram::scopeActive());
    p = new int(2);
    EXPECT_TRUE(inPsram(p));
    delete p;
  }
  scopes[1].reset();  // a slot comes free; the fifth task's earlier scope stays as it was
  nameTask(kTasks - 1);
  EXPECT_FALSE(psram::scopeActive());
  {
    psram::Scope again;  // a new one takes the free slot
    EXPECT_TRUE(psram::scopeActive());
    p = new int(3);
    EXPECT_TRUE(inPsram(p));
    delete p;
  }
  for (auto& scope : scopes) scope.reset();
  nameTask(-1);
  EXPECT_FALSE(psram::g_scopes.anyActive());
}

TEST(PsramRouting, BulkHeapReportsTheHeapTheAllocationsComeFrom) {
  configure(true, 6 * 1024 * 1024, 2 * 1024 * 1024);
  auto heap = psram::bulkHeap();
  EXPECT_EQ(heap.freeBytes, size_t{6 * 1024 * 1024});
  EXPECT_EQ(heap.largestBlock, size_t{2 * 1024 * 1024});
  configure(false);
  heap = psram::bulkHeap();
  EXPECT_EQ(heap.freeBytes, kInternalFree);
  EXPECT_EQ(heap.largestBlock, kInternalLargest);
  const auto internal = psram::internalHeap();  // internal RAM either way
  EXPECT_EQ(internal.freeBytes, kInternalFree);
  EXPECT_EQ(internal.largestBlock, kInternalLargest);
  EXPECT_EQ(internal.minFreeBytes, kInternalMinimum);
  configure(true);
}
