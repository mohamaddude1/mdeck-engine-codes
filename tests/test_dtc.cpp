// SPDX-License-Identifier: MPL-2.0
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "dtc.hpp"
#include "mock.hpp"
using namespace mdeck::clear;
int main(){
  assert(status_pill(0x8D)==kPillActive);
  assert(status_pill(0x0C)==kPillShadow);
  assert(status_pill(0x10)==kPillHistoric);
  uint8_t c[3]={0x12,0x03,0x08}; const KnownDtc*k=known_dtc(c);
  assert(k&&k->verified&&!strcmp(k->obd,"P0299"));
  uint8_t c2[3]={0x11,0xA0,0x02}; assert(known_dtc(c2)->verified);
  assert(!strcmp(subsystem_label(0x12),"Charge-air / turbo / wastegate"));
  assert(!strcmp(failure_label(0x08),"Below lower limit"));
  MockTransport m; Engine e; e.init(); scan_all(m,e,NULL,NULL,NULL);
  assert(e.r[0].stored==3 && e.r[0].codes[0][0]==0x12);
  char buf[8192]; int n=serialize_session(buf,sizeof(buf),e,"2026-12-15T00:00:00Z",-1,"scan");
  assert(n>0 && strstr(buf,"120308") && strstr(buf,"ACTIVE / MIL"));
  assert(save_snapshot("/tmp",e,"2026-12-15T00:00:00Z",-1,"scan"));
  assert(save_snapshot("/tmp",e,"2026-12-15T00:01:00Z",-1,"after-clear"));
  assert(count_saved("/tmp")>=2);
  // Log rotation: store stays bounded at newest 20 sessions.
  for(int i=0;i<25;++i)
    assert(save_snapshot("/tmp",e,"2026-12-15T01:00:00Z",-1,"scan"));
  assert(count_saved("/tmp")==20);
  // CC0 generic-OBD causes for the mapped codes only.
  const ObdCc0* cc0 = obd_cc0("P0299");
  assert(cc0 && strstr(cc0->title, "Underboost"));
  assert(strstr(cc0->cause1, "charge air"));
  assert(obd_cc0("P0300") && obd_cc0("P0087") && obd_cc0("U0100"));
  assert(!obd_cc0("P1234") && !obd_cc0(NULL));
  // User-supplied TSV pattern (bring your own data): ECU-scoped + any-ECU, comments and
  // malformed lines skipped, later entry wins.
  assert(catalog_count() == 0);
  int added = parse_catalog_text(
      "# comment\n"
      "12:120308\tExternal title\tCause A; Cause B\n"
      "11A002\tAny-ECU title\t\n"
      "garbage line\n"
      "ZZZZZZ\tBad hex\tx\n"
      "12:120308\tLater wins\tCause C\n");
  assert(added == 3 && catalog_count() == 3);
  const CatalogEntry* cat = catalog_lookup(0x12, c);
  assert(cat && !strcmp(cat->title, "Later wins"));
  assert(!catalog_lookup(0x13, c));  // ECU-scoped to 0x12
  uint8_t c3[3] = {0x11, 0xA0, 0x02};
  assert(catalog_lookup(0x13, c3) &&
         !strcmp(catalog_lookup(0x13, c3)->title, "Any-ECU title"));
  assert(load_catalog_dirs("", "/tmp/mdeck-no-such-dir-xyz") == 3);
  // No bundled catalogue: an unknown code has no title until the
  // user supplies one via dtc-catalog.tsv (above).
  uint8_t zgw[3] = {0xCD, 0x06, 0x00};
  assert(!catalog_lookup(0x10, zgw));
  assert(!strcmp(subsystem_label(0xCD), "Subsystem (see service text)"));
  printf("dtc tests OK\n"); return 0;
}
