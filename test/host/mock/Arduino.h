/*
 * Minimal Arduino.h stand-in used only by the host tests. It lets the library
 * be compiled with -DARDUINO on a desktop machine so the 32-bit micros()
 * extension and the String helpers can be tested.
 */

#ifndef MOCK_ARDUINO_H
#define MOCK_ARDUINO_H

#include <stdint.h>
#include <string>

extern uint32_t g_mockMicros;

inline unsigned long micros() { return (unsigned long)g_mockMicros; }

class String {
public:
    String(const char* text) : m_text(text) {}
    const char* c_str() const { return m_text.c_str(); }
private:
    std::string m_text;
};

#endif // MOCK_ARDUINO_H
