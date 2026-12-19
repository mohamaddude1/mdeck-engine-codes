// SPDX-License-Identifier: MPL-2.0
/* Core tests: registry exactness, scan classification, parked gate,
 * mandatory re-read after every clear, clear-all summary/abort rules. */
#include <stdio.h>
#include <string.h>
#include "../src/mock.hpp"

using namespace mdeck::clear;
static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
  printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

static int index_of(uint8_t addr) {
  for (int i = 0; i < kEcuCount; ++i) if (kEcus[i].addr == addr) return i;
  return -1;
}

int main() {
  // Registry: exactly 36, twin DME separate, KAFAS 0x5D (never 0x50),
  // BDC 0x40, FLM 0x43/0x44, no duplicates.
  CHECK(kEcuCount == 36);
  CHECK(index_of(0x12) == 0 && index_of(0x13) == 1);
  CHECK(index_of(0x5D) >= 0 && index_of(0x50) == -1);
  CHECK(index_of(0x40) >= 0 && index_of(0x43) >= 0 && index_of(0x44) >= 0);
  CHECK(index_of(0x63) >= 0 && index_of(0x60) >= 0);
  for (int i = 0; i < kEcuCount; ++i)
    for (int j = i + 1; j < kEcuCount; ++j)
      CHECK(kEcus[i].addr != kEcus[j].addr);

  // Scan the demo car.
  MockTransport mock;
  Engine e; e.init();
  CHECK(active_count() == 12);  // bridge policy subset only
  CHECK(scan_all(mock, e, NULL, NULL, NULL) == 12);
  CHECK(e.scanned_once);
  CHECK(e.r[index_of(0x12)].state == kFaulted);
  CHECK(e.r[index_of(0x12)].code_count == 3);
  CHECK(e.r[index_of(0x13)].code_count == 1);
  CHECK(e.r[index_of(0x40)].code_count == 2);
  CHECK(e.r[index_of(0x5D)].code_count == 1);
  CHECK(e.r[index_of(0x43)].state == kNotScanned);  // outside policy
  CHECK(strstr(mock.log, "codes:43") == NULL);     // never asked
  CHECK(e.r[index_of(0x18)].state == kClean);
  CHECK(e.faulted_ecus() == 4 && e.faulted_codes() == 7);
  CHECK(e.no_answer() == 0);
  CHECK(bridge_covers(0x01) && !bridge_can_clear(0x01));  // codes-only
  CHECK(bridge_can_clear(0x12) && !bridge_covers(0x43));
  // Service (beta) policy: 60 read-only, 63 codes-only now,
  // 22 dropped, read on 12/29/60 only.
  CHECK(bridge_covers(0x60) && !bridge_can_codes(0x60) &&
        bridge_can_read(0x60));
  CHECK(bridge_can_read(0x12) && bridge_can_read(0x29) &&
        !bridge_can_read(0x63) && !bridge_can_clear(0x63));
  CHECK(!bridge_covers(0x22));

  // Ident read (policy read) sanitizes to printable.
  CHECK(read_ident(mock, e, 0));
  CHECK(strcmp(e.r[0].ident, "MOCK-PART-0001") == 0);

  // Clear-all: verified DME-R + BDC, still DME-L, no-answer KAFAS.
  mock.log[0] = 0;
  const ClearSummary s = clear_faulted(mock, e, NULL, NULL, NULL);
  CHECK(s.attempted == 4 && s.verified == 2 && s.still == 1);
  CHECK(s.no_answer == 1 && s.not_parked == 0 && s.not_attempted == 0);
  CHECK(e.r[index_of(0x12)].state == kCleared);
  CHECK(e.r[index_of(0x40)].state == kCleared);
  CHECK(e.r[index_of(0x13)].state == kStillFaulted);
  CHECK(e.r[index_of(0x13)].code_count == 1);
  CHECK(e.r[index_of(0x5D)].state == kClearNoAnswer);
  // Mandatory re-read: every clear:XX is immediately followed by codes:XX.
  {
    const char* p = mock.log;
    int clears = 0;
    while ((p = strstr(p, "clear:")) != NULL) {
      char want[32];
      snprintf(want, sizeof(want), "clear:%.2s;codes:%.2s;", p + 6, p + 6);
      CHECK(strncmp(p, want, strlen(want)) == 0);
      ++clears; p += 6;
    }
    CHECK(clears == 4);
  }
  // Clean / no-answer ECUs were never cleared.
  CHECK(strstr(mock.log, "clear:18") == NULL);

  // Not parked: first clear refused by manager, rest not attempted,
  // re-read still happened, states stay faulted (nothing claimed cleared).
  {
    MockTransport m; m.parked = false;
    Engine e2; e2.init(); scan_all(m, e2, NULL, NULL, NULL);
    m.log[0] = 0;
    const ClearSummary s2 = clear_faulted(m, e2, NULL, NULL, NULL);
    CHECK(s2.not_parked == 1 && s2.attempted == 1);
    CHECK(s2.not_attempted == 3 && s2.verified == 0);
    CHECK(e2.r[0].state == kFaulted && e2.r[0].code_count == 3);
    CHECK(strstr(m.log, "clear:12;codes:12;") != NULL);
    CHECK(strstr(m.log, "clear:13") == NULL);
  }

  // Per-ECU clear with ECU NRC: outcome NRC, re-read classifies state.
  {
    MockTransport m;
    m.script[0x12].clear_nrc = 0x22;
    Engine e3; e3.init(); scan_all(m, e3, NULL, NULL, NULL);
    CHECK(clear_one(m, e3, 0) == kClearNrc);
    CHECK(e3.r[0].nrc == 0x22 || e3.r[0].state == kClean);
  }
  // Refused (policy) and busy clears still re-read, stay faulted.
  {
    MockTransport m;
    m.script[0x12].clear_status = kRefused;
    m.script[0x13].clear_status = kBusy;
    Engine e4; e4.init(); scan_all(m, e4, NULL, NULL, NULL);
    CHECK(clear_one(m, e4, 0) == kClearRefused);
    CHECK(e4.r[0].state == kFaulted);
    CHECK(clear_one(m, e4, 1) == kClearBusy);
    // Clear no-retransmit: exactly one clear frame per ECU per
    // attempt, even when the re-read gets no answer (KAFAS demo).
    { MockTransport m9; Engine e9; e9.init(); scan_all(m9,e9,NULL,NULL,NULL);
      clear_one(m9, e9, index_of(0x5D));
      int clears=0; const char*q=m9.log;
      while((q=strstr(q,"clear:5D;"))){++clears;q+=9;}
      CHECK(clears==1); }
    CHECK(e4.r[1].state == kFaulted);
  }
  // Malformed codes payload (not a multiple of 4) is an error, not clean.
  {
    Result r; r.reset(); const uint8_t bad[3] = {1, 2, 3};
    apply_codes(r, kOk, bad, 3, 0, false);
    CHECK(r.state == kErrorState);
    Result r2; r2.reset(); apply_codes(r2, kOk, bad, 0, 0x31, false);
    CHECK(r2.state == kErrorState && r2.nrc == 0x31);
    Result r3; r3.reset(); apply_codes(r3, kNoRoute, bad, 0, 0, true);
    CHECK(r3.state == kClearNoAnswer);
  }
  // Cancel between ECUs stops the scan; scanned_once stays false.
  {
    struct Stop { static bool fn(void*) { return true; } };
    MockTransport m; Engine e5; e5.init();
    CHECK(scan_all(m, e5, NULL, NULL, &Stop::fn) == 0);
    CHECK(!e5.scanned_once);
  }
  // Batches: the 12 covered ECUs are one batch at size 12; smaller
  // editable sizes split them (6 = two batches of 6).
  {
    CHECK(kBatchSize == 12 && kBatchCount == 1);
    CHECK(batch_of_index(index_of(0x12)) == 0);
    CHECK(batch_of_index(index_of(0x63)) == 0);
    CHECK(batch_of_index(index_of(0x0D)) == -1);  // outside subset
    MockTransport m; Engine e6; e6.init();
    CHECK(scan_batch(m, e6, 0, NULL, NULL, NULL) == 12);
    CHECK(e6.batch_scanned(0) == 12);
    CHECK(e6.batch_faulted(0) == 4);
    const ClearSummary sb = clear_faulted(m, e6, NULL, NULL, NULL, 0);
    CHECK(sb.attempted == 4 && sb.verified == 2 && sb.still == 1);
    CHECK(sb.no_answer == 1);  // KAFAS re-read silent
  }
  {
    MockTransport m; Engine e7; e7.init();
    CHECK(scan_batch(m, e7, 0, NULL, NULL, NULL, 6) == 6);
    CHECK(e7.batch_scanned(0, 6) == 6 && e7.batch_scanned(1, 6) == 0);
    CHECK(scan_batch(m, e7, 1, NULL, NULL, NULL, 6) == 6);
    CHECK(e7.faulted_ecus() == 4);
    const ClearSummary s6 =
        clear_faulted(m, e7, NULL, NULL, NULL, 0, 6);
    CHECK(s6.attempted == 2);  // 12, 13 in first 6 (40 is 7th)
    CHECK(e7.r[index_of(0x5D)].state == kFaulted);  // batch 2 untouched
  }
  // --- Single/twin DME auto compatibility (v0.6.0) ---
  // Auto + DME2 silent + DME1 answering: 3 DME2 probes, one DME1
  // confirmation re-read, then NOT FITTED / single layout. Excluded
  // from fault and no-answer counts and from clear-all/per-ECU clear.
  {
    MockTransport m; m.single_dme();
    Engine e8; e8.init();
    CHECK(e8.dme_mode == kDmeAuto && !e8.single_dme());
    CHECK(scan_all(m, e8, NULL, NULL, NULL) == 12);
    CHECK(e8.r[index_of(0x13)].state == kNotFitted);
    CHECK(e8.single_dme());
    CHECK(strcmp(e8.dme_layout_label(), "single") == 0);
    char lbl[40];
    CHECK(strcmp(state_label(e8.r[index_of(0x13)], lbl, sizeof(lbl)),
                 "Not fitted") == 0);
    CHECK(e8.faulted_ecus() == 3);        // 12, 40, 5D (no 13)
    CHECK(e8.no_answer() == 0);
    // Exactly 3 probes of 13, then the DME1 confirmation codes:12.
    CHECK(strstr(m.log, "codes:13;codes:13;codes:13;codes:12;") != NULL);
    CHECK(strstr(m.log, "codes:13;codes:13;codes:13;codes:13") == NULL);
    // Clear-all never touches DME2; summary reports it not fitted.
    m.log[0] = 0;
    const ClearSummary ss = clear_faulted(m, e8, NULL, NULL, NULL);
    CHECK(ss.attempted == 3 && ss.not_fitted == 1);
    CHECK(strstr(m.log, "clear:13") == NULL);
    CHECK(e8.r[index_of(0x13)].state == kNotFitted);
    // Per-ECU clear and ident on DME2 send nothing.
    m.log[0] = 0;
    CHECK(clear_one(m, e8, index_of(0x13)) == kClearNotAttempted);
    CHECK(!read_ident(m, e8, index_of(0x13)));
    CHECK(m.log[0] == 0);
    // Batch clear scope: DME2 is in batch 1 only.
    Engine e8b; e8b.init();
    MockTransport mb; mb.single_dme();
    scan_batch(mb, e8b, 0, NULL, NULL, NULL);
    CHECK(e8b.r[index_of(0x13)].state == kNotFitted);
    CHECK(e8b.batch_faulted(0) == 3);     // 12 + 40 + 5D
    const ClearSummary sb1 =
        clear_faulted(mb, e8b, NULL, NULL, NULL, 1, 6);
    CHECK(sb1.not_fitted == 0);           // batch 2 of 6: no DME2
  }
  // Auto + both DMEs silent: route unproven, both stay No answer,
  // no retries, no single verdict.
  {
    MockTransport m; m.single_dme();
    m.script[0x12].scan_status = kTimeout;
    m.script[0x12].reread_status = kTimeout;
    Engine e9; e9.init();
    scan_all(m, e9, NULL, NULL, NULL);
    CHECK(e9.r[index_of(0x12)].state == kNoAnswer);
    CHECK(e9.r[index_of(0x13)].state == kNoAnswer);
    CHECK(!e9.single_dme());
    CHECK(strcmp(e9.dme_layout_label(), "unknown") == 0);
    CHECK(strstr(m.log, "codes:13;codes:13") == NULL);  // one probe
  }
  // Auto + DME2 answers (demo car): twin layout, normal fault counts.
  {
    MockTransport m; Engine e10; e10.init();
    scan_all(m, e10, NULL, NULL, NULL);
    CHECK(e10.dme_layout == kDmeLayoutTwin && !e10.single_dme());
    CHECK(e10.r[index_of(0x13)].state == kFaulted);
  }
  // Twin mode forces DME2 expected: one probe, silence = No answer.
  {
    MockTransport m; m.single_dme();
    Engine e11; e11.init(); apply_dme_mode(e11, kDmeTwin);
    scan_all(m, e11, NULL, NULL, NULL);
    CHECK(e11.r[index_of(0x13)].state == kNoAnswer);
    CHECK(!e11.single_dme());
    CHECK(strstr(m.log, "codes:13;codes:13") == NULL);
    CHECK(e11.no_answer() == 1);          // DME2 only
  }
  // Single mode: DME2 marked at once, never probed (no timeout paid),
  // even before any scan; leaving Single forgets the verdict.
  {
    MockTransport m;  // demo car: DME2 would answer if probed
    Engine e12; e12.init(); apply_dme_mode(e12, kDmeSingle);
    CHECK(e12.r[index_of(0x13)].state == kNotFitted);
    CHECK(e12.single_dme());
    scan_all(m, e12, NULL, NULL, NULL);
    CHECK(strstr(m.log, "codes:13") == NULL);
    CHECK(e12.faulted_ecus() == 3 && e12.no_answer() == 0);
    apply_dme_mode(e12, kDmeAuto);
    CHECK(e12.r[index_of(0x13)].state == kNotScanned);
    CHECK(!e12.single_dme());
    scan_one(m, e12, index_of(0x13));     // Auto probes again: twin
    CHECK(e12.r[index_of(0x13)].state == kFaulted);
    CHECK(e12.dme_layout == kDmeLayoutTwin);
  }
  // Auto retry then answer: DME2 silent twice, answers on probe 3.
  {
    struct Flaky : MockTransport {
      int dme2_calls;
      Flaky() : dme2_calls(0) {}
      int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
                size_t* size, uint8_t* nrc) {
        if (ecu == 0x13 && ++dme2_calls <= 2) {
          note("codes", ecu); *size = 0; *nrc = 0; return kTimeout;
        }
        return MockTransport::codes(ecu, mask, out, cap, size, nrc);
      }
    } m;
    Engine e13; e13.init();
    scan_all(m, e13, NULL, NULL, NULL);
    CHECK(m.dme2_calls == 3);
    CHECK(e13.r[index_of(0x13)].state == kFaulted);
    CHECK(e13.dme_layout == kDmeLayoutTwin);
  }
  // Auto, DME2 silent but DME1 confirmation re-read also silent
  // (route died): unknown, DME2 stays No answer, DME1 result kept.
  {
    struct Dies : MockTransport {
      int dme1_calls;
      Dies() : dme1_calls(0) { single_dme(); }
      int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
                size_t* size, uint8_t* nrc) {
        if (ecu == 0x12 && ++dme1_calls > 1) {
          note("codes", ecu); *size = 0; *nrc = 0; return kNoRoute;
        }
        return MockTransport::codes(ecu, mask, out, cap, size, nrc);
      }
    } m;
    Engine e14; e14.init();
    scan_all(m, e14, NULL, NULL, NULL);
    CHECK(e14.r[index_of(0x13)].state == kNoAnswer);
    CHECK(!e14.single_dme());
    CHECK(e14.r[index_of(0x12)].state == kFaulted);  // not overwritten
    CHECK(e14.r[index_of(0x12)].code_count == 3);
  }
  // DME2 alone before DME1 ever answered: no verdict, one probe.
  {
    MockTransport m; m.single_dme();
    Engine e15; e15.init();
    scan_one(m, e15, index_of(0x13));
    CHECK(e15.r[index_of(0x13)].state == kNoAnswer);
    CHECK(!e15.single_dme());
  }

  // Retry pass: an ECU silent on the first pass but awake on the
  // second is read in the same scan (bus wake), and the answered
  // count reports X/12 honestly.
  {
    struct Wakes : MockTransport {
      int seen[256];
      Wakes() { memset(seen, 0, sizeof(seen)); }
      int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
                size_t* size, uint8_t* nrc) {
        if (ecu == 0x29 && ++seen[ecu] == 1) return kTimeout;
        if (ecu == 0x21) return kTimeout;  // stays silent
        return MockTransport::codes(ecu, mask, out, cap, size, nrc);
      }
    } m;
    Engine e; e.init();
    CHECK(scan_all(m, e, NULL, NULL, NULL) == 12);
    CHECK(e.r[index_of(0x29)].state == kClean);   // retry pass read it
    CHECK(m.seen[0x29] == 2);
    CHECK(e.r[index_of(0x21)].state == kNoAnswer);
    CHECK(e.answered() == 11);
  }
  // Busy NRC 0x21 is retried inside scan_one, not recorded as error.
  {
    struct Busy : MockTransport {
      int n;
      Busy() : n(0) {}
      int codes(uint8_t ecu, uint8_t mask, uint8_t* out, size_t cap,
                size_t* size, uint8_t* nrc) {
        if (ecu == 0x18 && ++n < 3) { *size = 0; *nrc = 0x21; return kOk; }
        return MockTransport::codes(ecu, mask, out, cap, size, nrc);
      }
    } m;
    Engine e; e.init();
    scan_one(m, e, index_of(0x18));
    CHECK(e.r[index_of(0x18)].state == kClean);
    CHECK(m.n == 3);
  }

  // Fail-closed parked gate (v0.6.2): only a fresh speed 0 AND
  // gear P/N allows a clear; unknown/missing/moving all block.
  {
    Parked pk;
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":3}", &pk);
    CHECK(pk.clear_allowed());                    // 0 + P
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":1}", &pk);
    CHECK(pk.clear_allowed());                    // 0 + N
    parked_from_car_data("{\"speedActual\":0}", NULL, &pk);
    CHECK(!pk.clear_allowed());                   // gear unknown
    parked_from_car_data(NULL, "{\"gear\":3}", &pk);
    CHECK(!pk.clear_allowed());                   // speed unknown
    parked_from_car_data(NULL, NULL, &pk);
    CHECK(!pk.clear_allowed());                   // no car-data
    parked_from_car_data("{\"speedActual\":65535}", "{\"gear\":3}", &pk);
    CHECK(!pk.clear_allowed());                   // unavailable
    parked_from_car_data("{\"speedActual\":1}", "{\"gear\":3}", &pk);
    CHECK(!pk.clear_allowed() && pk.known_moving());
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":2}", &pk);
    CHECK(!pk.clear_allowed());                   // reverse
    parked_from_car_data("{\"speedActual\":0}", "{\"gear\":5}", &pk);
    CHECK(!pk.clear_allowed());                   // gear 1
    parked_from_car_data("garbage", "garbage", &pk);
    CHECK(!pk.clear_allowed());
  }

  if (failures) { printf("%d FAILURES\n", failures); return 1; }
  printf("all clear-codes core tests passed\n");
  return 0;
}
