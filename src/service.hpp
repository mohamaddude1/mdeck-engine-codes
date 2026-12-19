// SPDX-License-Identifier: MPL-2.0
/* Service (beta): BMW CBS service intervals + a manual service log.
 *
 * CBS facts (ids/codes only, from CalgonDD's MIT Custom-ID6-Apps
 * cbs.h, itself from BMW's compiled jobs; no BMW data copied):
 *   read 22 10 01 at the owners -- oil/NOx 0x12, pads 0x29, the
 *   rest cluster 0x60 -> 62 10 01 + 12-byte items: id, remaining
 *   BE, unit low nibble (0 %, 1 x10 km, 2 days, F invalid) with
 *   status high nibble, count low 5 bits, availability % (FF
 *   invalid), forecast x1000 km (FF none), due month low nibble
 *   (CBS6 bit 4 = shown), due year low 6 bits after 2000 (3F
 *   none), forecast months (FF none).
 *   F150 family: KOMB_G11 / DME8FF_R / DSC_G11 are CBS6.
 * Read-only in this build: no service write request is built or
 * sent here; the signed bridge policy has no control permission.
 * NOT car-proven yet, hence BETA in the UI.
 *
 * Manual log: service-log.tsv in the app data dir, one entry per
 * line "YYYY-MM-DD<TAB>km<TAB>item<TAB>notes", newest first.
 * Pure logic + file helpers; no SDK, no LVGL, C++11. */
#ifndef MDECK_CLEAR_SERVICE_HPP
#define MDECK_CLEAR_SERVICE_HPP
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.hpp"

