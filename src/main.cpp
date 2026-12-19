// SPDX-License-Identifier: MPL-2.0
/* MDeck Engine Codes v0.6.5 - ONE native QNX package, bridge-only.
 * Service (beta): CBS read + manual log only; reset is not in
 * this build (no control permission, 2E refused in-app).
 * Diagnostics go through the signed bridge diag policy only: the
 * 12 ECUs it names (8 codes+clear, 4 codes-only) out of the 36-ECU
 * registry. No direct network route around the policy. Clearing is
 * gated: UI confirm (Cancel default) + a fail-closed parked gate
 * (fresh car-data speed 0 and gear P/N, read at clear time; unknown
 * blocks) before any clear byte, plus the manager's own parked
 * enforcement; every clear is verified by a mandatory re-read.
 * Calls block on a worker thread.
 * Desktop: build with MDECK_SIM and run --sim for the mock car. */
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "core.hpp"
#include "pages.hpp"
#include "dtc.hpp"
#include <time.h>
#ifdef MDECK_SIM
#include "mock.hpp"
#endif
#include "nbt/app/car_data.hpp"
#include "nbt/app/clock.hpp"
#include "nbt/app/diag.hpp"
#include "nbt/app/lifecycle.hpp"
#include "nbt/app/log.hpp"
#include "nbt/ui/window.hpp"
#include "nbt/controller_wire.h"  // NBT_CONTROLLER_MENU

using namespace mdeck::clear;

namespace {

struct DiagTransport : Transport {
  nbt::app::Diag diag;
  bool init() { return diag.init(); }
  int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap, size_t* size,
            uint8_t* nrc) {
    return diag.codes(ecu, mask, out, cap, size, nrc);
  }
  int clear(uint8_t ecu, uint8_t* nrc) { return diag.clear(ecu, nrc); }
  int read(uint8_t ecu, uint16_t did, uint8_t* out, size_t cap, size_t* size,
           uint8_t* nrc) {
    return diag.read(ecu, did, out, cap, size, nrc);
  }
  int request_raw(uint8_t ecu, const uint8_t* req, size_t req_n,
                  uint8_t* out, size_t cap, size_t* size,
                  uint8_t* nrc) {
    uint8_t ans[1024]; size_t asz = 0;
    const int st = diag.request(ecu, req, req_n, ans, sizeof(ans),
                                &asz, 4000);
    *nrc = (st == kOk && asz >= 3 && ans[0] == 0x7F) ? ans[2] : 0;
    const size_t n = asz < cap ? asz : cap;
    memcpy(out, ans, n); *size = n;
    return st;
  }
  int snapshot(uint8_t ecu, const uint8_t* code, uint8_t* out, size_t cap,
               size_t* size, uint8_t* nrc) {
    // UDS 19 04 <DTC> FF reportDTCSnapshotRecordByDTCNumber (all records).
    uint8_t req[5] = {0x19,0x04,code[0],code[1],code[2]};
    uint8_t ans[512]; size_t asz=0;
    // append record FF via second form if needed: req is 19 04 DTC, manager
    // policy may refuse raw 19 04; refusal is shown, never faked.
    uint8_t req2[6] = {0x19,0x04,code[0],code[1],code[2],0xFF};
    (void)req;
    int st = diag.request(ecu, req2, sizeof(req2), ans, sizeof(ans), &asz, 3000);
    *nrc = (st==kOk && asz>=3 && ans[0]==0x7F) ? ans[2] : 0;
    size_t n = asz<cap?asz:cap; memcpy(out,ans,n); *size=n; return st;
  }
};

// Bridge-only transport: exactly the signed --bridge-diag policy,
// 12 ECUs (12-rule cap; 158 chars inside the 160 cap):
// 01:codes,10:codes,12:read+codes+clear,13:codes+clear,
// 18:codes+clear,19:codes+clear,21:codes,29:read+codes+clear,
// 40:codes+clear,5d:codes+clear,60:read,63:codes
// Anything outside the policy is refused in-app before the manager
// is even asked. Service (beta) is read-only here: a 2E reset is
// refused in-app, always. Clear additionally needs the fail-closed
// parked gate (fresh speed 0 + gear P/N) before a byte is sent.
bool parked_ok(void*);  // defined below
struct BridgeTransport : Transport {
  DiagTransport bridge;
  bool bridge_ok;
  BridgeTransport() : bridge_ok(false) {}
  void begin_command() {}
  int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
            size_t* size, uint8_t* nrc) {
    if (!bridge_ok || !bridge_can_codes(ecu)) return kRefused;
    return bridge.codes(ecu, mask, out, cap, size, nrc);
  }
  int clear(uint8_t ecu, uint8_t* nrc) {
    if (!bridge_ok || !bridge_can_clear(ecu)) return kRefused;
    if (!parked_ok(NULL)) return kNotParked;  // fail-closed, fresh
    return bridge.clear(ecu, nrc);
  }
  int read(uint8_t ecu, uint16_t did, uint8_t* out, size_t cap,
           size_t* size, uint8_t* nrc) {
    if (!bridge_ok || !bridge_can_read(ecu)) return kRefused;
    return bridge.read(ecu, did, out, cap, size, nrc);
  }
  // Service (beta) raw read only (22 ... at 12/29/60). Anything
  // else, a 2E reset included, is refused before any byte.
  int request_raw(uint8_t ecu, const uint8_t* req, size_t req_n,
                  uint8_t* out, size_t cap, size_t* size,
                  uint8_t* nrc) {
    if (!bridge_ok || !bridge_can_read(ecu) || !req_n ||
        req[0] != 0x22) {
      *size = 0; *nrc = 0;
      return kRefused;
    }
    return bridge.request_raw(ecu, req, req_n, out, cap, size, nrc);
  }
  int snapshot(uint8_t ecu, const uint8_t* code, uint8_t* out,
               size_t cap, size_t* size, uint8_t* nrc) {
    if (!bridge_ok || !bridge_can_codes(ecu)) return kRefused;
    return bridge.snapshot(ecu, code, out, cap, size, nrc);
  }
  void route_label(char* buf, size_t cap) {
    snprintf(buf, cap, "%s", bridge_ok
        ? "Bridge only: 12 of 36 ECUs"
        : "No bridge diag channel");
  }
};

