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
#include <stdlib.h>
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

// Bridge-only (v0.6.3): the signed bridge diag policy caps at 12
// rules / 160 chars, so this package covers exactly the 12 ECUs in
// its policy -- 7 codes+clear, 4 codes-only, cluster 0x60
// service-read only (read also on 0x12/0x29 for Service beta) --
// out of the 36-ECU car registry in ecus.hpp. There is no
// direct-network route around the policy in this build; ECUs
// outside the subset are never asked, and no CBS service write
// is ever sent: Service is read + manual log only here.
static const uint8_t kBridgeAddrs[] = {0x12, 0x13, 0x18, 0x19, 0x29,
                                       0x10, 0x40, 0x01, 0x60, 0x63,
                                       0x5D, 0x21};  // registry order
static const uint8_t kBridgeClearAddrs[] = {0x12, 0x13, 0x18, 0x19,
                                            0x29, 0x40, 0x5D};
inline bool bridge_covers(uint8_t ecu) {
  for (size_t i = 0; i < sizeof(kBridgeAddrs); ++i)
    if (kBridgeAddrs[i] == ecu) return true;
  return false;
}
inline bool bridge_can_clear(uint8_t ecu) {
  for (size_t i = 0; i < sizeof(kBridgeClearAddrs); ++i)
    if (kBridgeClearAddrs[i] == ecu) return true;
  return false;
}
inline bool bridge_can_codes(uint8_t ecu) {
  return bridge_covers(ecu) && ecu != 0x60;  // 60 is read-only
}
inline bool bridge_can_read(uint8_t ecu) {
  return ecu == 0x12 || ecu == 0x29 || ecu == 0x60;
}
inline int active_count() { return (int)sizeof(kBridgeAddrs); }
inline int active_index(int k) {  // registry index of subset entry k
  for (int i = 0; i < kEcuCount; ++i)
    if (kEcus[i].addr == kBridgeAddrs[k]) return i;
  return 0;
}
// Batches: the 12 covered ECUs are one batch at the default size 12;
// smaller editable sizes split them, larger sizes stay one batch.
static const int kBatchSize = 12;
static const int kBatchCount = 1;  // at the default size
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
  // Raw UDS request (Service beta: 22 10 01 read only).
  // out = full positive reply (62...); an ECU negative
  // reply sets *nrc and returns kOk. Default: refused, no byte.
  virtual int request_raw(uint8_t, const uint8_t*, size_t, uint8_t*,
                          size_t, size_t* size, uint8_t* nrc) {
    *size = 0; *nrc = 0; return kRefused;
  }
};

enum EcuState {
  kNotScanned = 0, kScanning, kClean, kFaulted, kNoAnswer,
  kRefusedState, kBusyState, kErrorState,
  kCleared,        // clear sent, re-read shows 0 codes (verified)
  kStillFaulted,   // clear attempted, re-read still shows codes
  kClearNoAnswer,  // clear attempted, re-read got no answer: unknown
  kNotFitted       // DME2 on a single-DME powertrain: not a fault,
                   // excluded from fault/no-answer counts and clears
};
/* Detected/forced DME layout for this session. Unknown until DME2
 * answers (Twin) or the single-DME rule fires / Single mode is set. */
enum DmeLayout {
  kDmeLayoutUnknown = 0, kDmeLayoutTwin = 1, kDmeLayoutSingle = 2
};
/* Auto rule: DME2 gets this many codes probes in one scan before it
 * may be called not fitted (1 + retries), and only while DME1 is
 * proven answering on the same route (see scan_one). */
static const int kDme2ProbeAttempts = 3;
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

inline int ecu_index_of(uint8_t addr) {
  for (int i = 0; i < kEcuCount; ++i)
    if (kEcus[i].addr == addr) return i;
  return -1;
}
inline int dme1_index() { return ecu_index_of(0x12); }
inline int dme2_index() { return ecu_index_of(0x13); }
/* A successful codes read: this ECU is fitted and the route to it
 * works. Refused/busy/error prove neither. */
inline bool result_answered(const Result& r) {
  return r.state == kClean || r.state == kFaulted ||
         r.state == kCleared || r.state == kStillFaulted;
}