namespace mdeck {
namespace clear {

/* ---- CBS items ---- */
static const int kMaxCbsItems = 24;
struct CbsItem {
  uint8_t owner;   // ECU that answered (0x12 / 0x29 / 0x60)
  uint8_t id;
  int value;       // remaining, in unit
  int unit;        // 0 %, 1 x10 km, 2 days, 0xF invalid
  int status;      // high nibble
  int count;       // service count, low 5 bits
  int avail;       // availability %, 0xFF invalid
  int forecast_km; // x1000 km, -1 none
  int month;       // due month 1-12, 0 none
  int year;        // due year, 0 none
  int forecast_months;  // -1 none
  bool shown;      // CBS6 shown bit
  void init() { memset(this, 0, sizeof(*this)); forecast_km = -1;
                forecast_months = -1; }
};

inline const char* cbs_item_name(unsigned id) {
  switch (id) {
    case 0x01: return "Engine oil";
    case 0x02: return "Front brake pads";
    case 0x03: return "Brake fluid";
    case 0x05: return "Service Inclusive";
    case 0x06: return "Rear brake pads";
    case 0x07: return "Particulate filter";
    case 0x08: return "State of health";
    case 0x0A: return "Spark/glow plugs";
    case 0x0D: return "NOx additive";
    case 0x11: return "Vehicle check";
    case 0x14: return "Handover inspection";
    case 0x15: return "Running-in check";
    case 0x17: return "Water filter";
    case 0x20: return "MOT";
    case 0x21: return "Emissions test";
    case 0x23: return "Gearbox oil";
    case 0x31: return "Tyre age";
    case 0x32: return "Clutch";
    case 0x33: return "Bonnet gas strut";
    case 0x34: return "First-aid kit";
    case 0x35: return "Tire Fit";
    case 0x36: return "Catalyst";
    case 0x37: return "Shock absorbers";
    case 0x64: return "Vehicle check (linked)";
    case 0xFF: return "Delivery state";
    default: return "Service item";
  }
}
/* The module that owns an item: oil/NOx the engine, pads the DSC,
 * the rest the cluster. */
inline uint8_t cbs_owner(unsigned id) {
  return id == 0x01 || id == 0x0D ? 0x12
         : id == 0x02 || id == 0x06 ? 0x29 : 0x60;
}
/* Parse a 62 10 01 reply into out (ragged tail ignored).
 * Returns item count, or -1 when it is not a 62 10 01 reply. */
inline int cbs_parse(uint8_t owner, const uint8_t* reply, size_t n,
                     CbsItem* out, int cap) {
  if (n < 3 || reply[0] != 0x62 || reply[1] != 0x10 ||
      reply[2] != 0x01)
    return -1;
  int k = 0;
  for (size_t off = 3; off + 12 <= n && k < cap; off += 12, ++k) {
    const uint8_t* p = reply + off;
    CbsItem& it = out[k];
    it.init();
    it.owner = owner;
    it.id = p[0];
    it.value = (p[1] << 8) | p[2];
    it.unit = p[3] & 0x0F;
    it.status = p[3] >> 4;
    it.count = p[4] & 0x1F;
    it.avail = p[5];
    it.forecast_km = p[6] == 0xFF ? -1 : p[6] * 1000;
    const int month = p[7] & 0x0F, year = p[8] & 0x3F;
    it.month = month >= 1 && month <= 12 ? month : 0;
    it.year = year != 0x3F ? 2000 + year : 0;
    it.forecast_months = p[9] == 0xFF ? -1 : p[9];
    it.shown = (p[7] & 0x10) != 0;
  }
  return k;
}
/* Plain remaining text: "12,000 km", "45 %", "180 days", "-". */
inline void cbs_format_remaining(const CbsItem& it, char* buf,
                                 size_t cap) {
  switch (it.unit) {
    case 0: snprintf(buf, cap, "%d %% left", it.value); break;
    case 1: {
      const int km = it.value * 10;
      if (km >= 1000)
        snprintf(buf, cap, "%d,%03d km left", km / 1000, km % 1000);
      else
        snprintf(buf, cap, "%d km left", km);
      break;
    }
    case 2: snprintf(buf, cap, "%d days left", it.value); break;
    default: snprintf(buf, cap, "No reading"); break;
  }
}
inline void cbs_format_due(const CbsItem& it, char* buf, size_t cap) {
  if (it.month && it.year)
    snprintf(buf, cap, "due %02d/%d", it.month, it.year);
  else
    snprintf(buf, cap, "no due date");
}
/* Due soon / overdue for the pill tone: invalid or hidden data is
 * neutral, never claimed good. */
inline int cbs_tone(const CbsItem& it) {  // 0 neutral 1 good 2 warn 3 bad
  if (it.unit == 0xF || it.status >= 8) return 0;
  if (it.unit == 0) return it.value <= 0 ? 3 : it.value <= 20 ? 2 : 1;
  if (it.unit == 1) {
    const int km = it.value * 10;
    return km <= 0 ? 3 : km <= 2000 ? 2 : 1;
  }
  if (it.unit == 2) return it.value <= 0 ? 3 : it.value <= 30 ? 2 : 1;
  return 0;
}

/* ---- manual service log ---- */
static const int kMaxServiceEntries = 64;
struct ServiceEntry {
  char date[11];   // YYYY-MM-DD
  int km;
  char item[32];
  char notes[24];
  void init() { memset(this, 0, sizeof(*this)); }
};
static const char* const kServiceItems[] = {
    "Engine oil", "Oil filter", "Front brake pads", "Rear brake pads",
    "Brake fluid", "Spark plugs", "Air filter", "Cabin filter",
    "Coolant", "Gearbox oil", "Differential oil", "Transfer case oil",
    "Vehicle check", "Tyres", "Battery", "Other"};
static const int kServiceItemCount =
    static_cast<int>(sizeof(kServiceItems) / sizeof(kServiceItems[0]));
static const char* const kServiceNotes[] = {
    "Done", "Dealer", "Independent", "DIY", "Parts only",
    "Checked OK", "Due soon", ""};
static const int kServiceNoteCount =
    static_cast<int>(sizeof(kServiceNotes) / sizeof(kServiceNotes[0]));

/* Civil date <-> days (Howard Hinnant's algorithms), for the
 * editor's +/- day stepping across month/year ends. */
inline int days_from_civil(int y, int m, int d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = static_cast<unsigned>(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + static_cast<int>(doe) - 719468;
}
inline void civil_from_days(int z, int* y, int* m, int* d) {
  z += 719468;
  const int era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = static_cast<unsigned>(z - era * 146097);
  const unsigned yoe =
      (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int yy = static_cast<int>(yoe) + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = static_cast<int>(doy - (153 * mp + 2) / 5 + 1);
  *m = static_cast<int>(mp + (mp < 10 ? 3 : -9));
  *y = yy + (*m <= 2);
}
inline bool service_date_valid(const char* s) {
  if (!s || strlen(s) != 10 || s[4] != '-' || s[7] != '-') return false;
  for (int i = 0; i < 10; ++i) {
    if (i == 4 || i == 7) continue;
    if (s[i] < '0' || s[i] > '9') return false;
  }
  const int y = atoi(s), m = atoi(s + 5), d = atoi(s + 8);
  if (y < 1990 || y > 2100 || m < 1 || m > 12 || d < 1 || d > 31)
    return false;
  int ry, rm, rd;
  civil_from_days(days_from_civil(y, m, d), &ry, &rm, &rd);
  return ry == y && rm == m && rd == d;
}
inline void service_date_add(char date[11], int days) {
  if (!service_date_valid(date)) return;
  int y, m, d;
  civil_from_days(days_from_civil(atoi(date), atoi(date + 5),
                                  atoi(date + 8)) + days,
                  &y, &m, &d);
  if (y < 1990) y = 1990;
  if (y > 2100) y = 2100;
  if (m < 1) m = 1;
  if (m > 12) m = 12;
  if (d < 1) d = 1;
  if (d > 31) d = 31;
  snprintf(date, 11, "%04d-%02d-%02d", y, m, d);
}
inline int preset_index(const char* const* list, int n, const char* v) {
  for (int i = 0; i < n; ++i)
    if (!strcmp(list[i], v)) return i;
  return -1;
}
inline void cycle_preset(char* dst, size_t cap,
                         const char* const* list, int n, int delta) {
  const int at = preset_index(list, n, dst);
  const int next = at < 0 ? (delta < 0 ? n - 1 : 0)
                          : (at + (delta < 0 ? n - 1 : 1)) % n;
  snprintf(dst, cap, "%s", list[next]);
}

struct ServiceLog {
  ServiceEntry entries[kMaxServiceEntries];  // newest first
  int count;
  void init() { count = 0; memset(entries, 0, sizeof(entries)); }
  /* Insert keeping newest-first (date, then km). False when full. */
  bool add(const ServiceEntry& e) {
    if (count >= kMaxServiceEntries) return false;
    int at = count;
    for (int i = 0; i < count; ++i) {
      const int c = strcmp(e.date, entries[i].date);
      if (c > 0 || (c == 0 && e.km >= entries[i].km)) { at = i; break; }
    }
    for (int i = count; i > at; --i) entries[i] = entries[i - 1];
    entries[at] = e;
    ++count;
    return true;
  }
  bool remove_at(int i) {
    if (i < 0 || i >= count) return false;
    for (; i + 1 < count; ++i) entries[i] = entries[i + 1];
    --count;
    return true;
  }
  /* Replace entry i with e, re-sorted. */
  bool replace_at(int i, const ServiceEntry& e) {
    if (i < 0 || i >= count) return false;
    remove_at(i);
    return add(e);
  }
};

/* TSV parse, corrupt-tolerant: bad lines are skipped, never fatal.
 * Returns entries kept. */
inline int service_log_parse(const char* text, ServiceLog* log) {
  log->init();
  if (!text) return 0;
  const char* p = text;
  while (*p) {
    const char* eol = strchr(p, '\n');
    const size_t len = eol ? static_cast<size_t>(eol - p) : strlen(p);
    char line[192];
    if (len < sizeof(line)) {
      memcpy(line, p, len);
      line[len] = 0;
      if (len && line[len - 1] == '\r') line[len - 1] = 0;
      // date TAB km TAB item TAB notes
      char* t1 = strchr(line, '\t');
      char* t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
      char* t3 = t2 ? strchr(t2 + 1, '\t') : NULL;
      if (t1 && t2) {
        *t1 = 0; *t2 = 0;
        if (t3) *t3 = 0;
        ServiceEntry e;
        e.init();
        if (strlen(line) == 10) memcpy(e.date, line, 11);
        e.km = atoi(t1 + 1);
        snprintf(e.item, sizeof(e.item), "%s", t2 + 1);
        snprintf(e.notes, sizeof(e.notes), "%s", t3 ? t3 + 1 : "");
        if (service_date_valid(e.date) && e.item[0] && e.km >= 0 &&
            e.km <= 999999)
          log->add(e);  // full log: extra lines dropped
      }
    }
    if (!eol) break;
    p = eol + 1;
  }
  return log->count;
}
inline void sanitize_field(char* s) {
  for (; *s; ++s)
    if (*s == '\t' || *s == '\n' || *s == '\r') *s = ' ';
}
inline int service_log_serialize(const ServiceLog& log, char* buf,
                                 size_t cap) {
  size_t w = 0;
  if (cap) buf[0] = 0;
  for (int i = 0; i < log.count; ++i) {
    ServiceEntry e = log.entries[i];
    sanitize_field(e.item);
    sanitize_field(e.notes);
    const int n = snprintf(buf + w, cap - w, "%s\t%d\t%s\t%s\n",
                           e.date, e.km, e.item, e.notes);
    if (n < 0 || static_cast<size_t>(n) >= cap - w) return -1;
    w += static_cast<size_t>(n);
  }
  return static_cast<int>(w);
}
inline bool load_service_log(const char* dir, ServiceLog* log) {
  log->init();
  if (!dir || !dir[0]) return false;
  char path[512];
  snprintf(path, sizeof(path), "%s/service-log.tsv", dir);
  FILE* f = fopen(path, "rb");
  if (!f) return false;
  static char buf[16384];
  const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = 0;
  service_log_parse(buf, log);
  return true;
}
/* Temp file + rename, like settings; direct-write fallback. */
inline bool save_service_log(const char* dir, const ServiceLog& log) {
  if (!dir || !dir[0]) return false;
  static char text[16384];
  if (service_log_serialize(log, text, sizeof(text)) < 0) return false;
  char tmp[512], path[512];
  snprintf(tmp, sizeof(tmp), "%s/service-log.tsv.tmp", dir);
  snprintf(path, sizeof(path), "%s/service-log.tsv", dir);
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

/* ---- service screen state ---- */
struct ServiceState {
  CbsItem items[kMaxCbsItems];
  int item_count;
  bool read_done;
  int owner_status[3];  // DiagStatus per owner 12/29/60, -1 unread
  int owner_nrc[3];
  char note[128];       // last read result, plain words
  ServiceLog log;
  int edit_index;       // -1 adding, >=0 editing log.entries[i]
  ServiceEntry draft;
  int pending_delete;   // log index awaiting confirm, -1 none
  void init() {
    memset(this, 0, sizeof(*this));
    item_count = 0; read_done = false;
    owner_status[0] = owner_status[1] = owner_status[2] = -1;
    edit_index = -1; pending_delete = -1;
    log.init(); draft.init();
  }
};
static const uint8_t kCbsOwners[3] = {0x12, 0x29, 0x60};

/* Merge one owner's items: dedupe by id, the canonical owner's
 * copy wins (cluster may echo oil/pads). */
inline void cbs_merge(ServiceState* s, const CbsItem* items, int n) {
  for (int i = 0; i < n; ++i) {
    int at = -1;
    for (int k = 0; k < s->item_count; ++k)
      if (s->items[k].id == items[i].id) { at = k; break; }
    if (at < 0) {
      if (s->item_count < kMaxCbsItems)
        s->items[s->item_count++] = items[i];
    } else if (items[i].owner == cbs_owner(items[i].id) ||
               s->items[at].owner == items[i].owner) {
      // Canonical owner wins over an echo; a same-owner re-read
      // always refreshes the stored values.
      s->items[at] = items[i];
    }
  }
}

typedef void (*ServiceLogFn)(void* ctx, const char* msg);

/* Read CBS from all three owners via request_raw (22 10 01).
 * Returns items found. Per-owner status/NRC kept for the UI/log. */
inline int service_read_all(Transport& t, ServiceState* s,
                            ServiceLogFn log_fn = NULL,
                            void* log_ctx = NULL) {
  s->item_count = 0;
  s->read_done = true;
  const uint8_t req[3] = {0x22, 0x10, 0x01};
  for (int o = 0; o < 3; ++o) {
    uint8_t ans[512];
    size_t asz = 0;
    uint8_t nrc = 0;
    const int st = t.request_raw(kCbsOwners[o], req, sizeof(req), ans,
                                 sizeof(ans), &asz, &nrc);
    s->owner_status[o] = st;
    s->owner_nrc[o] = nrc;
    int got = 0;
    if (st == kOk && nrc == 0) {
      CbsItem items[kMaxCbsItems];
      got = cbs_parse(kCbsOwners[o], ans, asz, items, kMaxCbsItems);
      if (got > 0) cbs_merge(s, items, got);
      else if (got < 0) s->owner_status[o] = kMalformed;
    }
    if (log_fn) {
      char msg[128];
      snprintf(msg, sizeof(msg),
               "service read owner %02X status %d nrc %02X items %d",
               kCbsOwners[o], st, nrc, got > 0 ? got : 0);
      log_fn(log_ctx, msg);
    }
  }
  return s->item_count;
}

/* Editor adjust: row 0 item, 1 date, 2 km, 3 notes.
 * delta = tilt step; big = push step (date +30d, km +1000,
 * presets cycle forward). */
inline void service_draft_adjust(ServiceEntry* d, int row, int delta,
                                 bool big) {
  switch (row) {
    case 0:
      cycle_preset(d->item, sizeof(d->item), kServiceItems,
                   kServiceItemCount, big ? 1 : delta);
      break;
    case 1:
      service_date_add(d->date, big ? 30 : delta);
      break;
    case 2: {
      int km = d->km + (big ? 1000 : delta * 100);
      if (km < 0) km = 0;
      if (km > 999999) km = 999999;
      d->km = km;
      break;
    }
    case 3:
      cycle_preset(d->notes, sizeof(d->notes), kServiceNotes,
                   kServiceNoteCount, big ? 1 : delta);
      break;
    default: break;
  }
}

}  // namespace clear
}  // namespace mdeck
#endif
