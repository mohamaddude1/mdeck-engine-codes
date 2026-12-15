// SPDX-License-Identifier: MPL-2.0
/* Editable Options settings for Engine Codes: scan batch size,
 * auto-save snapshots, freeze-frame capture, display units and the
 * DME mode (Auto/Twin/Single: powertrains with one DME vs twin).
 * Persisted as settings.json in the app data dir (lifecycle.data_dir()).
 * No SDK, no LVGL, C++11, no exceptions, bounded buffers, POD only
 * (nothing runs before main; call init()/defaults()). */
#ifndef MDECK_CLEAR_SETTINGS_HPP
#define MDECK_CLEAR_SETTINGS_HPP
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace mdeck {
namespace clear {

enum Units { kUnitsMetric = 0, kUnitsImperial = 1 };
/* DME layout handling. Auto (default): DME2 0x13 is probed; repeated
 * silence while DME1 0x12 answers means a single-DME powertrain and
 * DME2 is marked NOT FITTED (see core.hpp scan_one). Twin: DME2 is
 * expected, silence stays "No answer". Single: DME2 is not fitted,
 * never probed. */
enum DmeMode { kDmeAuto = 0, kDmeTwin = 1, kDmeSingle = 2 };

struct Settings {
  int batch_size;      // ECUs per scan/clear batch (default 12)
  bool auto_save;      // snapshot after scan/clear without asking
  bool freeze_frame;   // request 19 04 when a code is opened
  int units;           // Units: freeze-frame values bar/C/km/h vs psi/F/mph
  int dme_mode;        // DmeMode: Auto detect / Twin expected / Single
  /* Fingerprint of the manager live-settings snapshot last reconciled
   * ("" = never). Lets OPTIONS edits (settings.json) and phone/manager
   * edits (live-settings) coexist: manager values win only when the
   * snapshot changed since this fingerprint was stored. */
  char live_fp[64];
  void defaults() {
    batch_size = 12;
    auto_save = true;
    freeze_frame = true;
    units = kUnitsMetric;
    dme_mode = kDmeAuto;
    live_fp[0] = 0;
  }
  void sanitize() {
    if (!valid_batch_size(batch_size)) batch_size = 12;
    if (units != kUnitsImperial) units = kUnitsMetric;
    if (dme_mode != kDmeTwin && dme_mode != kDmeSingle)
      dme_mode = kDmeAuto;
  }
  static bool valid_batch_size(int n) {
    // Divisors of 36 keep every batch full except possibly a split part.
    return n == 6 || n == 9 || n == 12 || n == 18 || n == 36;
  }
};

/* Push-to-cycle order for the Options menu (wheel scroll + push). */
inline int next_batch_size(int n) {
  static const int kSizes[] = {6, 9, 12, 18, 36};
  for (size_t i = 0; i < sizeof(kSizes) / sizeof(kSizes[0]); ++i)
    if (kSizes[i] == n)
      return kSizes[(i + 1) % (sizeof(kSizes) / sizeof(kSizes[0]))];
  return 12;
}
inline int batch_count_for(int batch_size, int total) {
  if (batch_size <= 0) batch_size = 12;
  if (total <= 0) return 0;
  return (total + batch_size - 1) / batch_size;
}
inline int batch_lo_for(int batch, int batch_size) {
  return batch * (batch_size > 0 ? batch_size : 12);
}
inline int batch_hi_for(int batch, int batch_size, int total) {
  const int hi = batch_lo_for(batch, batch_size) +
                 (batch_size > 0 ? batch_size : 12);
  return hi < total ? hi : total;
}
inline const char* units_label(int units) {
  return units == kUnitsImperial ? "Imperial" : "Metric";
}
inline const char* units_detail(int units) {
  return units == kUnitsImperial ? "psi, F, mph" : "bar, C, km/h";
}
/* Push-to-cycle order for the Options DME MODE row. */
inline int next_dme_mode(int mode) {
  return mode == kDmeAuto ? kDmeTwin
         : mode == kDmeTwin ? kDmeSingle : kDmeAuto;
}
inline const char* dme_mode_label(int mode) {
  return mode == kDmeTwin ? "Twin" : mode == kDmeSingle ? "Single" : "Auto";
}
inline const char* dme_mode_detail(int mode) {
  return mode == kDmeTwin ? "DME 12 + 13"
         : mode == kDmeSingle ? "DME 12 only" : "detect DME2";
}
inline const char* dme_mode_value(int mode) {  // settings.json / live value
  return mode == kDmeTwin ? "twin" : mode == kDmeSingle ? "single" : "auto";
}

/* {"batch_size":12,"auto_save":true,"freeze_frame":true,
 *  "units":"metric","dme_mode":"auto"} */
inline int serialize_settings(char* out, size_t cap, const Settings& s) {
  Settings v = s;
  v.sanitize();
  const int n = snprintf(
      out, cap,
      "{\"batch_size\":%d,\"auto_save\":%s,\"freeze_frame\":%s,"
      "\"units\":\"%s\",\"dme_mode\":\"%s\",\"live_fp\":\"%s\"}\n",
      v.batch_size, v.auto_save ? "true" : "false",
      v.freeze_frame ? "true" : "false",
      v.units == kUnitsImperial ? "imperial" : "metric",
      dme_mode_value(v.dme_mode), v.live_fp);
  return n > 0 && (size_t)n < cap ? n : -1;
}

/* Tolerant parse: any missing/garbled field keeps its default, so a
 * truncated or hand-edited file can never wedge the app. */
inline void parse_settings(const char* text, Settings* s) {
  s->defaults();
  if (!text) return;
  const char* p = strstr(text, "\"batch_size\"");
  if (p && (p = strchr(p, ':')) != NULL) s->batch_size = atoi(p + 1);
  p = strstr(text, "\"auto_save\"");
  if (p && (p = strchr(p, ':')) != NULL) {
    while (*++p == ' ' || *p == '\t') {}
    s->auto_save = strncmp(p, "false", 5) != 0;
  }
  p = strstr(text, "\"freeze_frame\"");
  if (p && (p = strchr(p, ':')) != NULL) {
    while (*++p == ' ' || *p == '\t') {}
    s->freeze_frame = strncmp(p, "false", 5) != 0;
  }
  if (strstr(text, "\"imperial\"")) s->units = kUnitsImperial;
  p = strstr(text, "\"dme_mode\"");
  if (p && (p = strchr(p, ':')) != NULL) {
    // Value only, so a stray "twin"/"single" elsewhere cannot flip it.
    const char* q = strchr(p, '"');
    if (q && strncmp(q + 1, "twin\"", 5) == 0) s->dme_mode = kDmeTwin;
    else if (q && strncmp(q + 1, "single\"", 7) == 0)
      s->dme_mode = kDmeSingle;
  }
  p = strstr(text, "\"live_fp\"");
  if (p && (p = strchr(p, ':')) != NULL && (p = strchr(p, '"')) != NULL) {
    size_t w = 0;
    for (++p; *p && *p != '"' && w + 1 < sizeof(s->live_fp); ++p)
      if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') ||
          *p == '=' || *p == ';' || *p == '-' || *p == '_')
        s->live_fp[w++] = *p;
    s->live_fp[w] = 0;
  }
  s->sanitize();
}

inline bool load_settings(const char* dir, Settings* s) {
  s->defaults();
  if (!dir || !dir[0]) return false;
  char path[512];
  snprintf(path, sizeof(path), "%s/settings.json", dir);
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  char buf[1024];
  const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = 0;
  parse_settings(buf, s);
  return true;
}

/* Write via a temp file + rename so a power cut mid-write keeps the
 * previous settings; fall back to a direct write if rename refuses. */
inline bool save_settings(const char* dir, const Settings& s) {
  if (!dir || !dir[0]) return false;
  char text[192];
  if (serialize_settings(text, sizeof(text), s) < 0) return false;
  char tmp[512], path[512];
  snprintf(tmp, sizeof(tmp), "%s/settings.json.tmp", dir);
  snprintf(path, sizeof(path), "%s/settings.json", dir);
  FILE* f = fopen(tmp, "wb");
  if (!f) return false;
  const bool wrote = fputs(text, f) >= 0;
  if (fclose(f) != 0 || !wrote) return false;
  if (rename(tmp, path) == 0) return true;
  f = fopen(path, "wb");
  if (!f) return false;
  const bool ok = fputs(text, f) >= 0;
  return fclose(f) == 0 && ok;
}

/* Freeze-frame values arrive as metric text (mock) or raw hex (car).
 * Metric passes through; imperial converts the labelled values it can
 * recognise (Nbar, NC, Nkm/h, incl. "1.45/0.92bar" pairs) and leaves
 * anything else byte-for-byte, so raw ECU hex is never mangled. */
inline void format_freeze_units(const char* metric, int units, char* out,
                                size_t cap) {
  if (!out || cap == 0) return;
  out[0] = 0;
  if (!metric) return;
  if (units != kUnitsImperial ||
      strncmp(metric, "ECU raw:", 8) == 0) {
    snprintf(out, cap, "%s", metric);
    return;
  }
  size_t w = 0;
  const char* p = metric;
  while (*p && w + 1 < cap) {
    const bool digit = *p >= '0' && *p <= '9';
    if (!digit) {
      out[w++] = *p++;
      continue;
    }
    // One number, possibly the first of a "a/b<unit>" pair.
    char* end = NULL;
    const double a = strtod(p, &end);
    if (end == p) {
      out[w++] = *p++;
      continue;
    }
    const char* unit = end;
    double b = 0;
    bool pair = false;
    if (*end == '/') {
      char* end2 = NULL;
      b = strtod(end + 1, &end2);
      if (end2 != end + 1) {
        pair = true;
        unit = end2;
      }
    }
    char conv[64];
    size_t used = 0;
    if (strncmp(unit, "bar", 3) == 0) {
      if (pair)
        snprintf(conv, sizeof(conv), "%.0f/%.0fpsi", a * 14.5038,
                 b * 14.5038);
      else
        snprintf(conv, sizeof(conv), "%.0fpsi", a * 14.5038);
      used = 3;
    } else if (strncmp(unit, "km/h", 4) == 0 && !pair) {
      snprintf(conv, sizeof(conv), "%.0fmph", a * 0.621371);
      used = 4;
    } else if (*unit == 'C' && !pair &&
               (unit[1] == ' ' || unit[1] == 0)) {
      snprintf(conv, sizeof(conv), "%.0fF", a * 9.0 / 5.0 + 32.0);
      used = 1;
    } else {
      // Unlabelled number (RPM, counts, hex): copy it verbatim.
      const size_t n = (size_t)(end - p);
      for (size_t i = 0; i < n && w + 1 < cap; ++i) out[w++] = p[i];
      p = end;
      continue;
    }
    for (size_t i = 0; conv[i] && w + 1 < cap; ++i) out[w++] = conv[i];
    p = unit + used;
  }
  out[w] = 0;
}

/* Manager live-settings mirrors of OPTIONS (package.args --setting):
 * batch_size 6|9|12|18|36, auto_save on|off, freeze_frame on|off,
 * units metric|imperial, dme_mode auto|twin|single. Unknown
 * key/value is ignored (never wedges). */
inline bool apply_live_setting(Settings* s, const char* key,
                               const char* value) {
  if (!s || !key || !value) return false;
  if (!strcmp(key, "batch_size")) {
    const int n = atoi(value);
    if (!Settings::valid_batch_size(n)) return false;
    s->batch_size = n;
  } else if (!strcmp(key, "auto_save")) {
    if (strcmp(value, "on") && strcmp(value, "off")) return false;
    s->auto_save = !strcmp(value, "on");
  } else if (!strcmp(key, "freeze_frame")) {
    if (strcmp(value, "on") && strcmp(value, "off")) return false;
    s->freeze_frame = !strcmp(value, "on");
  } else if (!strcmp(key, "units")) {
    if (strcmp(value, "metric") && strcmp(value, "imperial")) return false;
    s->units = !strcmp(value, "imperial") ? kUnitsImperial : kUnitsMetric;
  } else if (!strcmp(key, "dme_mode")) {
    if (strcmp(value, "auto") && strcmp(value, "twin") &&
        strcmp(value, "single")) return false;
    s->dme_mode = !strcmp(value, "twin") ? kDmeTwin
                  : !strcmp(value, "single") ? kDmeSingle : kDmeAuto;
  } else {
    return false;
  }
  return true;
}
/* Canonical fingerprint of the manager-provided values (only keys the
 * manager actually supplied; `present` bitmask 1=batch 2=auto 4=freeze
 * 8=units 16=dme_mode), stored in settings.json as live_fp for
 * reconciliation. The dme suffix is appended only for a non-Auto
 * manager value, so an upgrade (manager now also supplying the Auto
 * default) keeps the old fingerprint and does not clobber OPTIONS
 * edits once; Twin/Single, and a later return to Auto, still differ. */
inline void live_fingerprint(const Settings& mgr, int present, char* out,
                             size_t cap) {
  const int n = snprintf(out, cap, "b=%s;a=%s;f=%s;u=%s",
           present & 1 ? (mgr.batch_size == 6 ? "6" : mgr.batch_size == 9
                              ? "9" : mgr.batch_size == 18 ? "18"
                              : mgr.batch_size == 36 ? "36" : "12")
                       : "-",
           present & 2 ? (mgr.auto_save ? "on" : "off") : "-",
           present & 4 ? (mgr.freeze_frame ? "on" : "off") : "-",
           present & 8 ? (mgr.units == kUnitsImperial ? "imperial" : "metric")
                       : "-");
  if ((present & 16) && mgr.dme_mode != kDmeAuto && n > 0 &&
      (size_t)n < cap)
    snprintf(out + n, cap - (size_t)n, ";d=%s",
             dme_mode_value(mgr.dme_mode));
}
/* Merge manager values (present keys only) over `s`. */
inline void merge_live_settings(Settings* s, const Settings& mgr,
                                int present) {
  if (present & 1) s->batch_size = mgr.batch_size;
  if (present & 2) s->auto_save = mgr.auto_save;
  if (present & 4) s->freeze_frame = mgr.freeze_frame;
  if (present & 8) s->units = mgr.units;
  if (present & 16) s->dme_mode = mgr.dme_mode;
  s->sanitize();
}

}  // namespace clear
}  // namespace mdeck
#endif
