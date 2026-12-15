// SPDX-License-Identifier: MPL-2.0
/* Clear Codes core: scan / clear / mandatory re-read over an abstract
 * transport. Status values mirror nbt::app::Diag::Status (bridge 1.8) so
 * main.cpp is a thin adapter and tests/sim drive the same code with a mock.
 * No SDK, no LVGL, C++11, no exceptions, bounded buffers. */
#ifndef MDECK_CLEAR_CORE_HPP
#define MDECK_CLEAR_CORE_HPP
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "ecus.hpp"
#include "settings.hpp"

namespace mdeck {
namespace clear {

// nbt::app::Diag::Status values.
enum DiagStatus {
  kOk = 0, kTimeout = 1, kRefused = 2, kNoRoute = 3, kNotParked = 4,
  kBusy = 5, kMalformed = 6, kNoChannel = 7, kCancelled = 8
};
// Registry scan service: 19 02 0C (pending + confirmed DTCs).
static const uint8_t kDtcMask = 0x0C;
static const int kMaxCodesStored = 32;

// Manager policy limit today: at most 12 diag rules and 160 policy chars
// per signed package (bridge 1.20 for >8 rules), so at most 8 ECUs at
// read+codes+clear. The full build (part 0) covers all 36 ECUs and needs
// that limit raised; parts 1-5 are installable today, each one ascending
// slice of the registry (release/split/package-N.args, -DMDECK_ECU_PART=N).
#ifndef MDECK_ECU_PART
#define MDECK_ECU_PART 0
#endif
inline int active_count() {
  return MDECK_ECU_PART == 0 ? kEcuCount : (MDECK_ECU_PART < 5 ? 8 : 4);
}
inline int active_index(int k) {  // k in [0, active_count())
  return MDECK_ECU_PART == 0 ? k
                             : kEcusByAddr[(MDECK_ECU_PART - 1) * 8 + k];
}
// Batches of 12 by default: 12+12+12 = 36 (registry order). Scan and
// clear run batch by batch with batch progress; a batch can also be
// scanned or cleared on its own from the Batches screen. The size is
// editable in Options (Settings::batch_size, default 12); every batch
// helper takes it, defaulting to 12 so existing callers are unchanged.
static const int kBatchSize = 12;
static const int kBatchCount = 3;  // at the default size
inline int batch_of_position(int k, int batch_size = kBatchSize) {
  return k / (batch_size > 0 ? batch_size : kBatchSize);
}
inline int batch_position_of_index(int index) {
  for (int k = 0; k < active_count(); ++k)
    if (active_index(k) == index) return k;
  return -1;
}
inline int batch_of_index(int index, int batch_size = kBatchSize) {
  const int k = batch_position_of_index(index);
  return k < 0 ? -1 : batch_of_position(k, batch_size);
}

struct Transport {
  virtual ~Transport() {}
  // 19 02 mask: out = 4 bytes per code (3-byte code + status byte).
  virtual int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
                    size_t* size, uint8_t* nrc) = 0;
  // 14 FF FF FF. Manager refuses unless parked (kNotParked).
  virtual int clear(uint8_t ecu, uint8_t* nrc) = 0;
  // 22 did (ident, detail page only).
  virtual int read(uint8_t ecu, uint16_t did, uint8_t* out, size_t cap,
                   size_t* size, uint8_t* nrc) = 0;
  // 19 04 code FF freeze-frame snapshot; default unsupported.
  virtual int snapshot(uint8_t, const uint8_t*, uint8_t*, size_t,
                       size_t* size, uint8_t* nrc) {
    *size = 0; *nrc = 0; return kRefused;
  }
};

enum EcuState {
  kNotScanned = 0, kScanning, kClean, kFaulted, kNoAnswer,
  kRefusedState, kBusyState, kErrorState,
  kCleared,        // clear sent, re-read shows 0 codes (verified)
  kStillFaulted,   // clear attempted, re-read still shows codes
  kClearNoAnswer   // clear attempted, re-read got no answer: unknown
};
enum ClearOutcome {
  kClearNone = 0, kClearVerified, kClearStill, kClearUnknownNoAnswer,
  kClearNotParked, kClearRefused, kClearBusy, kClearNrc, kClearError,
  kClearNotAttempted
};

struct Result {
  uint8_t state;        // EcuState
  uint8_t clear_outcome;  // ClearOutcome
  uint8_t nrc;          // last negative-response code, 0 = none
  uint8_t last_status;  // DiagStatus of last codes/read call
  int code_count;       // codes at last successful read (-1: never)
  int stored;           // codes kept in codes[] (<= kMaxCodesStored)
  bool truncated;
  uint8_t codes[kMaxCodesStored][4];
  char ident[40];       // F187, printable only, "" until read
  // POD: no constructor (nothing runs before main); call reset()/init().
  void reset() {
    state = kNotScanned; clear_outcome = kClearNone; nrc = 0;
    last_status = kOk; code_count = -1; stored = 0; truncated = false;
    memset(codes, 0, sizeof(codes)); ident[0] = 0;
  }
};

struct Engine {
  Result r[kEcuCount];
  bool scanned_once;
  void init() {
    for (int i = 0; i < kEcuCount; ++i) r[i].reset();
    scanned_once = false;
  }
  int count_state(int s) const {
    int n = 0;
    for (int k = 0; k < active_count(); ++k)
      if (r[active_index(k)].state == s) ++n;
    return n;
  }
  int faulted_ecus() const {
    return count_state(kFaulted) + count_state(kStillFaulted);
  }
  int faulted_codes() const {
    int n = 0;
    for (int k = 0; k < active_count(); ++k) {
      const Result& x = r[active_index(k)];
      if ((x.state == kFaulted || x.state == kStillFaulted) &&
          x.code_count > 0) n += x.code_count;
    }
    return n;
  }
  int no_answer() const {
    return count_state(kNoAnswer) + count_state(kClearNoAnswer);
  }
  int batch_faulted(int batch, int batch_size = kBatchSize) const {
    int n = 0;
    for (int k = batch_lo_for(batch, batch_size);
         k < batch_hi_for(batch, batch_size, active_count()); ++k) {
      const Result& x = r[active_index(k)];
      if (x.state == kFaulted || x.state == kStillFaulted) ++n;
    }
    return n;
  }
  int batch_faulted_codes(int batch, int batch_size = kBatchSize) const {
    int n = 0;
    for (int k = batch_lo_for(batch, batch_size);
         k < batch_hi_for(batch, batch_size, active_count()); ++k) {
      const Result& x = r[active_index(k)];
      if ((x.state == kFaulted || x.state == kStillFaulted) &&
          x.code_count > 0) n += x.code_count;
    }
    return n;
  }
  int batch_scanned(int batch, int batch_size = kBatchSize) const {
    int n = 0;
    for (int k = batch_lo_for(batch, batch_size);
         k < batch_hi_for(batch, batch_size, active_count()); ++k)
      if (r[active_index(k)].state != kNotScanned) ++n;
    return n;
  }
};

typedef void (*ProgressFn)(void* ctx, const Engine& e, int index,
                           const char* phase, int done, int total);

// One codes read -> Result. `after_clear` selects the verified/still/
// no-answer states instead of clean/faulted/no-answer.
inline void apply_codes(Result& r, int status, const uint8_t* buf,
                        size_t size, uint8_t nrc, bool after_clear) {
  r.last_status = static_cast<uint8_t>(status);
  r.nrc = nrc;
  if (status == kOk && nrc == 0) {
    if (size % 4 != 0) { r.state = kErrorState; return; }
    r.code_count = static_cast<int>(size / 4);
    r.stored = r.code_count < kMaxCodesStored ? r.code_count
                                              : kMaxCodesStored;
    r.truncated = r.code_count > kMaxCodesStored;
    for (int i = 0; i < r.stored; ++i) memcpy(r.codes[i], buf + i * 4, 4);
    r.state = r.code_count == 0 ? (after_clear ? kCleared : kClean)
                                : (after_clear ? kStillFaulted : kFaulted);
  } else if (status == kTimeout || status == kNoRoute) {
    r.state = after_clear ? kClearNoAnswer : kNoAnswer;  // never "absent"
  } else if (status == kRefused) {
    r.state = kRefusedState;
  } else if (status == kBusy) {
    r.state = kBusyState;
  } else {
    r.state = kErrorState;  // includes kOk with an NRC
  }
}

inline void scan_one(Transport& t, Engine& e, int i) {
  uint8_t buf[512]; size_t size = 0; uint8_t nrc = 0;
  e.r[i].state = kScanning;
  const int st = t.codes(kEcus[i].addr, kDtcMask, buf, sizeof(buf), &size,
                         &nrc);
  apply_codes(e.r[i], st, buf, size, nrc, false);
}

// Every active ECU (all 36 in the full build), registry order, asked every
// scan (no learned skip). should_stop (may be NULL) is polled between ECUs;
// returns ECUs done.
inline int scan_all(Transport& t, Engine& e, ProgressFn progress, void* ctx,
                    bool (*should_stop)(void*)) {
  int done = 0;
  for (int k = 0; k < active_count(); ++k) {
    const int i = active_index(k);
    if (should_stop && should_stop(ctx)) break;
    if (progress) progress(ctx, e, i, "Scanning", done, active_count());
    scan_one(t, e, i);
    ++done;
    if (progress) progress(ctx, e, i, "Scanning", done, active_count());
  }
  if (done == active_count()) e.scanned_once = true;
  return done;
}

// Scan one batch (12 by default). Returns ECUs done in the batch.
inline int scan_batch(Transport& t, Engine& e, int batch,
                      ProgressFn progress, void* ctx,
                      bool (*should_stop)(void*),
                      int batch_size = kBatchSize) {
  int done = 0;
  const int lo = batch_lo_for(batch, batch_size);
  const int hi = batch_hi_for(batch, batch_size, active_count());
  for (int k = lo; k < hi; ++k) {
    const int i = active_index(k);
    if (should_stop && should_stop(ctx)) break;
    if (progress) progress(ctx, e, i, "Scanning", k, active_count());
    scan_one(t, e, i);
    ++done;
    if (progress) progress(ctx, e, i, "Scanning", k + 1, active_count());
  }
  return done;
}

// Clear one ECU, then ALWAYS re-read its codes (whatever clear returned)
// and classify cleared / still faulted / no answer from that re-read.
inline ClearOutcome clear_one(Transport& t, Engine& e, int i) {
  Result& r = e.r[i];
  uint8_t nrc = 0;
  const int st = t.clear(kEcus[i].addr, &nrc);
  ClearOutcome outcome;
  if (st == kNotParked) outcome = kClearNotParked;
  else if (st == kRefused) outcome = kClearRefused;
  else if (st == kBusy) outcome = kClearBusy;
  else if (st == kOk && nrc != 0) outcome = kClearNrc;
  else if (st != kOk) outcome = kClearError;
  else outcome = kClearNone;  // decided by the re-read below
  r.nrc = nrc;
  // Mandatory verification re-read.
  uint8_t buf[512]; size_t size = 0; uint8_t rnrc = 0;
  const int rst = t.codes(kEcus[i].addr, kDtcMask, buf, sizeof(buf), &size,
                          &rnrc);
  apply_codes(r, rst, buf, size, rnrc, true);
  if (outcome == kClearNone) {
    if (r.state == kCleared) outcome = kClearVerified;
    else if (r.state == kStillFaulted) outcome = kClearStill;
    else if (r.state == kClearNoAnswer) outcome = kClearUnknownNoAnswer;
    else outcome = kClearError;
  } else if (st == kOk && nrc != 0 && r.state == kCleared) {
    r.state = kClean;  // refused by ECU, yet no codes: not "verified clear"
  }
  // A clear that never went out must not claim cleared/still states.
  if (outcome == kClearNotParked || outcome == kClearRefused ||
      outcome == kClearBusy || outcome == kClearError) {
    if (r.state == kCleared) r.state = kClean;
    else if (r.state == kStillFaulted) r.state = kFaulted;
    else if (r.state == kClearNoAnswer) r.state = kNoAnswer;
  }
  r.clear_outcome = static_cast<uint8_t>(outcome);
  return outcome;
}

struct ClearSummary {
  int attempted, verified, still, no_answer, not_parked, refused, busy,
      nrc, error, not_attempted;
  void init() { memset(this, 0, sizeof(*this)); }
};

// Clear every currently-faulted ECU (snapshot first), each verified by its
// own re-read before the next. Aborts the rest on not-parked / no-channel:
// the car is not known parked, or the manager channel is gone.
inline ClearSummary clear_faulted(Transport& t, Engine& e,
                                  ProgressFn progress, void* ctx,
                                  bool (*should_stop)(void*),
                                  int batch = -1,
                                  int batch_size = kBatchSize) {
  int list[kEcuCount]; int n = 0;
  for (int k = 0; k < active_count(); ++k) {
    if (batch >= 0 && batch_of_position(k, batch_size) != batch) continue;
    const int i = active_index(k);
    if (e.r[i].state == kFaulted || e.r[i].state == kStillFaulted)
      list[n++] = i;
  }
  ClearSummary s; s.init();
  bool abort = false;
  for (int k = 0; k < n; ++k) {
    const int i = list[k];
    if (abort || (should_stop && should_stop(ctx))) {
      e.r[i].clear_outcome = kClearNotAttempted;
      ++s.not_attempted;
      continue;
    }
    if (progress) progress(ctx, e, i, "Clearing", k, n);
    const ClearOutcome o = clear_one(t, e, i);
    ++s.attempted;
    switch (o) {
      case kClearVerified: ++s.verified; break;
      case kClearStill: ++s.still; break;
      case kClearUnknownNoAnswer: ++s.no_answer; break;
      case kClearNotParked: ++s.not_parked; abort = true; break;
      case kClearRefused: ++s.refused; break;
      case kClearBusy: ++s.busy; break;
      case kClearNrc: ++s.nrc; break;
      default: ++s.error; break;
    }
    if (e.r[i].last_status == kNoChannel ||
        e.r[i].last_status == kCancelled) abort = true;
    if (progress) progress(ctx, e, i, "Clearing", k + 1, n);
  }
  return s;
}

// F187 part number for the detail page; printable ASCII only.
inline bool read_ident(Transport& t, Engine& e, int i) {
  uint8_t buf[64]; size_t size = 0; uint8_t nrc = 0;
  const int st = t.read(kEcus[i].addr, 0xF187, buf, sizeof(buf), &size, &nrc);
  if (st != kOk || nrc != 0 || size == 0) return false;
  size_t w = 0;
  for (size_t k = 0; k < size && w + 1 < sizeof(e.r[i].ident); ++k)
    if (buf[k] >= 0x20 && buf[k] < 0x7F) e.r[i].ident[w++] = buf[k];
  e.r[i].ident[w] = 0;
  return w > 0;
}

inline const char* state_label(const Result& r, char* buf, size_t cap) {
  switch (r.state) {
    case kNotScanned: snprintf(buf, cap, "Not scanned"); break;
    case kScanning: snprintf(buf, cap, "Scanning..."); break;
    case kClean: snprintf(buf, cap, "Clean"); break;
    case kFaulted: snprintf(buf, cap, "%d code%s", r.code_count,
                            r.code_count == 1 ? "" : "s"); break;
    case kNoAnswer: snprintf(buf, cap, "No answer"); break;
    case kRefusedState: snprintf(buf, cap, "Refused"); break;
    case kBusyState: snprintf(buf, cap, "Busy"); break;
    case kCleared: snprintf(buf, cap, "Cleared"); break;
    case kStillFaulted: snprintf(buf, cap, "Still %d code%s", r.code_count,
                                 r.code_count == 1 ? "" : "s"); break;
    case kClearNoAnswer: snprintf(buf, cap, "No answer after clear"); break;
    default:
      if (r.nrc) snprintf(buf, cap, "Error NRC %02X", r.nrc);
      else snprintf(buf, cap, "Error");
      break;
  }
  return buf;
}

}  // namespace clear
}  // namespace mdeck
#endif
