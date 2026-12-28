#pragma once
#include <stdint.h>
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <limits.h>
#ifdef __cplusplus
#include <algorithm>
using std::min; using std::max;
extern "C" uint32_t millis();

// settings.cpp logs and guards its staging buffer; neither means anything to
// the preview tools, so output is swallowed unless something asks for it.
// tools/consoletest drives console.cpp through this, feeding `input` the
// commands a terminal would send and reading the replies on stdout.
#include <cstdarg>
#include <string>
struct SerialShim {
  bool quiet = true;
  std::string input;
  size_t taken = 0;

  void println() { if (!quiet) putchar('\n'); }
  void println(const char *s) { if (!quiet) printf_("%s\n", s); }
  void print(const char *s) { if (!quiet) printf_("%s", s); }
  void write(uint8_t c) { if (!quiet) putchar((char)c); }
  void flush() { fflush(stdout); }
  template <typename... A> void printf(const char *fmt, A... a) { if (!quiet) printf_(fmt, a...); }

  int available() { return (int)(input.size() - taken); }
  int read() { return taken < input.size() ? (unsigned char)input[taken++] : -1; }
  void feed(const std::string &s) { input += s; }

 private:
  void printf_(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
  }
};
inline SerialShim Serial;

// console.cpp reports free memory and can restart the chip; neither exists here.
struct EspShim {
  uint32_t getFreeHeap() { return 123 * 1024; }
  uint32_t getFreePsram() { return 4096 * 1024; }
  void restart() { printf("<restart>\n"); }
};
inline EspShim ESP;
inline void delay(uint32_t) {}
// webpage.cpp builds its markup with Arduino's String.
#include <string>
#define F(x) (x)
struct String : std::string {
  String() {}
  String(const char *s) : std::string(s) {}
  String(int v) : std::string(std::to_string(v)) {}
  String &operator+=(const char *s) { std::string::operator+=(s); return *this; }
  String &operator+=(const String &s) { std::string::operator+=(s); return *this; }
};

typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define taskENTER_CRITICAL(m) ((void)0)
#define taskEXIT_CRITICAL(m) ((void)0)
#else
uint32_t millis();
#endif
#define constrain(amt,low,high) ((amt)<(low)?(low):((amt)>(high)?(high):(amt)))
#define DEG_TO_RAD 0.017453292519943295769236907684886
#define RAD_TO_DEG 57.295779513082320876798154814105