// Fail-closed parked gate, read FRESH at each clear (never cached):
// allowed only when car-data positively shows speed 0 AND gear P/N
// right now. No car-data, unknown/unavailable speed or gear, or any
// movement blocks the clear before a byte is sent.
nbt::app::CarData* g_car = NULL;  // worker-owned; no static ctors
bool g_car_ok = false;
bool parked_ok(void*) {
  if (!g_car_ok || !g_car) {
    nbt::app::log_info("engine-codes parked check: no car-data - "
                       "clear blocked (fail-closed)");
    return false;
  }
  char speed[201] = "", gear[201] = "";
  const bool have_s = g_car->read("driving.speedActual", speed,
                                 sizeof(speed), NULL);
  const bool have_g = g_car->read("driving.gear", gear, sizeof(gear), NULL);
  Parked p;
  parked_from_car_data(have_s ? speed : NULL, have_g ? gear : NULL, &p);
  const bool ok = p.clear_allowed();
  nbt::app::log_info("engine-codes parked check speed='%s' gear='%s' %s",
                     speed, gear,
                     ok ? "parked speed 0 P/N - clear allowed"
                     : "not proven parked - clear blocked");
  return ok;
}

AppState g_state;
pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
volatile bool g_cancel = false;
volatile bool g_quit = false;
enum Command { kCmdNone, kCmdScanAll, kCmdScanOne, kCmdClearOne, kCmdClearAll,
               kCmdIdent, kCmdSnapshot, kCmdSave, kCmdScanBatch,
               kCmdClearBatch, kCmdServiceRead };
volatile int g_cmd = kCmdNone;
volatile int g_cmd_arg = 0;
Transport* g_transport = NULL;
char g_data_dir[512] = "";
bool g_sim = false;

/* Heartbeat insurance (v0.5.4): the UI loop tick()s at 1 Hz, but if
 * it ever stalls (window/LVGL) while the worker is inside a long
 * diag batch, the manager kills a silent app after ~3 s.
 * Lifecycle::Beat beats every 250 ms for at most 30 s (SDK
 * lifecycle.hpp), so the worker re-arms it per ECU via progress()
 * and around each command: a silent scan
 * (~90 s of timeouts) never outlives one Beat. Worker-thread only;
 * Beat does nothing before send_ready() and in sim. */
nbt::app::Lifecycle* g_lifecycle = NULL;
nbt::app::Lifecycle::Beat* g_beat = NULL;
void beat_rearm() {
  delete g_beat;
  g_beat = NULL;
  if (g_lifecycle && !g_sim)
    g_beat = new nbt::app::Lifecycle::Beat(*g_lifecycle);
}
void beat_stop() {
  delete g_beat;
  g_beat = NULL;
}

bool should_stop(void*) { return g_cancel || g_quit; }

void progress(void*, const Engine&, int index, const char* phase, int done,
              int total) {
  beat_rearm();  // per ECU: fresh 30 s Beat for the next exchange
  pthread_mutex_lock(&g_mu);
  snprintf(g_state.work_phase, sizeof(g_state.work_phase), "%s", phase);
  g_state.work_current = index;
  g_state.work_done = done;
  g_state.work_total = total;
  const int bs = g_state.settings.batch_size;
  const int b = index >= 0 ? batch_of_index(index, bs) : -1;
  g_state.work_batch = b >= 0 ? b + 1 : 0;
  g_state.work_batch_total = batch_count_for(bs, active_count());
  pthread_mutex_unlock(&g_mu);
}

void save_session(const Engine& e, const char* phase, bool manual = false) {
  if (!g_data_dir[0]) return;
  if (!manual) {
    pthread_mutex_lock(&g_mu);
    const bool on = g_state.settings.auto_save;
    pthread_mutex_unlock(&g_mu);
    if (!on) {
      nbt::app::log_info("dtc snapshot %s skipped (auto-save off)", phase);
      return;
    }
  }
  char ts[32]; time_t t=time(NULL); struct tm tmv;
  if (gmtime_r(&t,&tmv)) strftime(ts,sizeof(ts),"%Y-%m-%dT%H:%M:%SZ",&tmv);
  else snprintf(ts,sizeof(ts),"unknown");
  bool ok = save_snapshot(g_data_dir, e, ts, -1, phase);
  pthread_mutex_lock(&g_mu);
  g_state.saved_count = count_saved(g_data_dir);
  if (!ok) snprintf(g_state.toast,sizeof(g_state.toast),"Snapshot save failed");
  pthread_mutex_unlock(&g_mu);
  nbt::app::log_info("dtc snapshot %s %s", phase, ok?"saved":"FAILED");
}
void finish_work(int screen, const char* toast) {
  pthread_mutex_lock(&g_mu);
  g_state.working = false;
  g_state.screen = screen;
  if (toast) snprintf(g_state.toast, sizeof(g_state.toast), "%s", toast);
  pthread_mutex_unlock(&g_mu);
}

