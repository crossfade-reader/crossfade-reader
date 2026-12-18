// rc2: no flash access from a task whose stack is in PSRAM.
//
// A flash read, write or erase turns the flash cache off, and with it PSRAM: a task running on a stack there must
// never start one (ESP-IDF asserts: esp_task_stack_is_sane_cache_disabled(), cache_utils.c). Since 7a-24 the render
// task's stack is in PSRAM (activities/ActivityManager.cpp), as several audio and radio tasks' are; rc1 crashed when
// Settings' render asked the earbud link for its status, whose first look read NVS (fixed in main.cpp's setup()).
//
// Linked with -Wl,--wrap for the three calls everything else goes through (the partition API, NVS, OTA, the
// firmware's own partition reads and writes): on a PSRAM stack the call is refused with ESP_ERR_INVALID_STATE and
// logged ("flash: refused ..." with the task and the caller's address, decoded with the firmware's ELF) instead of
// the assert's reboot; the caller sees a failed read or write. Everything else passes straight through, as do the
// panic handler's core dump (the no-OS flash guard is set then) and interrupts. Compiled where platformio.ini's
// [base] sets CF_FLASH_GUARD together with the --wrap flags.

#if CF_FLASH_GUARD && !defined(SIMULATOR)

#include <esp_attr.h>
#include <esp_flash.h>
#include <esp_memory_utils.h>
#include <esp_private/spi_flash_os.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>

#include <Logging.h>

extern "C" {
esp_err_t __real_esp_flash_read(esp_flash_t* chip, void* buffer, uint32_t address, uint32_t length);
esp_err_t __real_esp_flash_write(esp_flash_t* chip, const void* buffer, uint32_t address, uint32_t length);
esp_err_t __real_esp_flash_erase_region(esp_flash_t* chip, uint32_t start, uint32_t len);
}

namespace {

std::atomic<uint8_t> g_refused{0};

// The stack in PSRAM, not an interrupt, and not the no-OS flash guard the panic handler sets for its core dump: the
// case the assert stops. (spi_flash_guard_get() is in ROM, safe to call whatever the cache does.)
IRAM_ATTR bool mustRefuse() {
  const int here = 0;
  if (!esp_ptr_external_ram(&here)) return false;
  if (xPortInIsrContext()) return false;
  return spi_flash_guard_get() != &g_flash_guard_no_os_ops;
}

// The first few, then a count every 32nd: enough to find each caller without flooding the log.
__attribute__((noinline)) void refused(const char* what, const uint32_t address, void* caller) {
  const uint8_t n = g_refused.fetch_add(1) + 1;
  if (n <= 8 || n % 32 == 0) {
    LOG_ERR("FLASH", "flash: refused %s at 0x%06lx from a PSRAM stack (task %s, caller %p, %u so far)", what,
            static_cast<unsigned long>(address), pcTaskGetName(nullptr), caller, static_cast<unsigned>(n));
  }
}

}  // namespace

extern "C" {

IRAM_ATTR esp_err_t __wrap_esp_flash_read(esp_flash_t* chip, void* buffer, const uint32_t address,
                                          const uint32_t length) {
  if (mustRefuse()) {
    refused("read", address, __builtin_return_address(0));
    return ESP_ERR_INVALID_STATE;
  }
  return __real_esp_flash_read(chip, buffer, address, length);
}

IRAM_ATTR esp_err_t __wrap_esp_flash_write(esp_flash_t* chip, const void* buffer, const uint32_t address,
                                           const uint32_t length) {
  if (mustRefuse()) {
    refused("write", address, __builtin_return_address(0));
    return ESP_ERR_INVALID_STATE;
  }
  return __real_esp_flash_write(chip, buffer, address, length);
}

IRAM_ATTR esp_err_t __wrap_esp_flash_erase_region(esp_flash_t* chip, const uint32_t start, const uint32_t len) {
  if (mustRefuse()) {
    refused("erase", start, __builtin_return_address(0));
    return ESP_ERR_INVALID_STATE;
  }
  return __real_esp_flash_erase_region(chip, start, len);
}

}  // extern "C"

#endif  // CF_FLASH_GUARD && !SIMULATOR
