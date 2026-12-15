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
  CHECK(scan_all(mock, e, NULL, NULL, NULL) == 36);
  CHECK(e.scanned_once);
  CHECK(e.r[index_of(0x12)].state == kFaulted);
  CHECK(e.r[index_of(0x12)].code_count == 3);
  CHECK(e.r[index_of(0x13)].code_count == 1);
  CHECK(e.r[index_of(0x40)].code_count == 2);
  CHECK(e.r[index_of(0x5D)].code_count == 1);
  CHECK(e.r[index_of(0x43)].state == kNoAnswer);   // silence != absent
  CHECK(e.r[index_of(0x18)].state == kClean);
  CHECK(e.faulted_ecus() == 4 && e.faulted_codes() == 7);
  CHECK(e.no_answer() == 1);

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
  CHECK(strstr(mock.log, "clear:43") == NULL);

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
  // Batches of 12: 12+12+12=36, per-batch scan and clear.
  {
    CHECK(kBatchSize == 12 && kBatchCount == 3);
    CHECK(batch_of_index(index_of(0x12)) == 0);
    CHECK(batch_of_index(index_of(0x63)) == 1);
    CHECK(batch_of_index(index_of(0x0D)) == 2);
    MockTransport m; Engine e6; e6.init();
    CHECK(scan_batch(m, e6, 0, NULL, NULL, NULL) == 12);
    CHECK(e6.batch_scanned(0) == 12 && e6.batch_scanned(1) == 0);
    CHECK(e6.batch_faulted(0) == 3);  // 12, 13, 40 in batch 1
    CHECK(scan_batch(m, e6, 1, NULL, NULL, NULL) == 12);
    CHECK(scan_batch(m, e6, 2, NULL, NULL, NULL) == 12);
    CHECK(e6.batch_faulted(1) == 1);  // KAFAS 5D
    CHECK(e6.faulted_ecus() == 4);
    const ClearSummary sb = clear_faulted(m, e6, NULL, NULL, NULL, 0);
    CHECK(sb.attempted == 3 && sb.verified == 2 && sb.still == 1);
    CHECK(e6.r[index_of(0x5D)].state == kFaulted);  // batch 2 untouched
    const ClearSummary sb2 = clear_faulted(m, e6, NULL, NULL, NULL, 1);
    CHECK(sb2.attempted == 1 && sb2.no_answer == 1);
  }
  // Editable batch size (Options): 18 = 2 batches, 6 = 6 batches.
  {
    MockTransport m; Engine e7; e7.init();
    CHECK(scan_batch(m, e7, 0, NULL, NULL, NULL, 18) == 18);
    CHECK(e7.batch_scanned(0, 18) == 18 && e7.batch_scanned(1, 18) == 0);
    CHECK(scan_batch(m, e7, 1, NULL, NULL, NULL, 18) == 18);
    CHECK(e7.faulted_ecus() == 4);
    const ClearSummary s18 =
        clear_faulted(m, e7, NULL, NULL, NULL, 0, 18);
    CHECK(s18.attempted == 3);  // KAFAS (index 18) is batch 2 of 18
    CHECK(e7.r[index_of(0x5D)].state == kFaulted);
    CHECK(batch_of_index(index_of(0x0D), 6) == 5);
    CHECK(batch_of_index(index_of(0x0D), 36) == 0);
  }
  if (failures) { printf("%d FAILURES\n", failures); return 1; }
  printf("all clear-codes core tests passed\n");
  return 0;
}
