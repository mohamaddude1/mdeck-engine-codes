// SPDX-License-Identifier: MPL-2.0
/* BMW 24-bit DTC decode.
 * Verified: 120308/P0299 charge-air too low, 11A002 fuel high-pressure
 * plausibility too low (BMW SI B12 06 16). Other examples mock-only.
 * Generic byte decode is heuristic presentation, never a diagnosis.
 *
 * No manufacturer fault catalogue is bundled with this app: there is
 * no catalogue data, asset or title database in this repository.
 * Bundled text is only the small verified known-code table below plus
 * CC0 generic-OBD causes for exactly the OBD codes that table already
 * maps (kObdCc0). Everything else shows the generic subsystem/failure
 * decode. A user may optionally supply their own dtc-catalog.tsv
 * (see below); that file is user data, is never shipped here, and is
 * gitignored. Lookup order: known table, user TSV, generic decode. */
#ifndef MDECK_CLEAR_DTC_HPP
#define MDECK_CLEAR_DTC_HPP
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "core.hpp"
namespace mdeck { namespace clear {

inline const char* subsystem_label(uint8_t b) {
  switch (b) {
    case 0x10: return "Air intake / throttle / Valvetronic";
    case 0x11: return "Fuel delivery / rail pressure";
    case 0x12: return "Charge-air / turbo / wastegate";
    case 0x13: return "Camshaft / VANOS / crankshaft";
    case 0x14: return "Ignition / combustion misfire";
    case 0x15: return "Knock control / timing retard";
    case 0x16: return "Crankcase vent / oil / thermal";
    case 0x18: return "Exhaust / lambda / catalyst";
    case 0x19: return "Cooling / water pump / thermostat";
    case 0x1B: return "Torque monitoring / plausibility";
    case 0x1C: return "Engine oil lubrication";
    case 0x1F: return "DME internal / checksum";
    case 0x21: return "Start-stop / battery / IBS";
    default: return "Subsystem (see service text)";
  }
}
inline const char* subsystem_short(uint8_t b) {
  switch (b) {
    case 0x10: return "Air intake / throttle";
    case 0x11: return "Fuel / rail pressure";
    case 0x12: return "Charge-air / turbo";
    case 0x13: return "Camshaft / VANOS";
    case 0x14: return "Ignition / misfire";
    case 0x15: return "Knock / timing";
    case 0x16: return "Crankcase / oil / thermal";
    case 0x18: return "Exhaust / lambda";
    case 0x19: return "Cooling system";
    case 0x1B: return "Torque monitoring";
    case 0x1C: return "Engine oil";
    case 0x1F: return "DME internal";
    case 0x21: return "Start-stop / battery";
    default: return "Subsystem (service text)";
  }
}
inline const char* failure_label(uint8_t b) {
  switch (b) {
    case 0x01: return "Short circuit to B+";
    case 0x02: return "Short circuit to ground";
    case 0x04: return "Open circuit / no signal";
    case 0x08: return "Below lower limit";
    case 0x09: return "Above upper limit";
    case 0x10: return "General / multiple events";
    case 0x20: case 0x21: return "Plausibility error";
    default: return "Failure mode (see service text)";
  }
}
enum DtcPill { kPillActive=0, kPillShadow, kPillHistoric, kPillStored };
inline DtcPill status_pill(uint8_t st) {
  if ((st & 0x01) && (st & 0x80)) return kPillActive;
  if ((st & 0x04) || ((st & 0x08) && !(st & 0x01))) return kPillShadow;
  if (st & 0x10) return kPillHistoric;
  if (st & 0x01) return kPillActive;
  return kPillStored;
}
inline const char* pill_label(DtcPill p) {
  switch(p){case kPillActive:return "ACTIVE / MIL";case kPillShadow:return "SHADOW";
    case kPillHistoric:return "HISTORIC";default:return "STORED";}
}
struct KnownDtc { uint32_t code; const char* obd; const char* title;
  const char* explain; const char* drive; const char* causes;
  const char* freeze_mock; bool verified; };
static const KnownDtc kKnown[] = {
 {0x120308,"P0299","Charge-air pressure control: pressure too low",
  "Boost below target. Torque may be limited.",
  "Gently. No full throttle yet.",
  "1 Boost leak  2 Wastegate  3 T-MAP",
  "RPM 4820  Boost 1.45/0.92bar  Cool 96C  Oil 108C  Rail 185bar  112km/h  3x", true},
 {0x140010,"P0300","Combustion misfires, several cylinders",
  "Incomplete combustion across cylinders.",
  "Flashing MIL: reduce load now.",
  "1 Plugs/gap  2 Coils  3 Fuel dip",
  "RPM 5410  Boost 1.52/1.49bar  Cool 94C  Oil 105C  Rail 198bar  138km/h  2x", false},
 {0x11A002,"P0087","Fuel high-pressure plausibility: pressure too low",
  "Rail pressure below demand at high fuel flow.",
  "Avoid heavy throttle.",
  "1 HPFP  2 LPFP supply  3 Rail sensor",
  "RPM 5890  Boost 1.50/1.48bar  Cool 95C  Oil 107C  Rail 112bar  154km/h  1x", true},
 {0x1F0515,"U0100","DME internal: torque comparison",
  "Torque discrepancy; tune/shift can trigger.",
  "Normal if historic.",
  "1 Tune ceiling  2 CAN delay",
  "RPM 6150  Boost 1.55/1.54bar  Cool 92C  Oil 103C  Rail 200bar  162km/h  1x", false},
};
inline const KnownDtc* known_dtc(const uint8_t c[3]) {
  uint32_t v=((uint32_t)c[0]<<16)|((uint32_t)c[1]<<8)|c[2];
  for (size_t i=0;i<sizeof(kKnown)/sizeof(kKnown[0]);++i)
    if (kKnown[i].code==v) return &kKnown[i];
  return NULL;
}

/* Generic OBD-II title + likeliest causes, CC0-1.0, from OBDex
 * (https://github.com/foerbsnavi/OBDex, commit
 * 9ba1ffa095f3140d9e21b985b322ddea3134bb60; its legal/README.md marks
 * "OBD code titles and causes ... CC0-1.0"). Only the four OBD codes
 * kKnown already maps are included: without a BMW 24-bit -> OBD
 * mapping (manufacturer data, not bundled) the rest of that table
 * would be unreachable here. Causes are generic, not F90-specific.
 * Licence note: these four entries remain CC0-1.0; the rest of this
 * file is MPL-2.0. */
struct ObdCc0 { const char* obd; const char* title; const char* cause1;
  const char* cause2; const char* cause3; };
static const ObdCc0 kObdCc0[] = {
 {"P0299", "Turbocharger/Supercharger A Underboost Condition",
  "Leak in charge air path",
  "Wastegate rod/preload/vacuum",
  "Turbo vanes sticking or turbo worn (diesel)"},
 {"P0300", "Random/Multiple Cylinder Misfire Detected",
  "False air / vacuum leak",
  "Worn plugs or faulty coils",
  "Fuel pressure too low or high, contaminated fuel"},
 {"P0087", "Fuel Rail/System Pressure - Too Low",
  "Lift pump, filter or low tank",
  "High-pressure pump worn",
  "Pressure control or metering valve sticking"},
 {"U0100", "Lost Communication With ECM/PCM A",
  "ECM fuse, relay or ground",
  "CAN lines / corroded terminals",
  "Weak battery or voltage dip during cranking (history code)"},
};
inline const ObdCc0* obd_cc0(const char* obd) {
  if (!obd) return NULL;
  for (size_t i = 0; i < sizeof(kObdCc0) / sizeof(kObdCc0[0]); ++i)
    if (!strcmp(kObdCc0[i].obd, obd)) return &kObdCc0[i];
  return NULL;
}

/* Optional user-supplied fault titles (bring your own data).
 * No fault catalogue is bundled. If the user places a
 * dtc-catalog.tsv in the app assets dir or data dir, it is loaded at
 * startup, one fault per line:
 *      [ECU:]CODE <TAB> title <TAB> causes
 * '#' comments and malformed lines are skipped; at most 256 entries
 * (the cap is deliberate: this is a small personal override list, not
 * a catalogue database). Data-dir entries win over assets-dir ones,
 * and later lines win over earlier ones. The user is responsible for
 * having the rights to any data they supply; dtc-catalog.* is
 * gitignored so it cannot be committed by accident. */
struct CatalogEntry {
  uint8_t ecu; bool any_ecu; uint32_t code;
  char title[192]; char causes[160];
};
static CatalogEntry g_catalog[256];
static int g_catalog_n = 0;
inline int catalog_count() { return g_catalog_n; }
inline int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}
inline bool parse_hex(const char* p, int digits, uint32_t* out) {
  uint32_t v = 0;
  for (int i = 0; i < digits; ++i) {
    const int h = hex_val(p[i]);
    if (h < 0) return false;
    v = (v << 4) | static_cast<uint32_t>(h);
  }
  *out = v;
  return true;
}
/* Parse user TSV text, appending to the table. Returns added. */
inline int parse_catalog_text(const char* text) {
  if (!text) return 0;
  int added = 0;
  const char* p = text;
  while (*p && g_catalog_n < 256) {
    const char* eol = strchr(p, '\n');
    const size_t len = eol ? static_cast<size_t>(eol - p) : strlen(p);
    char line[512];
    const size_t n = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
    memcpy(line, p, n); line[n] = 0;
    size_t m = n;
    while (m && (line[m - 1] == '\r' || line[m - 1] == ' ')) line[--m] = 0;
    p = eol ? eol + 1 : p + len;
    if (!line[0] || line[0] == '#') continue;
    char* tab1 = strchr(line, '\t');
    if (!tab1) continue;
    *tab1 = 0;
    char* title = tab1 + 1;
    char* tab2 = strchr(title, '\t');
    char* causes = const_cast<char*>("");
    if (tab2) { *tab2 = 0; causes = tab2 + 1; }
    if (!title[0]) continue;
    CatalogEntry e;
    memset(&e, 0, sizeof(e));
    const char* codep = line;
    if (strlen(line) == 9 && line[2] == ':') {
      uint32_t ecu = 0;
      if (!parse_hex(line, 2, &ecu)) continue;
      e.ecu = static_cast<uint8_t>(ecu); e.any_ecu = false; codep = line + 3;
    } else if (strlen(line) == 6) {
      e.any_ecu = true;
    } else {
      continue;
    }
    if (!parse_hex(codep, 6, &e.code)) continue;
    snprintf(e.title, sizeof(e.title), "%s", title);
    snprintf(e.causes, sizeof(e.causes), "%s", causes);
    g_catalog[g_catalog_n++] = e;
    ++added;
  }
  return added;
}
inline int load_catalog_file(const char* path) {
  if (!path || !path[0]) return 0;
  FILE* f = fopen(path, "rb");
  if (!f) return 0;
  static char buf[131072];
  const size_t n = fread(buf, 1, sizeof(buf) - 1, f);
  fclose(f);
  buf[n] = 0;
  return parse_catalog_text(buf);
}
/* User TSV from assets dir, then data dir (data wins). Either dir may
 * be ""/NULL. Returns the number of user entries available (0 when
 * the user supplied none, which is the shipped default). */
inline int load_catalog_dirs(const char* assets_dir, const char* data_dir) {
  char path[640];
  if (assets_dir && assets_dir[0]) {
    snprintf(path, sizeof(path), "%s/dtc-catalog.tsv", assets_dir);
    load_catalog_file(path);
  }
  if (data_dir && data_dir[0]) {
    snprintf(path, sizeof(path), "%s/dtc-catalog.tsv", data_dir);
    load_catalog_file(path);
  }
  return catalog_count();
}
inline const CatalogEntry* catalog_lookup(uint8_t ecu, const uint8_t c[3]) {
  const uint32_t v = (static_cast<uint32_t>(c[0]) << 16) |
                     (static_cast<uint32_t>(c[1]) << 8) | c[2];
  for (int i = g_catalog_n - 1; i >= 0; --i)  // later user entry wins
    if (g_catalog[i].code == v &&
        (g_catalog[i].any_ecu || g_catalog[i].ecu == ecu))
      return &g_catalog[i];
  return NULL;
}

/* Snapshot JSON session. odo_km <0 = unknown (never guessed). */
inline int serialize_session(char* out,size_t cap,const Engine& e,
    const char* iso_time,long odo_km,const char* phase) {
  int n=snprintf(out,cap,"{\"time\":\"%s\",\"phase\":\"%s\",\"odo_km\":%ld,"
    "\"faulted_ecus\":%d,\"faulted_codes\":%d,"
    "\"dme_mode\":\"%s\",\"dme_layout\":\"%s\",\"dtcs\":[",
    iso_time?iso_time:"",phase?phase:"scan",odo_km,e.faulted_ecus(),e.faulted_codes(),
    dme_mode_value(e.dme_mode),e.dme_layout_label());
  bool first=true;
  for(int k=0;k<active_count();++k){int i=active_index(k);const Result&r=e.r[i];
    for(int c=0;c<r.stored;++c){const KnownDtc*kn=known_dtc(r.codes[c]);
      const CatalogEntry*cat=catalog_lookup(kEcus[i].addr,r.codes[c]);
      n+=snprintf(out+n,cap-n,"%s{\"ecu\":\"%02X\",\"name\":\"%s\",\"code\":\"%02X%02X%02X\","
        "\"status\":\"%02X\",\"pill\":\"%s\",\"obd\":\"%s\",\"title\":\"%s\"}",
        first?"":",",kEcus[i].addr,kEcus[i].sgdb,r.codes[c][0],r.codes[c][1],r.codes[c][2],
        r.codes[c][3],pill_label(status_pill(r.codes[c][3])),
        kn?kn->obd:"",kn?kn->title:cat?cat->title:subsystem_label(r.codes[c][0]));
      first=false; if(n>=(int)cap-2) return -1;}}
  n+=snprintf(out+n,cap-n,"]}");
  return n<(int)cap?n:-1;
}
/* Append session to <dir>/dtc_store.json as JSON array. Bounded. */
inline bool save_snapshot(const char* dir,const Engine& e,const char* iso_time,
                          long odo_km,const char* phase) {
  if(!dir||!dir[0]) return false;
  static char session[16384]; static char existing[131072];
  if(serialize_session(session,sizeof(session),e,iso_time,odo_km,phase)<0) return false;
  char path[512]; snprintf(path,sizeof(path),"%s/dtc_store.json",dir);
  size_t used=0; existing[0]=0;
  FILE* f=fopen(path,"rb");
  if(f){used=fread(existing,1,sizeof(existing)-1,f);fclose(f);existing[used]=0;
    while(used&& (existing[used-1]=='\n'||existing[used-1]==' ')) existing[--used]=0;}
  // Log rotation: keep newest 20 sessions, drop oldest first so
  // dtc_store.json stays bounded and never truncates mid-JSON.
  if(used>2&&existing[0]=='['){
    const int kKeepSessions=20;
    for(;;){
      int n=0; const char*q=existing;
      while((q=strstr(q,"{\"time\":\""))){++n;q+=9;}
      if(n<kKeepSessions) break;
      const char*first=strstr(existing,"{\"time\":\"");
      const char*second=first?strstr(first+9,"{\"time\":\""):NULL;
      if(!second) break;
      size_t tail=(size_t)(existing+used-second);
      memmove(existing+1,second,tail); used=1+tail; existing[used]=0;
      while(used&&(existing[used-1]=='\n'||existing[used-1]==' '))
        existing[--used]=0;
    }
  }
  f=fopen(path,"wb"); if(!f) return false;
  bool ok;
  if(used>2&&existing[0]=='['&&existing[used-1]==']'){
    existing[used-1]=0;
    ok=fprintf(f,"%s,%s]\n",existing,session)>0;
  } else ok=fprintf(f,"[%s]\n",session)>0;
  return fclose(f)==0&&ok;
}
inline int count_saved(const char* dir){
  if(!dir||!dir[0]) return 0;
  char path[512];
  snprintf(path,sizeof(path),"%s/dtc_store.json",dir);
  FILE*f=fopen(path,"rb"); if(!f) return 0;
  static char buf[131072]; size_t n=fread(buf,1,sizeof(buf)-1,f);fclose(f);buf[n]=0;
  int c=0; const char*p=buf; while((p=strstr(p,"\"phase\""))){++c;p+=7;} return c;
}
}} // namespace
#endif
