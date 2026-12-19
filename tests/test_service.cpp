// SPDX-License-Identifier: MPL-2.0
/* Service (beta) tests: CBS parse/format, manual log
 * parse/serialize/presets/date/km stepping, mock read. */
#include <stdio.h>
#include <string.h>
#include "service.hpp"
#include "mock.hpp"

using namespace mdeck::clear;
static int failures = 0;
#define CHECK(cond)                                                     \
  do {                                                                  \
    if (!(cond)) {                                                      \
      printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond);             \
      ++failures;                                                       \
    }                                                                   \
  } while (0)

int main() {
  // Parse: oil 1200 x10km, due 03/2027 shown, avail 80, count 3.
  const uint8_t reply[] = {0x62, 0x10, 0x01,
                           0x01, 0x04, 0xB0, 0x01, 0x03, 80, 0xFF,
                           0x13, 27, 0xFF, 0, 0,
                           0x03, 0x00, 180, 0x02, 0x22, 0xFF, 12,
                           0x0C, 26, 6, 0, 0,
                           0x99, 0x00};  // ragged tail ignored
  CbsItem items[8];
  const int n = cbs_parse(0x12, reply, sizeof(reply), items, 8);
  CHECK(n == 2);
  CHECK(items[0].id == 0x01 && items[0].value == 1200 &&
        items[0].unit == 1 && items[0].count == 3 &&
        items[0].avail == 80 && items[0].month == 3 &&
        items[0].year == 2027 && items[0].shown &&
        items[0].forecast_km == -1);
  CHECK(items[1].unit == 2 && items[1].count == 2 &&  // low 5 bits
        items[1].avail == 0xFF && items[1].forecast_km == 12000 &&
        items[1].forecast_months == 6);
  const uint8_t bad[] = {0x62, 0x10, 0x02, 0};
  CHECK(cbs_parse(0x60, bad, sizeof(bad), items, 8) == -1);
  char buf[64];
  cbs_format_remaining(items[0], buf, sizeof(buf));
  CHECK(!strcmp(buf, "12,000 km left"));
  cbs_format_remaining(items[1], buf, sizeof(buf));
  CHECK(!strcmp(buf, "180 days left"));
  cbs_format_due(items[0], buf, sizeof(buf));
  CHECK(!strcmp(buf, "due 03/2027"));
  CHECK(cbs_owner(0x01) == 0x12 && cbs_owner(0x0D) == 0x12 &&
        cbs_owner(0x02) == 0x29 && cbs_owner(0x06) == 0x29 &&
        cbs_owner(0x03) == 0x60 && cbs_owner(0x23) == 0x60);
  // Manual log: parse tolerant, newest first, round-trip.
  ServiceLog log;
  const char* tsv =
      "2026-01-05\t60000\tEngine oil\tDIY\n"
      "garbage line\n"
      "2026-13-40\t1\tEngine oil\tDone\n"
      "2026-06-01\t67000\tFront brake pads\tIndependent\n"
      "2025-12-31\t59000\tTyres\t\n";
  CHECK(service_log_parse(tsv, &log) == 3);
  CHECK(log.count == 3 &&
        !strcmp(log.entries[0].item, "Front brake pads") &&
        log.entries[0].km == 67000 &&
        !strcmp(log.entries[2].date, "2025-12-31"));
  char out[4096];
  CHECK(service_log_serialize(log, out, sizeof(out)) > 0);
  ServiceLog log2;
  CHECK(service_log_parse(out, &log2) == 3);
  CHECK(!strcmp(log2.entries[0].notes, "Independent"));
  // Edit + delete.
  ServiceEntry e = log.entries[0];
  e.km = 67100;
  CHECK(log.replace_at(0, e) && log.entries[0].km == 67100);
  CHECK(log.remove_at(0) && log.count == 2);
  CHECK(!log.remove_at(9));

  // Date stepping across month/year/leap ends.
  char date[11] = "2026-12-31";
  service_date_add(date, 1);
  CHECK(!strcmp(date, "2027-01-01"));
  service_date_add(date, -1);
  CHECK(!strcmp(date, "2026-12-31"));
  char leap[11] = "2028-02-28";
  service_date_add(leap, 1);
  CHECK(!strcmp(leap, "2028-02-29"));
  CHECK(service_date_valid("2028-02-29"));
  CHECK(!service_date_valid("2026-02-29"));
  CHECK(!service_date_valid("17-12-2026"));

  // Editor adjust: presets cycle/wrap, date/km steps + clamps.
  ServiceEntry d;
  d.init();
  snprintf(d.date, sizeof(d.date), "2026-12-17");
  snprintf(d.item, sizeof(d.item), "Engine oil");
  snprintf(d.notes, sizeof(d.notes), "Done");
  d.km = 67000;
  service_draft_adjust(&d, 0, 1, false);
  CHECK(!strcmp(d.item, "Oil filter"));
  service_draft_adjust(&d, 0, -1, false);
  service_draft_adjust(&d, 0, -1, false);
  CHECK(!strcmp(d.item, "Other"));  // wrapped
  service_draft_adjust(&d, 1, 1, false);
  CHECK(!strcmp(d.date, "2026-12-18"));
  service_draft_adjust(&d, 1, 1, true);  // push +30d
  CHECK(!strcmp(d.date, "2027-01-17"));
  service_draft_adjust(&d, 2, 1, false);
  CHECK(d.km == 67100);
  service_draft_adjust(&d, 2, 1, true);  // push +1000
  CHECK(d.km == 68100);
  d.km = 50;
  service_draft_adjust(&d, 2, -1, false);
  CHECK(d.km == 0);  // clamped
  service_draft_adjust(&d, 3, 1, true);
  CHECK(!strcmp(d.notes, "Dealer"));

  // File save/load round-trip in a temp dir.
  {
    ServiceLog fl;
    fl.init();
    ServiceEntry fe;
    fe.init();
    snprintf(fe.date, sizeof(fe.date), "2026-12-17");
    fe.km = 67000;
    snprintf(fe.item, sizeof(fe.item), "Engine oil");
    snprintf(fe.notes, sizeof(fe.notes), "DIY");
    CHECK(fl.add(fe));
    CHECK(save_service_log("/tmp", fl));
    ServiceLog back;
    CHECK(load_service_log("/tmp", &back));
    CHECK(back.count == 1 && back.entries[0].km == 67000);
    remove("/tmp/service-log.tsv");
    CHECK(!load_service_log("/tmp", &back) && back.count == 0);
  }

  // Mock read all owners (read-only Service beta).
  {
    MockTransport mock;
    ServiceState svc;
    svc.init();
    CHECK(service_read_all(mock, &svc) == 7);
    CHECK(svc.owner_status[0] == kOk &&
          svc.owner_status[1] == kOk &&
          svc.owner_status[2] == kOk);
    int oil = -1, mot = -1;
    for (int i = 0; i < svc.item_count; ++i) {
      if (svc.items[i].id == 0x01) oil = i;
      if (svc.items[i].id == 0x20) mot = i;
    }
    CHECK(oil >= 0 && mot >= 0);
    CHECK(svc.items[oil].avail == 80 &&
          svc.items[oil].count == 3);
  }

  if (failures) {
    printf("service: %d FAILURES\n", failures);
    return 1;
  }
  printf("service: all checks pass\n");
  return 0;
}
