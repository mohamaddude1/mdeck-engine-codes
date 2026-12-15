// SPDX-License-Identifier: MPL-2.0
/* Options settings tests: defaults, cycle, persist round-trip,
 * tolerant parse, batch maths for every size, units conversion. */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include "../src/settings.hpp"

using namespace mdeck::clear;
static int failures = 0;
#define CHECK(cond) do { if (!(cond)) { \
  printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #cond); ++failures; } } while (0)

int main() {
  Settings s;
  s.defaults();
  CHECK(s.batch_size == 12 && s.auto_save && s.freeze_frame);
  CHECK(s.units == kUnitsMetric);
  CHECK(s.dme_mode == kDmeAuto);  // default: auto-detect single/twin
  CHECK(next_dme_mode(kDmeAuto) == kDmeTwin);
  CHECK(next_dme_mode(kDmeTwin) == kDmeSingle);
  CHECK(next_dme_mode(kDmeSingle) == kDmeAuto);
  CHECK(!strcmp(dme_mode_label(kDmeAuto), "Auto"));
  CHECK(!strcmp(dme_mode_label(kDmeTwin), "Twin"));
  CHECK(!strcmp(dme_mode_label(kDmeSingle), "Single"));

  // Push-to-cycle walks every size and wraps back to 6.
  CHECK(next_batch_size(6) == 9 && next_batch_size(9) == 12);
  CHECK(next_batch_size(12) == 18 && next_batch_size(18) == 36);
  CHECK(next_batch_size(36) == 6 && next_batch_size(7) == 12);

  // Batch maths: 36 ECUs at every editable size, plus a split part.
  CHECK(batch_count_for(12, 36) == 3);
  CHECK(batch_count_for(6, 36) == 6 && batch_count_for(9, 36) == 4);
  CHECK(batch_count_for(18, 36) == 2 && batch_count_for(36, 36) == 1);
  CHECK(batch_count_for(12, 8) == 1 && batch_count_for(12, 0) == 0);
  CHECK(batch_lo_for(2, 12) == 24 && batch_hi_for(2, 12, 36) == 36);
  CHECK(batch_hi_for(0, 12, 8) == 8);

  // Serialize -> parse round-trip, every field flipped from default.
  Settings want;
  want.batch_size = 18;
  want.auto_save = false;
  want.freeze_frame = false;
  want.units = kUnitsImperial;
  want.dme_mode = kDmeSingle;
  char text[256];
  CHECK(serialize_settings(text, sizeof(text), want) > 0);
  Settings got;
  parse_settings(text, &got);
  CHECK(got.batch_size == 18 && !got.auto_save && !got.freeze_frame);
  CHECK(got.units == kUnitsImperial);
  CHECK(got.dme_mode == kDmeSingle);
  CHECK(strstr(text, "\"dme_mode\":\"single\"") != NULL);

  // Garbled / partial files keep safe defaults, never wedge.
  parse_settings("", &got);
  CHECK(got.batch_size == 12 && got.auto_save && got.freeze_frame);
  parse_settings("{\"batch_size\":7,\"units\":\"furlongs\"}", &got);
  CHECK(got.batch_size == 12 && got.units == kUnitsMetric);
  parse_settings("{\"auto_save\":   false, \"freeze_frame\":\tfalse}",
                 &got);
  CHECK(!got.auto_save && !got.freeze_frame);  // whitespace tolerant
  parse_settings(NULL, &got);
  CHECK(got.batch_size == 12);
  // DME mode parse: twin/single only as the dme_mode value; old files
  // without the field (pre-0.6.0) default to Auto.
  parse_settings("{\"dme_mode\":\"twin\"}", &got);
  CHECK(got.dme_mode == kDmeTwin);
  parse_settings("{\"dme_mode\": \"single\"}", &got);
  CHECK(got.dme_mode == kDmeSingle);
  parse_settings("{\"dme_mode\":\"banana\"}", &got);
  CHECK(got.dme_mode == kDmeAuto);
  parse_settings("{\"batch_size\":12}", &got);
  CHECK(got.dme_mode == kDmeAuto);

  // Persist to a real dir and load back; missing dir is a clean false.
  char dir[] = "/tmp/mdeck-settings-test-XXXXXX";
  CHECK(mkdtemp(dir) != NULL);
  CHECK(save_settings(dir, want));
  Settings back;
  CHECK(load_settings(dir, &back));
  CHECK(back.batch_size == 18 && !back.auto_save && !back.freeze_frame);
  CHECK(back.units == kUnitsImperial);
  CHECK(back.dme_mode == kDmeSingle);
  char path[512];
  snprintf(path, sizeof(path), "%s/settings.json", dir);
  unlink(path);
  snprintf(path, sizeof(path), "%s/settings.json.tmp", dir);
  unlink(path);  // rename consumed it; harmless if absent
  rmdir(dir);
  CHECK(!load_settings("/tmp/mdeck-no-such-dir-xyz", &back));
  CHECK(back.batch_size == 12);  // defaults on failure
  CHECK(!save_settings("", want));

  // Units: metric verbatim; imperial converts labelled values only.
  char out[192];
  const char* mock =
      "MOCK RPM 4820 Boost 1.45/0.92bar Cool 96C Oil 108C "
      "Rail 185bar 112km/h 3x";
  format_freeze_units(mock, kUnitsMetric, out, sizeof(out));
  CHECK(strcmp(out, mock) == 0);
  format_freeze_units(mock, kUnitsImperial, out, sizeof(out));
  CHECK(strstr(out, "RPM 4820") != NULL);       // unlabelled untouched
  CHECK(strstr(out, "21/13psi") != NULL);       // 1.45/0.92 bar
  CHECK(strstr(out, "205F") != NULL);           // 96C
  CHECK(strstr(out, "226F") != NULL);           // 108C
  CHECK(strstr(out, "2683psi") != NULL);        // 185 bar
  CHECK(strstr(out, "70mph") != NULL);          // 112 km/h
  CHECK(strstr(out, "bar") == NULL && strstr(out, "km/h") == NULL);
  // Raw ECU hex has no labelled values: byte-for-byte in both units.
  const char* raw = "ECU raw: 59 04 12 03 08 FF 1C";
  format_freeze_units(raw, kUnitsImperial, out, sizeof(out));
  CHECK(strcmp(out, raw) == 0);

  // Live-settings mirrors: valid values apply, unknown ignored.
  Settings live;
  live.defaults();
  CHECK(apply_live_setting(&live, "batch_size", "18"));
  CHECK(apply_live_setting(&live, "auto_save", "off"));
  CHECK(apply_live_setting(&live, "freeze_frame", "off"));
  CHECK(apply_live_setting(&live, "units", "imperial"));
  CHECK(live.batch_size == 18 && !live.auto_save && !live.freeze_frame);
  CHECK(live.units == kUnitsImperial);
  CHECK(apply_live_setting(&live, "dme_mode", "single"));
  CHECK(live.dme_mode == kDmeSingle);
  CHECK(apply_live_setting(&live, "dme_mode", "twin"));
  CHECK(live.dme_mode == kDmeTwin);
  CHECK(!apply_live_setting(&live, "dme_mode", "both"));
  CHECK(live.dme_mode == kDmeTwin);
  CHECK(apply_live_setting(&live, "dme_mode", "auto"));
  CHECK(live.dme_mode == kDmeAuto);
  CHECK(!apply_live_setting(&live, "batch_size", "7"));
  CHECK(!apply_live_setting(&live, "auto_save", "yes"));
  CHECK(!apply_live_setting(&live, "nope", "on"));
  CHECK(live.batch_size == 18);
  // Fingerprint: stable, changes with values, '-' for absent keys.
  char fp1[64], fp2[64];
  live_fingerprint(live, 15, fp1, sizeof(fp1));
  live_fingerprint(live, 15, fp2, sizeof(fp2));
  CHECK(!strcmp(fp1, fp2) && strstr(fp1, "b=18") && strstr(fp1, "a=off"));
  live_fingerprint(live, 1, fp2, sizeof(fp2));
  CHECK(strstr(fp2, "a=-") != NULL);
  // Merge only present keys; live_fp round-trips through settings.json.
  Settings merged;
  merged.defaults();
  merge_live_settings(&merged, live, 1 | 8);
  CHECK(merged.batch_size == 18 && merged.auto_save &&
        merged.units == kUnitsImperial);
  snprintf(merged.live_fp, sizeof(merged.live_fp), "%s", fp1);
  CHECK(serialize_settings(text, sizeof(text), merged) > 0);
  parse_settings(text, &got);
  CHECK(!strcmp(got.live_fp, fp1));
  // DME live fingerprint: Auto default keeps the pre-0.6.0 fingerprint
  // (no one-time OPTIONS clobber on upgrade); Twin/Single differ, and
  // returning to Auto differs from a stored Twin fingerprint.
  Settings mgr; mgr.defaults();
  char fp_auto[64], fp_twin[64], fp_old[64];
  live_fingerprint(mgr, 31, fp_auto, sizeof(fp_auto));
  live_fingerprint(mgr, 15, fp_old, sizeof(fp_old));
  CHECK(!strcmp(fp_auto, fp_old));
  mgr.dme_mode = kDmeTwin;
  live_fingerprint(mgr, 31, fp_twin, sizeof(fp_twin));
  CHECK(strcmp(fp_twin, fp_auto) != 0 && strstr(fp_twin, "d=twin"));
  Settings merged2; merged2.defaults();
  merge_live_settings(&merged2, mgr, 16);
  CHECK(merged2.dme_mode == kDmeTwin && merged2.batch_size == 12);

  if (failures) { printf("%d FAILURES\n", failures); return 1; }
  printf("all engine-codes settings tests passed\n");
  return 0;
}
