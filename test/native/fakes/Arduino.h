#pragma once

#include <stddef.h>
#include <stdint.h>

class FakeSerial
{
public:
  template <typename... Args>
  void printf(const char *, Args...) {}

  template <typename T>
  void print(const T &) {}

  template <typename T>
  void println(const T &) {}

  void println() {}
};

extern FakeSerial Serial;
void fakeDigitalWrite(uint8_t pin, int value);
int fakeDigitalRead(uint8_t pin);

static const int HIGH = 1;
static const int LOW = 0;
static const int OUTPUT = 1;

inline void digitalWrite(uint8_t pin, int value) { fakeDigitalWrite(pin, value); }
inline void pinMode(uint8_t, int) {}
inline int digitalRead(uint8_t pin) { return fakeDigitalRead(pin); }
