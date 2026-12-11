#pragma once

// Short critical sections shared by the main task, the decode task and the USB
// tasks (no blocking calls inside). A FreeRTOS spinlock on the device, a mutex
// in the simulator.
#ifdef SIMULATOR
#include <mutex>
#else
#include <freertos/FreeRTOS.h>
#endif

namespace audio {

class SpinLock {
 public:
  class Guard {
   public:
    explicit Guard(SpinLock& lock) : lock_(lock) { lock_.take(); }
    ~Guard() { lock_.give(); }
    Guard(const Guard&) = delete;
    Guard& operator=(const Guard&) = delete;

   private:
    SpinLock& lock_;
  };

#ifdef SIMULATOR
  void take() { mutex_.lock(); }
  void give() { mutex_.unlock(); }

 private:
  std::mutex mutex_;
#else
  void take() { portENTER_CRITICAL(&mux_); }
  void give() { portEXIT_CRITICAL(&mux_); }

 private:
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
#endif
};

}  // namespace audio