struct Engine {
  Result r[kEcuCount];
  bool scanned_once;
  int dme_mode;    // DmeMode snapshot the scans run under
  int dme_layout;  // DmeLayout: detected (Auto) or forced layout
  void init() {
    for (int i = 0; i < kEcuCount; ++i) r[i].reset();
    scanned_once = false;
    dme_mode = kDmeAuto;
    dme_layout = kDmeLayoutUnknown;
  }
  bool single_dme() const {
    const int i = dme2_index();
    if (i < 0 || batch_position_of_index(i) < 0) return false;
    return dme_layout == kDmeLayoutSingle || r[i].state == kNotFitted;
  }
  const char* dme_layout_label() const {
    return single_dme() ? "single"
           : dme_layout == kDmeLayoutTwin ? "twin" : "unknown";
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
  // ECUs that actually answered a codes read (clean/faulted/cleared/
  // still). The scan summary reports this as X/36 so a partial route
  // (sleeping bus) can never look like a full scan of the subset.
  int answered() const {
    return count_state(kClean) + count_state(kFaulted) +
           count_state(kCleared) + count_state(kStillFaulted);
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

inline void mark_dme2_not_fitted(Engine& e) {
  const int i = dme2_index();
  if (i < 0) return;
  Result& r = e.r[i];
  r.state = kNotFitted;
  r.clear_outcome = kClearNone;
  r.nrc = 0; r.code_count = -1; r.stored = 0; r.truncated = false;
  e.dme_layout = kDmeLayoutSingle;
}

/* Apply the Options DME MODE to the session. Single marks DME2 not
 * fitted at once (no probe, no timeout paid). Leaving Single for
 * Auto/Twin forgets that verdict: DME2 is not-scanned again and the
 * next scan probes it. An Auto-detected single layout survives
 * re-applying Auto (it is re-proven or overturned by the next scan,
 * which always probes DME2 in Auto). */
inline void apply_dme_mode(Engine& e, int mode) {
  if (mode != kDmeTwin && mode != kDmeSingle) mode = kDmeAuto;
  const int i = dme2_index();
  e.dme_mode = mode;
  if (mode == kDmeSingle) {
    mark_dme2_not_fitted(e);
  } else {
    if (i >= 0 && e.r[i].state == kNotFitted) {
      e.r[i].reset();
      e.dme_layout = kDmeLayoutUnknown;
    }
    if (mode == kDmeTwin && e.dme_layout == kDmeLayoutSingle)
      e.dme_layout = kDmeLayoutUnknown;
  }
}

inline void scan_one(Transport& t, Engine& e, int i) {
  uint8_t buf[512]; size_t size = 0; uint8_t nrc = 0;
  if (i != dme2_index()) {
    e.r[i].state = kScanning;
    int st = kTimeout;
    // NRC 0x21 busy-repeat-request / kBusy: the ECU is awake but
    // occupied (gateway lease, another tester, waking bus). Ask
    // again twice before recording anything; silence and real NRCs
    // are recorded as-is (the scan retry pass re-asks silence once).
    for (int a = 0; a < 3; ++a) {
      size = 0; nrc = 0;
      st = t.codes(kEcus[i].addr, kDtcMask, buf, sizeof(buf), &size, &nrc);
      if (st != kBusy && !(st == kOk && nrc == 0x21)) break;
    }
    apply_codes(e.r[i], st, buf, size, nrc, false);
    return;
  }
  /* DME2 0x13, the second DME that single-DME powertrains lack.
   * Single mode: never probed. Twin mode: one probe, silence stays
   * "No answer". Auto: silence is only "not fitted" when it is
   * repeated (kDme2ProbeAttempts probes, all timeout/no-route)
   * while DME1 is proven answering on this route, confirmed by a
   * DME1 re-read after the last silent probe (into a scratch
   * buffer: DME1's stored result is never overwritten by it). If
   * DME1 never answered, or stops answering, the route is unproven
   * and DME2 stays "No answer" - both DMEs silent is unknown,
   * never single. Any real DME2 answer (codes or an NRC) is twin. */
  if (e.dme_mode == kDmeSingle) { mark_dme2_not_fitted(e); return; }
  const int d1 = dme1_index();
  const bool dme1_answered = d1 >= 0 && result_answered(e.r[d1]);
  const int attempts = e.dme_mode == kDmeAuto && dme1_answered
                           ? kDme2ProbeAttempts : 1;
  e.r[i].state = kScanning;
  int st = kTimeout;
  for (int a = 0; a < attempts; ++a) {
    size = 0; nrc = 0;
    st = t.codes(kEcus[i].addr, kDtcMask, buf, sizeof(buf), &size, &nrc);
    if (st != kTimeout && st != kNoRoute) break;  // something answered
  }
  if ((st == kTimeout || st == kNoRoute) && attempts > 1) {
    uint8_t cbuf[512]; size_t csize = 0; uint8_t cnrc = 0;
    const int cst = t.codes(kEcus[d1].addr, kDtcMask, cbuf,
                            sizeof(cbuf), &csize, &cnrc);
    if (cst == kOk && cnrc == 0 && csize % 4 == 0) {
      e.r[i].last_status = static_cast<uint8_t>(st);
      mark_dme2_not_fitted(e);
      return;
    }
    // Route died with DME2 silent: unknown, fall through to no-answer.
  }
  apply_codes(e.r[i], st, buf, size, nrc, false);
  if (st == kOk) e.dme_layout = kDmeLayoutTwin;  // codes or NRC: fitted
  else if (e.dme_layout == kDmeLayoutSingle)
    e.dme_layout = kDmeLayoutUnknown;  // stale verdict, this scan silent
}

// Second pass over the ECUs that stayed silent or busy in the first
// pass. The first pass itself wakes the buses (gateway routing,
// ignition-switched ECUs), so a unit that missed its first window
// very often answers minutes later in the same scan; asking only
// once was why scans came back with most ECUs "No answer". Refused /
// error / NRC answers are not retried (that ECU did answer), and a
// not-fitted DME2 is never re-probed. Progress phase "Retrying".
inline void scan_retry_pass(Transport& t, Engine& e, int lo, int hi,
                            ProgressFn progress, void* ctx,
                            bool (*should_stop)(void*)) {
  int total = 0;
  for (int k = lo; k < hi; ++k) {
    const uint8_t st = e.r[active_index(k)].state;
    if (st == kNoAnswer || st == kBusyState) ++total;
  }
  int done = 0;
  for (int k = lo; k < hi; ++k) {
    const int i = active_index(k);
    const uint8_t st = e.r[i].state;
    if (st != kNoAnswer && st != kBusyState) continue;
    if (should_stop && should_stop(ctx)) break;
    if (progress) progress(ctx, e, i, "Retrying", done, total);
    scan_one(t, e, i);
    ++done;
    if (progress) progress(ctx, e, i, "Retrying", done, total);
  }
}

// Every covered ECU (the 12-ECU bridge subset), registry order, asked every
// scan (no learned skip), then one retry pass over silent/busy ECUs.
// should_stop (may be NULL) is polled between ECUs; returns ECUs done
// in the first pass.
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
  if (done == active_count()) {
    scan_retry_pass(t, e, 0, active_count(), progress, ctx, should_stop);
    e.scanned_once = true;
  }
  return done;
}

// Scan one batch (12 by default) plus its retry pass. Returns ECUs
// done in the batch first pass.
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
  if (done == hi - lo)
    scan_retry_pass(t, e, lo, hi, progress, ctx, should_stop);
  return done;
}

// Clear one ECU, then ALWAYS re-read its codes (whatever clear returned)
// and classify cleared / still faulted / no answer from that re-read.
inline ClearOutcome clear_one(Transport& t, Engine& e, int i) {
  Result& r = e.r[i];
  if (r.state == kNotFitted) {  // single DME: nothing to clear, no probe
    r.clear_outcome = kClearNotAttempted;
    return kClearNotAttempted;
  }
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
      nrc, error, not_attempted, not_fitted;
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
  // A not-fitted DME2 in scope is reported, never attempted/counted
  // as a fault or a no-answer.
  {
    const int d2 = dme2_index();
    if (d2 >= 0 && batch_position_of_index(d2) >= 0 &&
        e.r[d2].state == kNotFitted &&
        (batch < 0 || batch_of_index(d2, batch_size) == batch))
      s.not_fitted = 1;
  }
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
  if (e.r[i].state == kNotFitted) return false;  // never probe DME2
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
    case kNotFitted: snprintf(buf, cap, "Not fitted"); break;
    default:
      if (r.nrc) snprintf(buf, cap, "Error NRC %02X", r.nrc);
      else snprintf(buf, cap, "Error");
      break;
  }
  return buf;
}

/* Parked gate from bridge car-data (driving.speedActual /
 * driving.gear): speed {"speedActual":%hu}, 65535 = unavailable;
 * gear {"gear":%d} 1=N 2=R 3=P 5..12 = 1..8. FAIL-CLOSED: a clear
 * is allowed only on a fresh reading (taken at clear time, never
 * cached) that positively shows speed 0 AND gear P or N. Unknown,
 * unavailable or missing speed/gear blocks the clear, as does any
 * known movement. */
struct Parked {
  bool speed_known; double speed;
  bool gear_known; int gear;  // -2 P, -1 R, 0 N, 1..8
  void init() { speed_known = false; speed = 0; gear_known = false; gear = 0; }
  bool known_moving() const {
    return (speed_known && speed > 0) ||
           (gear_known && gear != -2 && gear != 0);
  }
  bool clear_allowed() const {
    return speed_known && speed == 0 && gear_known &&
           (gear == -2 || gear == 0);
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
