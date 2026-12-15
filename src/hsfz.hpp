// SPDX-License-Identifier: MPL-2.0
/* HSFZ wire format (BMW ENET diagnostics, TCP 6801 / UDP 6811), pure
 * framing + parsing, no sockets: host tests drive this directly and
 * hsfz_transport.hpp does the I/O. Framing follows the HSFZ
 * layout described in NBT Manager docs/engine-diagnostics.md.
 *   TX [len u32 BE][ctrl u16 BE=0x0001][tester 0xF4][target][UDS...]
 *   RX [len u32 BE][ctrl u16 BE][source][0xF4][UDS...]
 *   len counts tester+target+UDS, not the 6 header bytes.
 * Ctrl: 0x0001 diagnostic, 0x0011 vehicle ident (UDP 6811, empty
 * request; reply payload carries VIN/MAC/IP text incl. DIAGADR10 for
 * the gateway 0x10), 0x0012 alive check -> answer 0x0013 payload
 * 00 F4, 0x0040-0x0045 gateway errors. */
#ifndef MDECK_CLEAR_HSFZ_HPP
#define MDECK_CLEAR_HSFZ_HPP
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "core.hpp"

namespace mdeck {
namespace clear {

static const uint8_t kTester = 0xF4;
static const uint16_t kHsfzTcpPort = 6801;
static const uint16_t kHsfzUdpPort = 6811;
static const size_t kHsfzMaxFrame = 65536;

inline size_t hsfz_build(uint8_t* out, size_t cap, uint16_t ctrl,
                         const uint8_t* payload, size_t n) {
  if (cap < 6 + n) return 0;
  out[0] = static_cast<uint8_t>(n >> 24);
  out[1] = static_cast<uint8_t>(n >> 16);
  out[2] = static_cast<uint8_t>(n >> 8);
  out[3] = static_cast<uint8_t>(n);
  out[4] = static_cast<uint8_t>(ctrl >> 8);
  out[5] = static_cast<uint8_t>(ctrl);
  if (n) memcpy(out + 6, payload, n);
  return 6 + n;
}
// Diagnostic frame to `ecu`. Returns total bytes, 0 if it does not fit.
inline size_t hsfz_build_diag(uint8_t* out, size_t cap, uint8_t ecu,
                              const uint8_t* uds, size_t n,
                              uint8_t tester = kTester) {
  if (cap < 8 + n) return 0;
  uint8_t head[2] = {tester, ecu};
  // payload = head + uds; build header then copy both parts.
  const size_t total = hsfz_build(out, cap, 0x0001, head, 2);
  if (!total) return 0;
  memcpy(out + 8, uds, n);
  const size_t len = 2 + n;
  out[0] = static_cast<uint8_t>(len >> 24);
  out[1] = static_cast<uint8_t>(len >> 16);
  out[2] = static_cast<uint8_t>(len >> 8);
  out[3] = static_cast<uint8_t>(len);
  return 6 + len;
}
// Alive-check answer: len 2, ctrl 0x0013, payload 00 F4.
inline size_t hsfz_build_alive_reply(uint8_t* out, size_t cap,
                                     uint8_t tester = kTester) {
  const uint8_t p[2] = {0x00, tester};
  return hsfz_build(out, cap, 0x0013, p, 2);
}
// Vehicle-ident request (UDP 6811 discovery): 00 00 00 00 00 11.
inline size_t hsfz_build_ident(uint8_t* out, size_t cap) {
  return hsfz_build(out, cap, 0x0011, NULL, 0);
}

struct HsfzFrame {
  uint16_t ctrl;
  const uint8_t* payload;  // into the caller's buffer
  size_t size;             // payload bytes (the len field)
  size_t total;            // 6 + size, bytes to consume
};
// Parse one frame from buf[0..n). Returns 1 parsed, 0 need more bytes,
// -1 malformed (oversize length: stream is not HSFZ, drop the socket).
inline int hsfz_parse(const uint8_t* buf, size_t n, HsfzFrame* f) {
  if (n < 6) return 0;
  const uint32_t len = (static_cast<uint32_t>(buf[0]) << 24) |
                       (static_cast<uint32_t>(buf[1]) << 16) |
                       (static_cast<uint32_t>(buf[2]) << 8) | buf[3];
  if (len > kHsfzMaxFrame) return -1;
  if (n < 6 + len) return 0;
  f->ctrl = static_cast<uint16_t>((buf[4] << 8) | buf[5]);
  f->payload = buf + 6;
  f->size = len;
  f->total = 6 + len;
  return 1;
}
// Gateway error ctrl -> DiagStatus. A gateway error frame proves the
// gateway link itself is alive, so it must never read as kNoRoute:
// that status means "link down" to the composite transport and one
// unknown-destination ECU used to poison the whole scan into the
// 12-ECU bridge fallback for 30 s (v0.6.0 bug). 0x0043 unknown
// destination is that ECU's "no answer" (never "absent"); wrong
// tester / not ready / anything else is busy for that ECU, and the
// per-ECU retry pass asks again once the bus is awake.
inline int hsfz_error_status(uint16_t ctrl) {
  switch (ctrl) {
    case 0x0043: return kTimeout;
    default: return kBusy;  // 0x0040 wrong tester, 0x0045 not ready, ...
  }
}
// Discovery reply: HSFZ ident frame whose payload text names the
// diagnostic address, e.g. DIAGADR10 = gateway 0x10. Returns the
// address byte, or -1 when this is not an ident reply. The reply's
// source IP (from recvfrom) is the TCP 6801 host to try.
inline int hsfz_ident_addr(const uint8_t* buf, size_t n) {
  HsfzFrame f;
  if (hsfz_parse(buf, n, &f) != 1 || f.ctrl != 0x0011) return -1;
  static const char kTag[] = "DIAGADR";
  for (size_t i = 0; i + 9 <= f.size; ++i) {
    if (memcmp(f.payload + i, kTag, 7) != 0) continue;
    int v = 0;
    for (int k = 0; k < 2; ++k) {
      const char c = static_cast<char>(f.payload[i + 7 + k]);
      v <<= 4;
      if (c >= '0' && c <= '9') v |= c - '0';
      else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
      else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
      else return -1;
    }
    return v;
  }
  return -1;  // ident reply without DIAGADR: still a candidate host
}

/* Parked check from bridge car-data (driving.speedActual /
 * driving.gear, gauges decoders): speed {"speedActual":%hu} unit
 * unconfirmed, 65535 = unavailable; gear {"gear":%d} 1=N 2=R 3=P
 * 5..12 = 1..8. Unknown is unknown: it never blocks a clear on its
 * own (the UI confirm still stands), but a known moving
 * speed or a known drive/reverse gear blocks it outright. */
struct Parked {
  bool speed_known; double speed;
  bool gear_known; int gear;  // -2 P, -1 R, 0 N, 1..8
  void init() { speed_known = false; speed = 0; gear_known = false; gear = 0; }
  bool known_moving() const {
    return (speed_known && speed > 0) ||
           (gear_known && gear != -2 && gear != 0);
  }
  bool known_parked() const {
    return speed_known && speed == 0 && (!gear_known || gear == -2 ||
                                         gear == 0);
  }
};
inline bool cd_number(const char* text, const char* key, double* out) {
  if (!text || !key || !out) return false;
  const size_t k = strlen(key);
  for (const char* p = strchr(text, '"'); p; p = strchr(p + 1, '"')) {
    if (strncmp(p + 1, key, k) != 0 || p[1 + k] != '"') continue;
    const char* v = p + 2 + k;
    while (*v == ' ') ++v;
    if (*v != ':') continue;
    char* end = NULL;
    const double d = strtod(v + 1, &end);
    if (end == v + 1 || d != d || d > 1e18 || d < -1e18) return false;
    *out = d;
    return true;
  }
  return false;
}
inline void parked_from_car_data(const char* speed_json,
                                 const char* gear_json, Parked* p) {
  p->init();
  double v;
  if (speed_json && cd_number(speed_json, "speedActual", &v) &&
      v >= 0 && v <= 400) {
    p->speed_known = true; p->speed = v;
  }
  if (gear_json && cd_number(gear_json, "gear", &v)) {
    const int code = static_cast<int>(v >= 0 ? v + 0.5 : v - 0.5);
    if (code >= 1 && code <= 3) { p->gear = 1 - code; p->gear_known = true; }
    else if (code >= 5 && code <= 12) {
      p->gear = code - 4; p->gear_known = true;
    }
  }
}

}  // namespace clear
}  // namespace mdeck
#endif