void* worker(void*) {
  BridgeTransport real;
#ifdef MDECK_SIM
  MockTransport mock;
#endif
  bool ok = false;
  if (g_sim) {
#ifdef MDECK_SIM
    g_transport = &mock; ok = true;
#endif
  } else {
    static nbt::app::CarData car;  // constructed on first worker run
    g_car = &car;
    g_car_ok = car.init();
    real.bridge_ok = real.bridge.init();
    ok = real.bridge_ok;
    g_transport = &real;
    nbt::app::log_info(
        "engine-codes route bridge-only 12/36 diag=%s car-data=%s",
        real.bridge_ok ? "ready" : "no", g_car_ok ? "ready" : "no");
  }
  pthread_mutex_lock(&g_mu);
  g_state.diag_available = ok;
  if (!g_sim) real.route_label(g_state.route, sizeof(g_state.route));
  if (!ok) snprintf(g_state.toast, sizeof(g_state.toast),
                    "No bridge diag channel");
  pthread_mutex_unlock(&g_mu);

  while (!g_quit) {
    if (g_cmd == kCmdNone || !g_transport) { usleep(50000); continue; }
    const int cmd = g_cmd; const int arg = g_cmd_arg;
    g_cmd = kCmdNone; g_cancel = false;
    if (!g_sim) real.begin_command();
    beat_rearm();  // diag batch/command heartbeat; progress re-arms
    if (cmd == kCmdScanAll || cmd == kCmdScanBatch ||
        cmd == kCmdClearAll || cmd == kCmdClearBatch ||
        cmd == kCmdClearOne)
      nbt::app::log_info("engine-codes heartbeat Beat armed cmd=%d", cmd);
    Engine work;
    int batch_size;
    pthread_mutex_lock(&g_mu);
    work = g_state.engine;
    batch_size = g_state.settings.batch_size;
    // DME MODE snapshot for this command: Single marks DME2 not
    // fitted before any probe; Auto/Twin probe it in scan_one.
    apply_dme_mode(work, g_state.settings.dme_mode);
    g_state.working = cmd != kCmdIdent && cmd != kCmdSnapshot &&
                      cmd != kCmdSave;
    if (g_state.working) g_state.screen = kWorking;
    g_state.work_done = 0;
    g_state.work_total =
        cmd == kCmdScanAll ? active_count()
        : cmd == kCmdScanBatch
              ? batch_hi_for(arg, batch_size, active_count()) -
                    batch_lo_for(arg, batch_size)
              : cmd == kCmdServiceRead ? 3 : 1;
    if (cmd == kCmdServiceRead)
      g_state.work_current = ecu_index_of(0x12);
    g_state.work_batch = cmd == kCmdScanBatch || cmd == kCmdClearBatch
                             ? arg + 1 : 0;
    g_state.work_batch_total =
        batch_count_for(batch_size, active_count());
    snprintf(g_state.work_phase, sizeof(g_state.work_phase), "%s",
             (cmd == kCmdClearOne || cmd == kCmdClearAll ||
              cmd == kCmdClearBatch) ? "Clearing" : "Scanning");
    pthread_mutex_unlock(&g_mu);

    // Run on a private Engine copy; publish it under the mutex as results
    // land so the UI counts stay live.
    if (cmd == kCmdScanAll) {
      // Core scan: first pass + retry pass over silent/busy ECUs,
      // published as results land.
      struct Pub {
        Engine* work;
        static void fn(void* ctx, const Engine& e, int i, const char* ph,
                       int done, int total) {
          Pub* self = static_cast<Pub*>(ctx);
          *self->work = e;
          pthread_mutex_lock(&g_mu); g_state.engine = e;
          pthread_mutex_unlock(&g_mu);
          progress(NULL, e, i, ph, done, total);
        }
      } pub;
      pub.work = &work;
      const int done = scan_all(*g_transport, work, &Pub::fn, &pub,
                                &should_stop);
      pthread_mutex_lock(&g_mu); g_state.engine = work;
      if (!g_sim) real.route_label(g_state.route, sizeof(g_state.route));
      pthread_mutex_unlock(&g_mu);
      char toast[128];
      snprintf(toast, sizeof(toast),
               "Scan: %d/%d answered, %d faulted, %d no answer%s",
               work.answered(), active_count(), work.faulted_ecus(),
               work.no_answer(),
               work.single_dme() ? " - single DME" : "");
      nbt::app::log_info("engine-codes %s (done=%d)", toast, done);
      if (work.answered() > 0) {
        pthread_mutex_lock(&g_mu); g_state.diag_available = true;
        pthread_mutex_unlock(&g_mu);
      }
      save_session(work, "scan");
      finish_work(kList, g_cancel ? "Scan cancelled" : toast);
    } else if (cmd == kCmdScanBatch) {
      // One batch (12 by default), published as results land.
      struct Pub {
        Engine* work;
        static void fn(void* ctx, const Engine& e, int i, const char* ph,
                       int done, int total) {
          Pub* self = static_cast<Pub*>(ctx);
          *self->work = e;
          pthread_mutex_lock(&g_mu); g_state.engine = e;
          pthread_mutex_unlock(&g_mu);
          progress(NULL, e, i, ph, done, total);
        }
      } pub;
      pub.work = &work;
      scan_batch(*g_transport, work, arg, &Pub::fn, &pub, &should_stop,
                 batch_size);
      pthread_mutex_lock(&g_mu);
      g_state.engine = work; g_state.batch = arg;
      if (!g_sim) real.route_label(g_state.route, sizeof(g_state.route));
      if (work.batch_scanned(arg, batch_size) > 0)
        g_state.diag_available = true;
      pthread_mutex_unlock(&g_mu);
      char toast[128];
      snprintf(toast, sizeof(toast),
               "Batch %d: %d faulted, %d no answer%s",
               arg + 1, work.batch_faulted(arg, batch_size),
               work.no_answer(),
               work.single_dme() ? " - single DME" : "");
      save_session(work, "scan-batch");
      finish_work(kBatch, g_cancel ? "Scan cancelled" : toast);
    } else if (cmd == kCmdScanOne) {
      progress(NULL, work, arg, "Scanning", 0, 1);
      scan_one(*g_transport, work, arg);
      read_ident(*g_transport, work, arg);
      pthread_mutex_lock(&g_mu); g_state.engine = work;
      pthread_mutex_unlock(&g_mu);
      finish_work(kDetail, NULL);
    } else if (cmd == kCmdIdent) {
      read_ident(*g_transport, work, arg);
      pthread_mutex_lock(&g_mu); g_state.engine = work; g_state.working = false;
      pthread_mutex_unlock(&g_mu);
    } else if (cmd == kCmdClearOne) {
      progress(NULL, work, arg, "Clearing", 0, 1);
      const ClearOutcome o = clear_one(*g_transport, work, arg);
      pthread_mutex_lock(&g_mu); g_state.engine = work;
      pthread_mutex_unlock(&g_mu);
      progress(NULL, work, arg, "Clearing", 1, 1);
      const char* toast =
          o == kClearVerified ? "Cleared - re-read clean" :
          o == kClearStill ? "Still faulted after clear" :
          o == kClearUnknownNoAnswer ? "No answer after clear - unknown" :
          o == kClearNotParked ? "Nothing cleared" :
          o == kClearRefused ? "Clear refused by policy" :
          o == kClearBusy ? "Gateway busy - try again" :
          o == kClearNrc ? "ECU refused the clear" :
          o == kClearNotAttempted ? "DME2 not fitted - single DME" :
          "Clear failed";
      finish_work(kDetail, toast);
    } else if (cmd == kCmdClearAll || cmd == kCmdClearBatch) {
      // clear_faulted with a publishing progress trampoline.
      struct Pub {
        Engine* work;
        static void fn(void* ctx, const Engine& e, int i, const char* ph,
                       int done, int total) {
          Pub* self = static_cast<Pub*>(ctx);
          *self->work = e;
          pthread_mutex_lock(&g_mu); g_state.engine = e;
          pthread_mutex_unlock(&g_mu);
          progress(NULL, e, i, ph, done, total);
        }
      } pub;
      pub.work = &work;
      const ClearSummary s = clear_faulted(
          *g_transport, work, &Pub::fn, &pub, &should_stop,
          cmd == kCmdClearBatch ? arg : -1, batch_size);
      pthread_mutex_lock(&g_mu);
      g_state.engine = work; g_state.summary = s; g_state.have_summary = true;
      pthread_mutex_unlock(&g_mu);
      save_session(work, "after-clear");
      finish_work(kSummary, s.not_parked ? "Stopped" : NULL);
    } else if (cmd == kCmdServiceRead) {
      ServiceState svc;
      pthread_mutex_lock(&g_mu); svc = g_state.service;
      pthread_mutex_unlock(&g_mu);
      struct SvcLog {
        static void fn(void*, const char* msg) {
          beat_rearm();
          nbt::app::log_info("engine-codes %s route=bridge", msg);
        }
      };
      const int n = service_read_all(*g_transport, &svc,
                                     &SvcLog::fn, NULL);
      if (n > 0)
        snprintf(svc.note, sizeof(svc.note),
                 "Service (beta): %d items read", n);
      else
        snprintf(svc.note, sizeof(svc.note),
                 "No service items answered - check the app "
                 "permissions and read again");
      nbt::app::log_info(
          "engine-codes service read done items=%d route=bridge "
          "owners 12:%d/%02X 29:%d/%02X 60:%d/%02X",
          n, svc.owner_status[0], svc.owner_nrc[0],
          svc.owner_status[1], svc.owner_nrc[1],
          svc.owner_status[2], svc.owner_nrc[2]);
      pthread_mutex_lock(&g_mu);
      svc.log = g_state.service.log;
      svc.edit_index = g_state.service.edit_index;
      svc.draft = g_state.service.draft;
      svc.pending_delete = g_state.service.pending_delete;
      g_state.service = svc;
      pthread_mutex_unlock(&g_mu);
      finish_work(kService, svc.note);
    } else if (cmd == kCmdSave) {
      save_session(work, "manual", true);
      pthread_mutex_lock(&g_mu);
      snprintf(g_state.toast,sizeof(g_state.toast),"Snapshot saved (%d)",g_state.saved_count);
      pthread_mutex_unlock(&g_mu);
    } else if (cmd == kCmdSnapshot) {
      int ecu_i, idx;
      bool freeze_on;
      pthread_mutex_lock(&g_mu); ecu_i=g_state.dtc_ecu; idx=g_state.dtc_index;
      freeze_on = g_state.settings.freeze_frame;
      pthread_mutex_unlock(&g_mu);
      if (!freeze_on) continue;  // off in Options: no 19 04 sent
      uint8_t buf[256]; size_t sz=0; uint8_t nrc=0;
      int st = g_transport->snapshot(kEcus[ecu_i].addr,
                   work.r[ecu_i].codes[idx], buf, sizeof(buf), &sz, &nrc);
      pthread_mutex_lock(&g_mu);
      if (st==kOk && sz && !nrc) {
        // printable mock or hex raw
        bool printable=true; for(size_t i=0;i<sz;i++) if(buf[i]<0x20||buf[i]>=0x7F) printable=false;
        if (printable) snprintf(g_state.freeze,sizeof(g_state.freeze),"%.*s",(int)sz,buf);
        else { int n=snprintf(g_state.freeze,sizeof(g_state.freeze),"ECU raw:");
          for(size_t i=0;i<sz&&n<(int)sizeof(g_state.freeze)-4;i++)
            n+=snprintf(g_state.freeze+n,sizeof(g_state.freeze)-n," %02X",buf[i]); }
      } else snprintf(g_state.freeze,sizeof(g_state.freeze),
                      "Freeze-frame unavailable (status %d NRC %02X)",st,nrc);
      pthread_mutex_unlock(&g_mu);
    }
    beat_stop();
  }
  beat_stop();
  return NULL;
}

