#pragma once
// Fuchen HID 3. The parser and scheduler also run in the desktop protocol tests.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct __attribute__((packed)) Event {
  uint32_t delayMs;
  uint8_t op, value;
  int16_t x, y;
};
static_assert(sizeof(Event) == 10, "unexpected wire format");

enum : uint8_t { KeyDown=1, KeyUp, Pointer, Wheel, Buttons, Media };

class Player {
 public:
  static constexpr uint32_t capacity = 2048;
  static constexpr uint32_t blockSize = 64;
  using Send = bool (*)(const Event &);
  using Clear = bool (*)();
  Player(Send send, Clear clear): send_(send), clear_(clear) {}

  // Only the main loop owns these counters. Counters never wrap within one run.
  const char *command(char *line, uint64_t now) {
    lastContact = now;
    if (!strcmp(line, "STOP") || !strcmp(line, "RELEASE")) {
      reset();
      return clear_() ? "OK" : fail("ERR HID");
    }
    if (!strcmp(line, "PING")) return "PONG FUCHEN 3";
    if (!strcmp(line, "STATUS")) {
      if (fault) return fault;
      if (state == Done) return count("DONE", played);
      if (state == Playing) return count("RUN", played);
      return "ERR IDLE";
    }
    if (!strncmp(line, "BEGIN ", 6)) {
      uint32_t n;
      if (state == Playing || !parseNumber(line+6, n) || !n || n > 10000000)
        return fail("ERR BEGIN");
      reset();
      if (!clear_()) return fail("ERR HID");
      total = n;
      state = Loading;
      return count("READY", capacity);
    }
    if (!strncmp(line, "BLOCK ", 6)) {
      if (state != Loading && state != Playing) return fail("ERR STATE");
      char *seq = line + 6;
      char *hash = strchr(seq, ' ');
      if (!hash) return fail("ERR BLOCK");
      *hash++ = 0;
      char *data = strchr(hash, ' ');
      if (!data) return fail("ERR BLOCK");
      *data++ = 0;
      uint32_t offset, expected;
      const size_t len = strlen(data);
      const uint32_t n = len / (2*sizeof(Event));
      if (!parseNumber(seq, offset) || offset != received ||
          !parseNumber(hash, expected) || !n || n > blockSize ||
          len != n * 2 * sizeof(Event) || n > total-received ||
          received-played + n > capacity) return fail("ERR RANGE");
      // The entire block is checked before advancing the write cursor.
      uint32_t crc = 0xffffffffu;
      for (uint32_t i=0; i<n; ++i) {
        Event &e = buffer[(received+i) % capacity];
        if (!decode(data + i*2*sizeof(Event), e) || !valid(e) || e.op == Buttons)
          return fail("ERR EVENT");
        const auto *bytes = reinterpret_cast<const uint8_t *>(&e);
        for (size_t j=0; j<sizeof(Event); ++j) {
          crc ^= bytes[j];
          for (int k=0; k<8; ++k) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
      }
      if (~crc != expected) return fail("ERR CRC");
      received += n;
      return count("OK", received);
    }
    if (!strcmp(line, "START")) {
      if (state != Loading || (received < total && received < capacity))
        return fail("ERR PREFILL");
      state = Playing;
      due = now + 1000ULL*buffer[0].delayMs;
      return "OK";
    }
    if (!strncmp(line, "NOW ", 4)) {
      Event e;
      if (state != Idle || strlen(line+4) != 2*sizeof(Event) || !decode(line+4,e) ||
          !valid(e) || e.delayMs) return fail("ERR EVENT");
      live = true;
      return send_(e) ? "OK" : fail("ERR HID");
    }
    return fail("ERR COMMAND");
  }

  // Run at most one HID operation per pass so STOP can preempt dense sequences.
  bool tick(uint64_t now, bool connected) {
    if (retryRelease && now >= nextRetry) {
      retryRelease = !clear_();
      nextRetry = now + 50000ULL;
    }
    if (!connected || now - lastContact > 1200000ULL) {
      if (state == Playing || state == Loading || live) fail("ERR LINK");
      return false;
    }
    if (state != Playing || now < due) return false;
    if (!send_(buffer[played % capacity])) { fail("ERR HID"); return false; }
    ++played;
    if (played == total) {
      state = Done;
      if (!clear_()) fail("ERR HID");
    } else if (played == received) {
      fail("ERR UNDERRUN");
    } else {
      // Keep deadlines relative to START, never to the time a report completed.
      due += 1000ULL*buffer[played % capacity].delayMs;
    }
    return true;
  }

 private:
  enum State {Idle, Loading, Playing, Done, Error};
  State state = Idle;
  Event buffer[capacity];
  Send send_;
  Clear clear_;
  uint32_t received=0, played=0, total=0;
  uint64_t due=0, lastContact=0;
  bool live=false, retryRelease=false;
  uint64_t nextRetry=0;
  const char *fault=nullptr;
  char reply[40];

  void reset() {
    state=Idle;
    received=played=total=0;
    fault=nullptr;
    live=retryRelease=false;
  }
  const char *fail(const char *reason) {
    reset();
    retryRelease = !clear_();
    nextRetry = 0;
    state=Error;
    fault=reason;
    return reason;
  }
  const char *count(const char *word, uint32_t n) {
    snprintf(reply, sizeof(reply), "%s %lu", word, (unsigned long)n);
    return reply;
  }
  static bool valid(const Event &e) {
    switch (e.op) {
      case KeyDown: case KeyUp:
        return !e.x && !e.y && ((e.value>=4 && e.value<=0x73) ||
                                (e.value>=0xe0 && e.value<=0xe7));
      case Pointer: return e.x>=0 && e.y>=0 && e.value<=31;
      case Wheel: return !e.value && abs((int)e.x)<=127 && abs((int)e.y)<=127;
      case Media:
        return !e.x && !e.y && (e.value==0 || (e.value>=0xb5 && e.value<=0xb7) ||
               e.value==0xcd || e.value==0xe2 || e.value==0xe9 || e.value==0xea);
      case Buttons: return e.value<=31 && !e.x && !e.y;
      default: return false;
    }
  }
  static bool parseNumber(const char *s, uint32_t &n) {
    if (!*s) return false;
    n=0;
    for (; *s; ++s) {
      if (*s<'0' || *s>'9' || n > (UINT32_MAX-(*s-'0'))/10) return false;
      n=n*10+(*s-'0');
    }
    return true;
  }
  static int nibble(char c) {
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    return -1;
  }
  static bool decode(const char *hex, Event &e) {
    auto *bytes = reinterpret_cast<uint8_t *>(&e);
    for (size_t i=0; i<sizeof(Event); ++i) {
      int hi=nibble(*hex++), lo=nibble(*hex++);
      if (hi<0 || lo<0) return false;
      bytes[i]=(hi<<4)|lo;
    }
    return true;
  }
};
