// SPDX-License-Identifier: MPL-2.0
/* Scripted mock transport for the desktop simulator and unit tests.
 * Demo car: DME right 3 codes (clear verifies), DME left 1 (still there
 * after clear), BDC 2 (verifies), KAFAS 1 (no answer on the re-read),
 * everything else clean. Every call is logged so tests
 * can prove a re-read follows every clear. */
#ifndef MDECK_CLEAR_MOCK_HPP
#define MDECK_CLEAR_MOCK_HPP
#include <string.h>
#include "core.hpp"

namespace mdeck {
namespace clear {

struct MockTransport : Transport {
  struct Script {
    int codes_before;      // codes until cleared
    int codes_after;       // codes after a successful clear
    int scan_status;       // DiagStatus for codes before clear
    int reread_status;     // DiagStatus for codes after clear attempt
    int clear_status;      // DiagStatus for clear itself
    uint8_t clear_nrc;
    bool cleared;
    Script() : codes_before(0), codes_after(0), scan_status(kOk),
               reread_status(kOk), clear_status(kOk), clear_nrc(0),
               cleared(false) {}
  };
  Script script[256];
  bool parked;
  char log[8192];
  int calls;
  MockTransport() : parked(true), calls(0) { log[0] = 0; demo(); cbs_demo(); }
  void note(const char* what, uint8_t ecu) {
    ++calls;
    const size_t used = strlen(log);
    snprintf(log + used, sizeof(log) - used, "%s:%02X;", what, ecu);
  }
  /* Single-DME powertrain: DME2 0x13 never answers, DME1 does. */
  void single_dme() {
    script[0x13].scan_status = kTimeout;
    script[0x13].reread_status = kTimeout;
  }
  void demo() {
    script[0x12].codes_before = 3; script[0x12].codes_after = 0;
    script[0x13].codes_before = 1; script[0x13].codes_after = 1;
    script[0x40].codes_before = 2; script[0x40].codes_after = 0;
    script[0x5D].codes_before = 1; script[0x5D].codes_after = 0;
    script[0x5D].reread_status = kTimeout;
  }
  int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
            size_t* size, uint8_t* nrc) {
    (void)mask; note("codes", ecu); *size = 0; *nrc = 0;
    Script& s = script[ecu];
    const int st = s.cleared ? s.reread_status : s.scan_status;
    if (st != kOk) return st;
    const int n = s.cleared ? s.codes_after : s.codes_before;
    // Mock-only example DTCs (freeze values are mock).
    static const uint8_t ex[256][3][4] = {};
    (void)ex;
    const uint8_t dme1[3][4]={{0x12,0x03,0x08,0x8D},{0x14,0x00,0x10,0x0C},{0x1F,0x05,0x15,0x10}};
    const uint8_t dme2[1][4]={{0x11,0xA0,0x02,0x8D}};
    for (int i = 0; i < n && static_cast<size_t>(i * 4 + 4) <= cap; ++i) {
      if (ecu==0x12 && i<3) memcpy(out+i*4,dme1[i],4);
      else if (ecu==0x13 && i<1) memcpy(out+i*4,dme2[i],4);
      else { out[i*4]=0x10+ecu; out[i*4+1]=i+1; out[i*4+2]=0xAB; out[i*4+3]=0x2F; }
    }
    *size = static_cast<size_t>(n * 4);
    return kOk;
  }
  int clear(uint8_t ecu, uint8_t* nrc) {
    note("clear", ecu); *nrc = 0;
    if (!parked) return kNotParked;
    Script& s = script[ecu];
    if (s.clear_status != kOk) return s.clear_status;
    if (s.clear_nrc) { *nrc = s.clear_nrc; s.cleared = true; return kOk; }
    s.cleared = true;
    return kOk;
  }
  int snapshot(uint8_t ecu, const uint8_t*, uint8_t* out, size_t cap,
               size_t* size, uint8_t* nrc) {
    note("snapshot", ecu); *nrc=0;
    const char* v="MOCK freeze-frame (sim only)";
    size_t n=strlen(v)<cap?strlen(v):cap; memcpy(out,v,n); *size=n; return kOk;
  }
  int read(uint8_t ecu, uint16_t did, uint8_t* out, size_t cap,
           size_t* size, uint8_t* nrc) {
    note("read", ecu); *nrc = 0;
    if (did != 0xF187) { *nrc = 0x31; *size = 0; return kOk; }
    const char* v = "MOCK-PART-0001";
    const size_t n = strlen(v) < cap ? strlen(v) : cap;
    memcpy(out, v, n); *size = n;
    return kOk;
  }

  // Service (beta) demo CBS: oil/pads/fluid/check/plugs/gearbox
  // plus an MOT item. Read-only, like the community build.
  struct CbsDemo { uint8_t owner, id; int value, unit, count, avail,
                   month, year; };
  CbsDemo cbs[8];
  int cbs_n;
  void cbs_demo() {
    cbs_n = 7;
    cbs[0] = {0x12, 0x01, 1200, 1, 3, 80, 3, 27};
    cbs[1] = {0x29, 0x02, 450, 1, 1, 35, 9, 26};
    cbs[2] = {0x29, 0x06, 900, 1, 1, 60, 6, 27};
    cbs[3] = {0x60, 0x03, 180, 2, 2, 50, 12, 26};
    cbs[4] = {0x60, 0x11, 700, 1, 2, 45, 3, 27};
    cbs[5] = {0x60, 0x0A, 60, 0, 0, 60, 0, 0};
    cbs[6] = {0x60, 0x20, 300, 2, 0, 80, 5, 27};
  }
  int request_raw(uint8_t ecu, const uint8_t* req, size_t req_n,
                  uint8_t* out, size_t cap, size_t* size,
                  uint8_t* nrc) {
    note("raw", ecu); *size = 0; *nrc = 0;
    if (req_n >= 3 && req[0] == 0x22 && req[1] == 0x10 &&
        req[2] == 0x01) {
      if (cap < 3) return kMalformed;
      out[0] = 0x62; out[1] = 0x10; out[2] = 0x01;
      size_t w = 3;
      for (int i = 0; i < cbs_n; ++i) {
        if (cbs[i].owner != ecu || w + 12 > cap) continue;
        uint8_t* p = out + w;
        memset(p, 0, 12);
        p[0] = cbs[i].id;
        p[1] = static_cast<uint8_t>(cbs[i].value >> 8);
        p[2] = static_cast<uint8_t>(cbs[i].value);
        p[3] = static_cast<uint8_t>(cbs[i].unit);
        p[4] = static_cast<uint8_t>(cbs[i].count);
        p[5] = static_cast<uint8_t>(cbs[i].avail);
        p[6] = 0xFF;
        p[7] = static_cast<uint8_t>(
            (cbs[i].month ? cbs[i].month : 0x0F) | 0x10);
        p[8] = static_cast<uint8_t>(cbs[i].year ? cbs[i].year
                                                : 0x3F);
        p[9] = 0xFF;
        w += 12;
      }
      *size = w;
      return kOk;
    }
    *nrc = 0x31;
    return kOk;
  }
};

}  // namespace clear
}  // namespace mdeck
#endif