void start_cmd(int cmd, int arg) {
  pthread_mutex_lock(&g_mu);
  const bool busy = g_state.working;
  pthread_mutex_unlock(&g_mu);
  if (busy || g_cmd != kCmdNone) return;
  g_cmd_arg = arg;
  g_cmd = cmd;
}

// Options: mutate + persist at once; focus stays on the row so the
// wheel can keep scrolling and push again to cycle further.
void apply_setting(int act, int delta = 1, bool cycle = true) {
  Settings next;
  pthread_mutex_lock(&g_mu);
  next = g_state.settings;
  switch (act) {
    case kActSetBatch: {
      // Push cycles forward; tilt steps -1/+1 through the same
      // cycle, so tilt direction always means smaller/bigger.
      static const int kSizes[] = {6, 9, 12, 18, 36};
      int at = 2;
      for (int i = 0; i < 5; ++i)
        if (kSizes[i] == next.batch_size) at = i;
      next.batch_size = kSizes[(at + (cycle || delta > 0 ? 1 : 4)) % 5];
      break;
    }
    case kActSetAutoSave:
      next.auto_save = cycle ? !next.auto_save : delta > 0;
      break;
    case kActSetFreeze:
      next.freeze_frame = cycle ? !next.freeze_frame : delta > 0;
      break;
    case kActSetUnits:
      next.units = next.units == kUnitsImperial ? kUnitsMetric
                                                : kUnitsImperial;
      break;
    case kActSetDmeMode:
      next.dme_mode = cycle ? next_dme_mode(next.dme_mode)
                            : (next.dme_mode + (delta > 0 ? 1 : 2)) % 3;
      break;
    default: break;
  }
  g_state.settings = next;
  apply_dme_mode(g_state.engine, next.dme_mode);
  pthread_mutex_unlock(&g_mu);
  const bool ok = save_settings(g_data_dir, next);
  char what[64];
  switch (act) {
    case kActSetBatch:
      snprintf(what, sizeof(what), "Batch size: %d ECUs", next.batch_size);
      break;
    case kActSetAutoSave:
      snprintf(what, sizeof(what), "Auto-save: %s",
               next.auto_save ? "On" : "Off");
      break;
    case kActSetFreeze:
      snprintf(what, sizeof(what), "Freeze-frame: %s",
               next.freeze_frame ? "On" : "Off");
      break;
    case kActSetDmeMode:
      snprintf(what, sizeof(what), "DME mode: %s",
               dme_mode_label(next.dme_mode));
      break;
    default:
      snprintf(what, sizeof(what), "Units: %s", units_label(next.units));
      break;
  }
  pthread_mutex_lock(&g_mu);
  snprintf(g_state.toast, sizeof(g_state.toast), "%s - %s", what,
           ok ? "saved" : "not saved, no data folder");
  pthread_mutex_unlock(&g_mu);
  nbt::app::log_info(
      "engine-codes options batch=%d auto-save=%d freeze=%d units=%s "
      "dme-mode=%s %s",
      next.batch_size, next.auto_save, next.freeze_frame,
      units_label(next.units), dme_mode_value(next.dme_mode),
      ok ? "saved" : "SAVE FAILED");
}
/* MENU key exit: the SDK Nav maps BACK/OPTION/wheel but not MENU
 * (ui/nav.cpp), so observe raw controller events like MStrobe does.
 * Without this MENU did nothing in the car. */
volatile bool g_menu_exit = false;
struct MenuObserver : nbt::ui::InputObserver {
  void on_controller(const nbt_controller_wire_state&,
                     const nbt::controller::Event& event) override {
    if (event.pressed & NBT_CONTROLLER_MENU) g_menu_exit = true;
  }
};
/* Manager live-settings (package.args --setting mirrors of OPTIONS,
 * status + live-settings optional caps): read the manager snapshot
 * into mgr, returning the present-key bitmask. Unknown values are
 * ignored by apply_live_setting. */
