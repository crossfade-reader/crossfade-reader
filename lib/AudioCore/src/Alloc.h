// Allocation hook for AudioCore. On the device this is pointed at PSRAM; the default is malloc/free.
// Every large buffer in the library goes through allocate()/release(); nothing big lives in globals or statics.
#pragma once
#include <cstddef>
#include <cstdint>
#include <new>

namespace audio {

void setAllocator(void* (*allocFn)(size_t), void (*freeFn)(void*));
void* allocate(size_t n);  // nullptr on failure
void release(void* p);     // release(nullptr) is a no-op

// Running totals of what allocate() has been asked for since start (never reduced by release()). The difference
// across an operation says how much hook memory it asked for, e.g. opening a decoder. They wrap; use differences.
struct AllocTotals {
  uint32_t blocks, bytes;
};
AllocTotals allocTotals();

// Base for objects that must live in hook memory. Only the nothrow form of new exists.
struct HookAllocated {
  static void* operator new(size_t n, const std::nothrow_t&) noexcept { return allocate(n); }
  static void operator delete(void* p) noexcept { release(p); }
  static void operator delete(void* p, const std::nothrow_t&) noexcept { release(p); }
};

// Growable POD array on hook memory (no exceptions, no realloc).
template <typename T>
class HookArray {
 public:
  HookArray() = default;
  HookArray(const HookArray&) = delete;
  HookArray& operator=(const HookArray&) = delete;
  ~HookArray() { release(data_); }
  bool reserve(uint32_t n) {
    if (n <= cap_) return true;
    uint32_t nc = cap_ ? cap_ : 64;
    while (nc < n) nc *= 2;
    T* nd = static_cast<T*>(allocate(sizeof(T) * static_cast<size_t>(nc)));
    if (!nd) return false;
    for (uint32_t i = 0; i < size_; i++) nd[i] = data_[i];
    release(data_);
    data_ = nd;
    cap_ = nc;
    return true;
  }
  bool push(const T& v) {
    if (!reserve(size_ + 1)) return false;
    data_[size_++] = v;
    return true;
  }
  bool append(const T* src, uint32_t n) {
    if (!reserve(size_ + n)) return false;
    for (uint32_t i = 0; i < n; i++) data_[size_ + i] = src[i];
    size_ += n;
    return true;
  }
  T& operator[](uint32_t i) { return data_[i]; }
  const T& operator[](uint32_t i) const { return data_[i]; }
  T* data() { return data_; }
  const T* data() const { return data_; }
  uint32_t size() const { return size_; }
  void clear() { size_ = 0; }

 private:
  T* data_ = nullptr;
  uint32_t size_ = 0, cap_ = 0;
};

// Scoped single object on hook memory, for locals too big for a task stack. get() is nullptr on failure.
template <typename T>
class HeapObj {
 public:
  HeapObj() {
    void* m = allocate(sizeof(T));
    p_ = m ? new (m) T() : nullptr;
  }
  HeapObj(const HeapObj&) = delete;
  HeapObj& operator=(const HeapObj&) = delete;
  ~HeapObj() {
    if (p_) {
      p_->~T();
      release(p_);
    }
  }
  T* get() const { return p_; }

 private:
  T* p_;
};

}  // namespace audio
