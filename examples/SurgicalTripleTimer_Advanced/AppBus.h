// One lock for the I2C bus: the OLED and the DS3231 are used by different tasks.
#pragma once

class I2cLock {
public:
  I2cLock();
  ~I2cLock();
};