int manager_settings(const nbt::app::Lifecycle& lc, Settings* mgr) {
  mgr->defaults();
  static const struct { const char* key; int bit; } kKeys[] = {
      {"batch_size", 1}, {"auto_save", 2},
      {"freeze_frame", 4}, {"units", 8}, {"dme_mode", 16}};
  int present = 0;
  for (size_t i = 0; i < sizeof(kKeys) / sizeof(kKeys[0]); ++i) {
    const char* v = lc.settings().get(kKeys[i].key);
    if (v && apply_live_setting(mgr, kKeys[i].key, v))
      present |= kKeys[i].bit;
  }
  return present;
}
/* Reconcile manager vs OPTIONS/settings.json. Manager snapshot
 * always carries effective values incl. defaults, so blindly
 * overlaying it at startup would erase OPTIONS edits every launch.
 * Instead: manager wins only when its fingerprint changed since the
 * one stored in settings.json (phone edit while closed, or a live
 * settings_changed tick); otherwise the on-car OPTIONS values win.
 * Winning manager values are mirrored into settings.json. */
void reconcile_live_settings(const nbt::app::Lifecycle& lc,
                             bool live_change) {
  if (!lc.has_cap("live-settings")) return;
  Settings mgr;
  const int present = manager_settings(lc, &mgr);
  if (!present) return;
  char fp[64];
  live_fingerprint(mgr, present, fp, sizeof(fp));
  pthread_mutex_lock(&g_mu);
  const bool changed = strcmp(fp, g_state.settings.live_fp) != 0;
  if (live_change || changed) {
    merge_live_settings(&g_state.settings, mgr, present);
    apply_dme_mode(g_state.engine, g_state.settings.dme_mode);
    snprintf(g_state.settings.live_fp,
             sizeof(g_state.settings.live_fp), "%s", fp);
    if (live_change)
      snprintf(g_state.toast, sizeof(g_state.toast),
               "Options updated from manager settings");
  }
  const Settings now = g_state.settings;
  pthread_mutex_unlock(&g_mu);
  if (live_change || changed) {
    save_settings(g_data_dir, now);
    nbt::app::log_info(
        "engine-codes live-settings %s batch=%d auto-save=%d "
        "freeze=%d units=%s dme-mode=%s",
        live_change ? "applied (live)" : "applied (changed)",
        now.batch_size, now.auto_save, now.freeze_frame,
        units_label(now.units), dme_mode_value(now.dme_mode));
  } else {
    nbt::app::log_info(
        "engine-codes live-settings unchanged; OPTIONS values kept");
  }
}
/* OPTION key / gear / Options tile: toggle Options open/closed.
 * While work runs the key is refused with a toast instead of
 * doing nothing (settings must not change mid-scan/clear).
 * Returns true when the caller should arm the toast timer. */
bool toggle_options(int from_screen) {
  bool blocked = false;
  pthread_mutex_lock(&g_mu);
  if (g_state.working || g_state.screen == kWorking) {
    snprintf(g_state.toast, sizeof(g_state.toast),
             "Options after this finishes - Cancel stops it");
    blocked = true;
  } else if (g_state.screen == kOptions) {
    g_state.screen = g_state.options_return;
  } else {
    g_state.options_return = from_screen;
    g_state.screen = kOptions;
  }
  pthread_mutex_unlock(&g_mu);
  return blocked;
}

}  // namespace

