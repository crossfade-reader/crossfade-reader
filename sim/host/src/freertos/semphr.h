#pragma once
#include <cstdio>
#include <cstdlib>
#include <mutex>

#include "FreeRTOS.h"
#include "task.h"

// Use a real recursive mutex for the rendering semaphore.
struct SimMutex {
  std::recursive_mutex mtx;
  // Track "holder" for xSemaphoreGetMutexHolder compatibility (not thread-safe,
  // good enough for simulator)
  TaskHandle_t holder = nullptr;
  uint16_t holdCount = 0;
};
typedef SimMutex *SemaphoreHandle_t;

inline SemaphoreHandle_t xSemaphoreCreateMutex() { return new SimMutex(); }

inline void vSemaphoreDelete(SemaphoreHandle_t sem) { delete sem; }

inline bool xSemaphoreTake(SemaphoreHandle_t sem, uint32_t ticksToWait) {
  if (!sem)
    return true;
  // On the device this mutex is not recursive: a second take by its holder waits for ever (6h: the Library's onExit
  // froze the reader). The simulator's std::recursive_mutex would let it pass, so it is caught here instead.
  if (sem->holdCount > 0 && sem->holder != nullptr && sem->holder == xTaskGetCurrentTaskHandle()) {
    fprintf(stderr, "SIM: a mutex was taken again by the task that holds it; on the device this deadlocks\n");
    abort();
  }
  // No wait (RenderLock::Mode::Try): as on the device, give up at once while another task holds it, so input made
  // during a refresh waits for the refresh the way it does there.
  if (ticksToWait == 0) {
    if (!sem->mtx.try_lock()) return false;
  } else {
    sem->mtx.lock();
  }
  sem->holder = xTaskGetCurrentTaskHandle();
  sem->holdCount++;
  return true;
}

inline bool xSemaphoreGive(SemaphoreHandle_t sem) {
  if (!sem)
    return true;
  if (sem->holdCount > 0) {
    sem->holdCount--;
  }
  if (sem->holdCount == 0) {
    sem->holder = nullptr;
  }
  sem->mtx.unlock();
  return true;
}

inline TaskHandle_t xSemaphoreGetMutexHolder(SemaphoreHandle_t sem) {
  return sem ? sem->holder : nullptr;
}

// xQueuePeek on a mutex: returns pdTRUE if the mutex is available (not taken).
inline int xQueuePeek(SemaphoreHandle_t sem, void *, uint32_t) {
  if (!sem)
    return pdTRUE;
  bool locked = sem->mtx.try_lock();
  if (locked) {
    sem->mtx.unlock();
    return pdTRUE;
  }
  return pdFALSE;
}

inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t*) { return new SimMutex(); }
