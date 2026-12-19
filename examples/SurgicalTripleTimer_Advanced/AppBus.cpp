#if defined(ARDUINO_ARCH_ESP32)
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include "AppBus.h"

static SemaphoreHandle_t mutex() {
  static SemaphoreHandle_t m = xSemaphoreCreateRecursiveMutex();
  return m;
}

I2cLock::I2cLock()  { xSemaphoreTakeRecursive(mutex(), portMAX_DELAY); }
I2cLock::~I2cLock() { xSemaphoreGiveRecursive(mutex()); }
#endif