int main(int argc, char** argv) {
  g_state.init();
  nbt::app::log_init("mdeck-engine-codes");
  for (int i = 1; i < argc; ++i)
    if (!strcmp(argv[i], "--sim")) g_sim = true;
#ifndef MDECK_SIM
  g_sim = false;  // the car build never fakes diagnostics
#endif
  nbt::app::Lifecycle lifecycle;
  if (int rc = lifecycle.init(argc, argv)) return rc;
  nbt::app::log_install_crash_handlers();
  if (lifecycle.is_check_mode()) {  // health check: no window, no diag
    lifecycle.send_ready();
    lifecycle.close_fds();
    return 0;
  }
  nbt::ui::Window window;
  nbt::ui::WindowConfig config = {"MDeck Engine Codes", 1440, 540, false,
                                  NULL, 0};
  if (!window.open(lifecycle, config)) return 1;
  // Touch proof in the log: fd < 0 means the manager did not grant
  // the (optional) touch capability; fd >= 0 + no tap lines below
  // means samples never arrived. Controller works either way.
  nbt::app::log_info("engine-codes touch fd=%d controller fd=%d",
                     lifecycle.touch_fd(), lifecycle.controller_fd());
  snprintf(g_data_dir,sizeof(g_data_dir),"%s",lifecycle.data_dir());
  g_state.saved_count = count_saved(g_data_dir);
  load_service_log(g_data_dir, &g_state.service.log);
  nbt::app::log_info("engine-codes service log entries=%d",
                     g_state.service.log.count);
  load_settings(g_data_dir, &g_state.settings);
  apply_dme_mode(g_state.engine, g_state.settings.dme_mode);
  nbt::app::log_info(
      "engine-codes options batch=%d auto-save=%d freeze=%d units=%s "
      "dme-mode=%s",
      g_state.settings.batch_size, g_state.settings.auto_save,
      g_state.settings.freeze_frame,
      units_label(g_state.settings.units),
      dme_mode_value(g_state.settings.dme_mode));
  reconcile_live_settings(lifecycle, false);
  const int catalog_n =
      load_catalog_dirs(lifecycle.assets_dir(), g_data_dir);
  nbt::app::log_info(
      "engine-codes caps=%s status=%d live-settings=%d catalog=%d "
      "assets=%s",
      lifecycle.bridge_caps(), lifecycle.has_cap("status"),
      lifecycle.has_cap("live-settings"), catalog_n,
      lifecycle.assets_dir()[0] ? lifecycle.assets_dir() : "none");
  if (!lifecycle.send_ready()) return 1;

  g_lifecycle = &lifecycle;  // worker Beat guard (send_ready done)
  pthread_t th;
  const bool have_worker = pthread_create(&th, NULL, worker, NULL) == 0;

  static View view;
  static MenuObserver observer;
  window.observe(&observer);
  size_t focus = 0;
  size_t focus_mem[kServiceEdit + 1] = {0};  // per-screen focus restore
  size_t dialog_focus = 0;  // 0 = Cancel, the safe default on open
  int last_pending = -2;
  int last_service_dialog = -1;
  int last_screen = -1;
  uint64_t toast_until = 0;
  bool quit = false;
  while (!quit && !lifecycle.stopping()) {
    const uint64_t now = nbt::app::monotonic_ms();
    AppState snap;
    pthread_mutex_lock(&g_mu); snap = g_state; pthread_mutex_unlock(&g_mu);
    if (snap.screen != last_screen) {
      if (last_screen >= 0 && last_screen <= kServiceEdit)
        focus_mem[last_screen] = focus;
      // Working/Summary are transient: always land on first item.
      focus = (snap.screen == kWorking || snap.screen == kSummary)
                  ? 0 : focus_mem[snap.screen];
      last_screen = snap.screen;
    }
    if (snap.pending_clear != last_pending) {
      dialog_focus = 0; last_pending = snap.pending_clear;
    }
    if (snap.service.pending_delete != last_service_dialog) {
      dialog_focus = 0;
      last_service_dialog = snap.service.pending_delete;
    }
    nbt::ui::Page page;
    lifecycle.tick(now, NULL, NULL); // heartbeat before render
    view.build(snap, page, focus);
    if (focus >= page.slots() && page.slots()) focus = page.slots() - 1;
    page.focus = focus;
    if (page.dialog) page.dialog->focus = dialog_focus;

    window.poll(now);
    if (g_menu_exit) {  // MENU leaves from any screen
      nbt::app::log_info("engine-codes exit: Menu");
      quit = true;
      lifecycle.request_stop();
      break;
    }
    for (nbt::ui::NavEvent ev; window.next(now, &ev);) {
      const nbt::ui::NavKey orig_key = ev.key;
      // Dialog moves wrap Cancel <-> confirm; OPTION dismisses
      // the dialog (= Cancel, the safe answer).
      if (page.dialog && page.dialog->item_count == 2 &&
          (ev.key == nbt::ui::kNavPrev || ev.key == nbt::ui::kNavNext ||
           ev.key == nbt::ui::kNavUp || ev.key == nbt::ui::kNavDown ||
           ev.key == nbt::ui::kNavLeft ||
           ev.key == nbt::ui::kNavRight)) {
        dialog_focus = dialog_focus ? 0 : 1;
        page.dialog->focus = dialog_focus;
        ev.key = nbt::ui::kNavNone;
      } else if (page.dialog && ev.key == nbt::ui::kNavOption) {
        ev.key = nbt::ui::kNavBack;
      }
      const size_t focus_before = page.focus;
      const size_t dialog_before = page.dialog ? page.dialog->focus : 0;
      const nbt::ui::Action a = window.handle(page, ev);
      focus = page.focus;
      if (page.dialog) dialog_focus = page.dialog->focus;
      // Wheel proof in the log: every rotation/tilt and where focus
      // landed (screen, item/dialog focus, item count). If the user turns
      // the wheel and no line appears, input never reached the app;
      // if lines appear, focus moved and the redraw key repaints it.
      if (ev.key == nbt::ui::kNavNext || ev.key == nbt::ui::kNavPrev ||
          ev.key == nbt::ui::kNavUp || ev.key == nbt::ui::kNavDown ||
          ev.key == nbt::ui::kNavPageUp || ev.key == nbt::ui::kNavPageDown)
        nbt::app::log_info(
            "wheel %s screen=%d focus %u->%u dialog %u->%u items=%u",
            ev.key == nbt::ui::kNavNext ? "next" :
            ev.key == nbt::ui::kNavPrev ? "prev" :
            ev.key == nbt::ui::kNavUp ? "up" :
            ev.key == nbt::ui::kNavDown ? "down" :
            ev.key == nbt::ui::kNavPageUp ? "pageup" : "pagedown",
            snap.screen, (unsigned)focus_before, (unsigned)page.focus,
            (unsigned)dialog_before,
            (unsigned)(page.dialog ? page.dialog->focus : 0),
            (unsigned)view.items.count());
      // Touch proof in the log: where the finger landed and what
      // it chose (kind/index; hits = rectangles recorded).
      if (ev.key == nbt::ui::kNavTap || ev.key == nbt::ui::kNavHold)
        nbt::app::log_info(
            "touch %s x=%d y=%d screen=%d action=%d index=%u hits=%d",
            ev.key == nbt::ui::kNavTap ? "tap" : "hold", ev.x, ev.y,
            snap.screen, (int)a.kind, (unsigned)a.index,
            view.hits.count);
      pthread_mutex_lock(&g_mu); snap = g_state; pthread_mutex_unlock(&g_mu);
      switch (a.kind) {
        case nbt::ui::Action::kQuit:  // BACK held / window closed
          quit = true;
          lifecycle.request_stop();
          break;
        case nbt::ui::Action::kOption:  // OPTION key (toggles)
        case nbt::ui::Action::kGear:    // header gear (toggles)
          if (toggle_options(snap.screen)) toast_until = now + 2500;
          break;
        case nbt::ui::Action::kOther:
          // Tilt left/right: adjust a focused service-entry row,
          // otherwise move focus prev/next with wrap. Never dead.
          if (ev.key == nbt::ui::kNavLeft ||
              ev.key == nbt::ui::kNavRight) {
            const int delta = ev.key == nbt::ui::kNavRight ? 1 : -1;
            if (snap.screen == kOptions &&
                focus < view.items.count() &&
                (view.actions[focus] == kActSetBatch ||
                 view.actions[focus] == kActSetAutoSave ||
                 view.actions[focus] == kActSetFreeze ||
                 view.actions[focus] == kActSetUnits ||
                 view.actions[focus] == kActSetDmeMode)) {
              // Tilt left/right adjusts the focused setting in
              // that direction (push still cycles).
              apply_setting(view.actions[focus], delta, false);
              toast_until = now + 2500;
            } else if (snap.screen == kServiceEdit &&
                focus < view.items.count() &&
                view.actions[focus] == kActEditRow) {
              pthread_mutex_lock(&g_mu);
              service_draft_adjust(&g_state.service.draft,
                                   view.action_arg[focus], delta,
                                   false);
              pthread_mutex_unlock(&g_mu);
            } else if (page.slots()) {
              focus = delta > 0
                          ? (focus + 1) % page.slots()
                          : (focus + page.slots() - 1) % page.slots();
              page.focus = focus;
            }
          }
          break;
        case nbt::ui::Action::kDismiss:  // dialog dismissed = Cancel
          pthread_mutex_lock(&g_mu);
          g_state.pending_clear = -2;
          g_state.service.pending_delete = -1;
          pthread_mutex_unlock(&g_mu);
          break;
        case nbt::ui::Action::kAnswer: {  // 0 Cancel, 1 confirm
          const int pending = snap.pending_clear;
          const int pending_delete = snap.service.pending_delete;
          pthread_mutex_lock(&g_mu);
          g_state.pending_clear = -2;
          g_state.service.pending_delete = -1;
          pthread_mutex_unlock(&g_mu);
          if (pending_delete >= 0) {
            if (a.index == 1) {
              pthread_mutex_lock(&g_mu);
              const bool removed =
                  g_state.service.log.remove_at(pending_delete);
              const ServiceLog log_copy = g_state.service.log;
              g_state.screen = kService;
              pthread_mutex_unlock(&g_mu);
              const bool saved = removed &&
                  save_service_log(g_data_dir, log_copy);
              pthread_mutex_lock(&g_mu);
              snprintf(g_state.toast, sizeof(g_state.toast), "%s",
                       saved ? "Entry deleted"
                             : "Delete failed - log not saved");
              pthread_mutex_unlock(&g_mu);
              toast_until = now + 2500;
            }
          } else if (a.index == 1 && pending == -1) start_cmd(kCmdClearAll, 0);
          else if (a.index == 1 && pending <= -10)
            start_cmd(kCmdClearBatch, -10 - pending);
          else if (a.index == 1 && pending >= 0)
            start_cmd(kCmdClearOne, pending);
          break;
        }
        case nbt::ui::Action::kBack:
          if (snap.screen == kOptions) {
            pthread_mutex_lock(&g_mu);
            g_state.screen = snap.options_return;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kHome) {
            nbt::app::log_info("engine-codes exit: Back on home");
            quit = true;  // Back at the top level leaves the app
            lifecycle.request_stop();
          } else if (snap.screen == kWorking) g_cancel = true;
          else if (snap.screen == kDtc) {
            pthread_mutex_lock(&g_mu); g_state.screen = kDetail;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kSaved) {
            pthread_mutex_lock(&g_mu); g_state.screen = kHome;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kDetail || snap.screen == kSummary) {
            pthread_mutex_lock(&g_mu);
            g_state.screen = snap.screen == kDetail ? kList : kHome;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kBatch) {
            pthread_mutex_lock(&g_mu); g_state.screen = kBatches;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kServiceEdit) {
            pthread_mutex_lock(&g_mu); g_state.screen = kService;
            pthread_mutex_unlock(&g_mu);
          } else if (snap.screen == kList || snap.screen == kBatches ||
                     snap.screen == kService) {
            pthread_mutex_lock(&g_mu); g_state.screen = kHome;
            pthread_mutex_unlock(&g_mu);
          }
          break;
        case nbt::ui::Action::kHold:  // slow finger = tap (no hold menu)
        case nbt::ui::Action::kChoose: {
          if (a.index >= view.items.count()) break;
          const int act = view.actions[a.index];
          const int arg = view.action_arg[a.index];
          // Clears need the bridge diag channel; scan can retry.
          if (!snap.diag_available && !g_sim &&
              (act == kActClearAll || act == kActClearOne ||
               act == kActClearBatch)) {
            pthread_mutex_lock(&g_mu);
            snprintf(g_state.toast, sizeof(g_state.toast),
                     "No bridge diag channel");
            pthread_mutex_unlock(&g_mu);
            toast_until = now + 2500;
            break;
          }
          switch (act) {
            case kActScanAll: start_cmd(kCmdScanAll, 0); break;
            case kActViewList:
              pthread_mutex_lock(&g_mu); g_state.screen = kList;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActHome:
              pthread_mutex_lock(&g_mu); g_state.screen = kHome;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActClearAll:
              if (snap.engine.faulted_ecus() == 0) {
                pthread_mutex_lock(&g_mu);
                snprintf(g_state.toast, sizeof(g_state.toast),
                         "No faulted ECUs - scan first");
                pthread_mutex_unlock(&g_mu);
                toast_until = now + 2500;
              } else {
                pthread_mutex_lock(&g_mu); g_state.pending_clear = -1;
                pthread_mutex_unlock(&g_mu);
              }
              break;
            case kActEcu:
              pthread_mutex_lock(&g_mu);
              g_state.detail = arg; g_state.screen = kDetail;
              pthread_mutex_unlock(&g_mu);
              if (!snap.engine.r[arg].ident[0] &&
                  snap.engine.r[arg].state != kNotFitted)
                start_cmd(kCmdIdent, arg);
              break;
            case kActClearOne:
              if (snap.engine.r[arg].state == kNotFitted) {
                pthread_mutex_lock(&g_mu);
                snprintf(g_state.toast, sizeof(g_state.toast),
                         "DME2 not fitted - single DME");
                pthread_mutex_unlock(&g_mu);
                toast_until = now + 2500;
              } else {
                pthread_mutex_lock(&g_mu); g_state.pending_clear = arg;
                pthread_mutex_unlock(&g_mu);
              }
              break;
            case kActRescanOne: start_cmd(kCmdScanOne, arg); break;
            case kActCancelWork: g_cancel = true; break;
            case kActDtc:
              pthread_mutex_lock(&g_mu);
              g_state.dtc_ecu = snap.detail; g_state.dtc_index = arg;
              g_state.freeze[0]=0; g_state.screen = kDtc;
              pthread_mutex_unlock(&g_mu);
              if (snap.settings.freeze_frame)
                start_cmd(kCmdSnapshot, 0);
              break;
            case kActSaved:
              pthread_mutex_lock(&g_mu); g_state.screen = kSaved;
              g_state.saved_count = count_saved(g_data_dir);
              pthread_mutex_unlock(&g_mu); break;
            case kActSaveSnapshot: start_cmd(kCmdSave, 0); break;
            case kActBatches:
              pthread_mutex_lock(&g_mu); g_state.screen = kBatches;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActBatch:
              pthread_mutex_lock(&g_mu);
              g_state.batch = arg; g_state.screen = kBatch;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActScanBatch: start_cmd(kCmdScanBatch, arg); break;
            case kActClearBatch:
              if (snap.engine.batch_faulted(arg, snap.settings.batch_size) == 0) {
                pthread_mutex_lock(&g_mu);
                snprintf(g_state.toast, sizeof(g_state.toast),
                         "No faulted ECUs in batch %d - scan first",
                         arg + 1);
                pthread_mutex_unlock(&g_mu);
                toast_until = now + 2500;
              } else {
                pthread_mutex_lock(&g_mu);
                g_state.pending_clear = -10 - arg;
                pthread_mutex_unlock(&g_mu);
              }
              break;
            case kActService:
              pthread_mutex_lock(&g_mu);
              load_service_log(g_data_dir, &g_state.service.log);
              g_state.screen = kService;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActServiceRead: start_cmd(kCmdServiceRead, 0); break;
            case kActCbsItem:
              // Read-only here: no control permission in the
              // signed policy, so reset is not offered at all.
              pthread_mutex_lock(&g_mu);
              snprintf(g_state.toast, sizeof(g_state.toast),
                       "Reset is not in this build - service "
                       "read and log only");
              pthread_mutex_unlock(&g_mu);
              toast_until = now + 2500;
              break;
            case kActLogAdd: {
              pthread_mutex_lock(&g_mu);
              ServiceEntry& d = g_state.service.draft;
              d.init();
              const time_t now_t = time(NULL);
              struct tm tmv;
              if (localtime_r(&now_t, &tmv))
                strftime(d.date, sizeof(d.date), "%Y-%m-%d", &tmv);
              else
                snprintf(d.date, sizeof(d.date), "2026-01-01");
              d.km = g_state.service.log.count
                         ? g_state.service.log.entries[0].km : 0;
              snprintf(d.item, sizeof(d.item), "%s",
                       kServiceItems[0]);
              snprintf(d.notes, sizeof(d.notes), "%s",
                       kServiceNotes[0]);
              g_state.service.edit_index = -1;
              g_state.screen = kServiceEdit;
              pthread_mutex_unlock(&g_mu);
              break;
            }
            case kActLogEntry:
              if (arg < 0 || arg >= snap.service.log.count) break;
              pthread_mutex_lock(&g_mu);
              g_state.service.draft =
                  g_state.service.log.entries[arg];
              g_state.service.edit_index = arg;
              g_state.screen = kServiceEdit;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActEditRow: {
              int delta = 1;
              bool big = true;
              if (orig_key == nbt::ui::kNavTap ||
                  orig_key == nbt::ui::kNavHold) {
                for (int h = 0; h < view.hits.count; ++h) {
                  const mdeck::cards::Rect& r = view.hits.rects[h];
                  if (r.slot != static_cast<int>(a.index)) continue;
                  if (ev.x < r.x + r.w / 3) { delta = -1; big = false; }
                  else if (ev.x > r.x + 2 * r.w / 3) {
                    delta = 1; big = false;
                  }
                  break;
                }
              }
              pthread_mutex_lock(&g_mu);
              service_draft_adjust(&g_state.service.draft, arg,
                                   delta, big);
              pthread_mutex_unlock(&g_mu);
              break;
            }
            case kActEditSave: {
              pthread_mutex_lock(&g_mu);
              const ServiceEntry draft = g_state.service.draft;
              const int edit_index = g_state.service.edit_index;
              bool ok = service_date_valid(draft.date) &&
                        draft.item[0];
              if (ok && edit_index >= 0)
                ok = g_state.service.log.replace_at(edit_index,
                                                    draft);
              else if (ok)
                ok = g_state.service.log.add(draft);
              const ServiceLog log_copy = g_state.service.log;
              if (ok) g_state.screen = kService;
              pthread_mutex_unlock(&g_mu);
              const bool saved = ok &&
                  save_service_log(g_data_dir, log_copy);
              pthread_mutex_lock(&g_mu);
              snprintf(g_state.toast, sizeof(g_state.toast), "%s",
                       saved ? "Service entry saved"
                       : ok ? "Entry kept here, log file not saved"
                            : "Log full or date not valid");
              pthread_mutex_unlock(&g_mu);
              toast_until = now + 2500;
              nbt::app::log_info(
                  "engine-codes service log save edit=%d ok=%d "
                  "saved=%d entries=%d",
                  edit_index, ok ? 1 : 0, saved ? 1 : 0,
                  log_copy.count);
              break;
            }
            case kActEditDelete:
              if (snap.service.edit_index >= 0) {
                pthread_mutex_lock(&g_mu);
                g_state.service.pending_delete =
                    g_state.service.edit_index;
                pthread_mutex_unlock(&g_mu);
              }
              break;
            case kActEditCancel:
              pthread_mutex_lock(&g_mu);
              g_state.screen = kService;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActOptions:
              if (toggle_options(snap.screen)) toast_until = now + 2500;
              break;
            case kActSetBatch:
            case kActSetAutoSave:
            case kActSetFreeze:
            case kActSetUnits:
            case kActSetDmeMode:
              apply_setting(act);
              toast_until = now + 2500;
              break;
            case kActBack:  // Options "Done" row
              pthread_mutex_lock(&g_mu);
              g_state.screen = snap.options_return;
              pthread_mutex_unlock(&g_mu);
              break;
            case kActExit:  // Exit tile (touch tap or wheel + push)
              nbt::app::log_info("engine-codes exit: Exit tile");
              quit = true;
              lifecycle.request_stop();
              break;
            default: break;
          }
          break;
        }
        default: break;
      }
      // Rebuild for the next event in this batch.
      pthread_mutex_lock(&g_mu); snap = g_state; pthread_mutex_unlock(&g_mu);
      lifecycle.tick(now, NULL, NULL); // heartbeat before render
    view.build(snap, page, focus);
      page.focus = focus < page.slots() ? focus : 0;
      if (snap.pending_clear != last_pending) {
        dialog_focus = 0; last_pending = snap.pending_clear;
      }
      if (snap.service.pending_delete != last_service_dialog) {
        dialog_focus = 0;
        last_service_dialog = snap.service.pending_delete;
      }
      if (page.dialog) page.dialog->focus = dialog_focus;
    }

    pthread_mutex_lock(&g_mu); snap = g_state; pthread_mutex_unlock(&g_mu);
    if (snap.toast[0] && toast_until == 0) toast_until = now + 3500;
    if (toast_until && now > toast_until) {
      pthread_mutex_lock(&g_mu); g_state.toast[0] = 0;
      pthread_mutex_unlock(&g_mu);
      toast_until = 0;
      snap.toast[0] = 0;
    }
    lifecycle.tick(now, NULL, NULL); // heartbeat before render
    view.build(snap, page, focus);
    if (focus >= page.slots() && page.slots()) focus = page.slots() - 1;
    page.focus = focus;
    if (page.dialog) page.dialog->focus = dialog_focus;
    char status[25];
    if (snap.working)
      snprintf(status, sizeof(status), "%s %d/%d", snap.work_phase,
               snap.work_done, snap.work_total);
    else if (!snap.diag_available)
      snprintf(status, sizeof(status), "No diag");
    else
      snprintf(status, sizeof(status), "%d faulted",
               snap.engine.faulted_ecus());
    bool settings_changed = false;
    lifecycle.tick(now, status, &settings_changed);
    if (settings_changed) reconcile_live_settings(lifecycle, true);
    window.show(page, now);
    window.wait(100);
  }
  g_quit = true;
  g_cancel = true;
  if (have_worker) { nbt::app::Lifecycle::Beat beat(lifecycle); pthread_join(th, NULL); }
  g_lifecycle = NULL;
  window.close();
  lifecycle.close_fds();
  return 0;
}
