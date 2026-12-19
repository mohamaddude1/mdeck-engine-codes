// SPDX-License-Identifier: MPL-2.0
/* Screens as nbt::ui Pages with a Custom card canvas (src/ui.hpp):
 * hero status card + large tiles, plain English, OEM F90 look.
 * Shared by the car app (ui::Window) and the desktop simulator renderer
 * (ui::PageRenderer at 1440x540), so screenshots are the real UI.
 * Presentation only: actions, focus order and the clear confirm
 * dialog (Cancel default) are unchanged. No warning banner text;
 * the internal speed/gear gate in main/transport is unchanged. */
#ifndef MDECK_CLEAR_PAGES_HPP
#define MDECK_CLEAR_PAGES_HPP
#include <stdio.h>
#include <string.h>
#include "core.hpp"
#include "service.hpp"
#include "dtc.hpp"
#include "ui.hpp"
#include "nbt/ui/page.hpp"

namespace mdeck {
namespace clear {

enum Screen { kHome = 0, kList, kDetail, kWorking, kSummary, kDtc, kSaved,
              kBatches, kBatch, kOptions, kService, kServiceEdit };
enum ItemAction {
  kActNone = 0, kActScanAll, kActViewList, kActClearAll, kActEcu,
  kActClearOne, kActRescanOne, kActBack, kActHome, kActCancelWork,
  kActDtc, kActSaved, kActSaveSnapshot, kActBatches, kActBatch,
  kActScanBatch, kActClearBatch, kActOptions, kActSetBatch,
  kActSetAutoSave, kActSetFreeze, kActSetUnits, kActSetDmeMode, kActExit,
  kActService, kActServiceRead, kActCbsItem, kActLogAdd, kActLogEntry,
  kActEditRow, kActEditSave, kActEditDelete, kActEditCancel
};

struct AppState {
  Engine engine;
  int screen;
  int detail;
  bool diag_available;
  bool working;
  char work_phase[16];
  int work_current;
  int work_done, work_total;
  bool have_summary;
  ClearSummary summary;
  int pending_clear;  // -2 none, -1 all, <=-10 batch, >=0 ECU index
  char toast[128];
  int dtc_ecu; int dtc_index; int saved_count;
  char freeze[160];
  int batch;            // Batches detail index
  int work_batch;       // working progress: batch 1..N, 0 = none
  int work_batch_total; // batches at the current batch size
  Settings settings;    // Options, persisted to settings.json
  int options_return;   // screen Back from Options returns to
  ServiceState service;  // Service (beta): CBS + manual log
  char route[72];       // honest route: bridge-only 12 of 36 ECUs
  void init() {
    engine.init(); summary.init();
    screen = kHome; detail = 0; diag_available = false; working = false;
    work_current = -1; work_done = 0; work_total = 0;
    have_summary = false; pending_clear = -2;
    work_phase[0] = 0; toast[0] = 0;
    dtc_ecu = 0; dtc_index = 0; saved_count = 0; freeze[0] = 0;
    batch = 0; work_batch = 0; work_batch_total = kBatchCount;
    settings.defaults(); options_return = kHome; route[0] = 0;
    service.init();
  }
};

inline const char* group_label(const char* g) {
  if (!strcmp(g, "powertrain")) return "Powertrain";
  if (!strcmp(g, "chassis")) return "Chassis";
  if (!strcmp(g, "body")) return "Body";
  if (!strcmp(g, "infotainment")) return "Infotainment";
  if (!strcmp(g, "driver_assist")) return "Driver assistance";
  if (!strcmp(g, "comfort")) return "Comfort";
  return g;
}
inline int state_tone(const Result& r) {
  switch (r.state) {
    case kClean: case kCleared: return cards::kGood;
    case kFaulted: case kStillFaulted: return cards::kBad;
    case kNoAnswer: case kClearNoAnswer: case kBusyState:
      return cards::kWarn;
    case kNotFitted: return cards::kNeutral;  // absent by design
    default: return cards::kNeutral;
  }
}

struct View {
  nbt::ui::ItemList<48> items;
  int actions[48];
  int action_arg[48];
  nbt::ui::Dialog dialog;
  nbt::ui::Custom custom;
  cards::Model model;
  cards::Hits hits;
  // Touch rectangles are recorded by draw_cb and must survive the
  // per-frame build(): the renderer only redraws when custom.key
  // changes, so clearing them in build() left every tap on a static
  // screen hitting an empty list. hits_key fingerprints layout +
  // actions; a tap is honoured only while the drawn rectangles
  // belong to the current build (screen/action change = one frame
  // of no-touch until show() draws the new screen).
  uint32_t hits_key, drawn_hits_key;
  char title[96];
  char status[64];
  char dialog_title[64];
  char dialog_text[256];
  char text[48][96];
  char sub[48][96];
  char pill[48][48];
  char detail[48][48];
  View() : hits_key(0), drawn_hits_key(0) {
    memset(actions, 0, sizeof(actions));
    hits.clear();
  }

  static int draw_cb(void* ctx, const nbt::ui::DrawContext& where) {
    View* v = static_cast<View*>(ctx);
    cards::Canvas cv;
    cv.screen = where.screen; cv.c = &where.colors; cv.f = where.fonts;
    cv.L = where.left; cv.T = where.top; cv.R = where.right;
    cv.B = where.bottom; cv.W = where.right - where.left;
    cv.H = where.bottom - where.top; cv.focus = where.focus;
    cv.hits = &v->hits; cv.ok = true;
    const int rc = cv.draw(v->model);
    v->drawn_hits_key = v->hits_key;
    return rc;
  }
  static int hit_cb(void* ctx, int x, int y) {
    View* v = static_cast<View*>(ctx);
    if (!v->hits_key || v->hits_key != v->drawn_hits_key) return -1;
    return v->hits.at(x, y);
  }
  void add(const char* text_, int action, int arg, int icon, int tone,
           const char* sub_ = NULL, const char* pill_ = NULL,
           const char* detail_ = NULL, int dot = -1) {
    const size_t i = items.count();
    if (i >= 48) return;
    snprintf(text[i], sizeof(text[i]), "%s", text_);
    snprintf(sub[i], sizeof(sub[i]), "%s", sub_ ? sub_ : "");
    snprintf(pill[i], sizeof(pill[i]), "%s", pill_ ? pill_ : "");
    snprintf(detail[i], sizeof(detail[i]), "%s", detail_ ? detail_ : "");
    items.add(text[i], nbt::ui::kItemEntry, pill_ ? pill[i] : NULL, 0);
    if (detail_) items.set_detail(i, detail[i]);
    actions[i] = action; action_arg[i] = arg;
    cards::Tile& t = model.tiles[model.tile_count++];
    t.title = text[i];
    t.sub = sub[i][0] ? sub[i] : NULL;
    t.pill = pill[i][0] ? pill[i] : NULL;
    t.detail = detail[i][0] ? detail[i] : NULL;
    t.icon = icon; t.tone = tone; t.dot = dot;
  }
  void stat(int i, const char* value, const char* label, int tone) {
    snprintf(model.stats[i].value, sizeof(model.stats[i].value), "%s", value);
    snprintf(model.stats[i].label, sizeof(model.stats[i].label), "%s", label);
    model.stats[i].tone = tone;
    if (model.stat_count < i + 1) model.stat_count = i + 1;
  }
  void stat_num(int i, int value, const char* label, int tone) {
    char v[24]; snprintf(v, sizeof(v), "%d", value);
    stat(i, v, label, tone);
  }
  void part_footer(const AppState* s = NULL) {
    if (s && s->route[0])
      snprintf(model.footer, sizeof(model.footer), "%s", s->route);
    else
      snprintf(model.footer, sizeof(model.footer),
               "Bridge only: 12 of 36 ECUs");
  }

  void build(const AppState& s, nbt::ui::Page& p, size_t focus_ = 0) {
    items.clear();
    memset(actions, 0, sizeof(actions));
    model.init();
    // hits NOT cleared here: see hits_key above. Canvas::draw
    // clears and re-records them when it actually repaints.
    p = nbt::ui::Page();
    p.items = &items;
    const Engine& e = s.engine;
    const bool scanned = e.scanned_once || e.faulted_ecus() > 0 ||
                         e.count_state(kClean) > 0;
    if (s.screen == kWorking) {
      const bool clearing = s.work_phase[0] == 'C';
      snprintf(title, sizeof(title), "        %s",
               clearing ? "CLEARING" : "SCANNING");
      p.title = title; p.busy = true;
      snprintf(status, sizeof(status), "%d of %d", s.work_done,
               s.work_total);
      p.status = status;
      model.layout = cards::kLayoutWorking;
      if (s.work_phase[0] == 'R')
        snprintf(model.pill, sizeof(model.pill), "%s silent ECUs",
                 s.work_phase);
      else if (s.work_batch >= 1 && s.work_batch <= s.work_batch_total)
        snprintf(model.pill, sizeof(model.pill), "%s batch %d of %d",
                 clearing ? "Clearing" : "Scanning", s.work_batch,
                 s.work_batch_total);
      else
        snprintf(model.pill, sizeof(model.pill), "%s",
                 clearing ? "Clearing fault codes" : "Scanning for faults");
      model.progress = s.work_total > 0 ? s.work_done * 100 / s.work_total : 0;
      if (s.work_current >= 0) {
        snprintf(model.headline, sizeof(model.headline), "%s",
                 kEcus[s.work_current].name);
        snprintf(model.sub, sizeof(model.sub),
                 "%s - Batch %d/%d - ECU %d/%d",
                 group_label(kEcus[s.work_current].group),
                 s.work_batch >= 1 ? s.work_batch : 1,
                 s.work_batch_total,
                 s.work_done + 1, s.work_total);
      } else {
        snprintf(model.headline, sizeof(model.headline), "Starting");
        snprintf(model.sub, sizeof(model.sub), "Waking the ECUs up");
      }
      snprintf(model.note, sizeof(model.note), "So far");
      stat_num(0, e.faulted_ecus(), "With faults", cards::kBad);
      stat_num(1, e.count_state(kClean) + e.count_state(kCleared), "Clean",
               cards::kGood);
      stat_num(2, e.no_answer(), "No answer", cards::kWarn);
      if (e.single_dme())
        snprintf(model.note, sizeof(model.note),
                 "So far - single DME (DME2 not fitted)");
      snprintf(model.footer, sizeof(model.footer),
               "Cancel stops between ECUs. A clear already sent is "
               "always checked again.");
      add("Cancel", kActCancelWork, 0, cards::kIconStop, cards::kBad,
          clearing ? "Stops after this ECU" : "Stops the scan");
    } else if (s.screen == kList) {
      p.title = "        ECUS";
      snprintf(status, sizeof(status), "%d faulted", e.faulted_ecus());
      p.status = status;
      model.layout = cards::kLayoutList;
      snprintf(model.headline, sizeof(model.headline), "%d ECUs",
               active_count());
      if (e.faulted_ecus() > 0) {
        snprintf(model.pill, sizeof(model.pill), "%d with faults%s",
                 e.faulted_ecus(),
                 e.single_dme() ? " - single DME" : "");
        model.pill_tone = cards::kWarn;
      } else if (scanned) {
        snprintf(model.pill, sizeof(model.pill), "All clear%s",
                 e.single_dme() ? " - single DME" : "");
        model.pill_tone = cards::kGood;
      } else if (e.single_dme()) {
        snprintf(model.pill, sizeof(model.pill), "Single DME");
        model.pill_tone = cards::kInfo;
      } else {
        snprintf(model.pill, sizeof(model.pill), "Not scanned yet");
        model.pill_tone = cards::kNeutral;
      }
      for (int k = 0; k < active_count(); ++k) {
        const int i = active_index(k);
        char v[40], d[16];
        state_label(e.r[i], v, sizeof(v));
        snprintf(d, sizeof(d), "%02X", kEcus[i].addr);
        char nm[96];
        snprintf(nm, sizeof(nm), "%s", kEcus[i].name);
        if (strlen(nm) > 24) {
          char* paren = strstr(nm, " (");
          if (paren) *paren = 0;
        }
        add(nm, kActEcu, i, cards::kIconNone, state_tone(e.r[i]),
            NULL, v, d, state_tone(e.r[i]));
      }
    } else if (s.screen == kDetail) {
      const int i = s.detail;
      const Result& r = e.r[i];
      snprintf(title, sizeof(title), "        %s", kEcus[i].name);
      p.title = title;
      p.status = group_label(kEcus[i].group);
      model.layout = cards::kLayoutDetail;
      char v[40]; state_label(r, v, sizeof(v));
      snprintf(model.pill, sizeof(model.pill), "%s", v);
      model.pill_tone = state_tone(r);
      const bool faulted = r.state == kFaulted || r.state == kStillFaulted;
      if (r.state == kNotFitted) {
        // Pill is hero-card width ("NOT FITTED - SINGLE DME" would
        // ellipsize); headline + info tile carry the full wording.
        snprintf(model.pill, sizeof(model.pill), "SINGLE DME");
        model.pill_tone = cards::kNeutral;
        model.hero_icon = cards::kIconCheck;
        model.hero_icon_tone = cards::kNeutral;
        snprintf(model.headline, sizeof(model.headline), "Not fitted");
      } else if (faulted) {
        snprintf(model.big, sizeof(model.big), "%d", r.code_count);
        model.big_tone = cards::kBad;
        snprintf(model.headline, sizeof(model.headline), "fault code%s",
                 r.code_count == 1 ? "" : "s");
      } else if (r.state == kClean || r.state == kCleared) {
        model.hero_icon = cards::kIconCheck;
        model.hero_icon_tone = cards::kGood;
        snprintf(model.headline, sizeof(model.headline), "%s",
                 r.state == kCleared ? "Cleared" : "Clean");
      } else {
        model.hero_icon = cards::kIconAlert;
        model.hero_icon_tone = state_tone(r);
        snprintf(model.headline, sizeof(model.headline), "%s", v);
      }
      if (r.ident[0])
        snprintf(model.sub, sizeof(model.sub),
                 "%s - address %02X\nPart number %s", kEcus[i].sgdb,
                 kEcus[i].addr, r.ident);
      else
        snprintf(model.sub, sizeof(model.sub), "%s - address %02X",
                 kEcus[i].sgdb, kEcus[i].addr);
      if (r.state == kNotFitted)
        snprintf(model.footer, sizeof(model.footer),
                 "Single DME: no DME2 on this car.");
      else if (r.state == kNoAnswer || r.state == kClearNoAnswer)
        snprintf(model.footer, sizeof(model.footer),
                 "No answer is not missing. Check power, re-scan.");
      else
        snprintf(model.footer, sizeof(model.footer),
                 "Back for the ECU list");
      if (faulted && bridge_can_clear(kEcus[i].addr)) {
        char cv[40];
        snprintf(cv, sizeof(cv), "%d code%s", r.code_count,
                 r.code_count == 1 ? "" : "s");
        add("Clear this ECU", kActClearOne, i, cards::kIconCheck,
            cards::kBad, "Re-read after", cv);
      } else if (faulted) {
        add("Codes only", kActNone, 0, cards::kIconAlert,
            cards::kWarn, "Clear not in bridge policy");
      }
      add("Re-scan", kActRescanOne, i, cards::kIconRescan, cards::kInfo,
          "Ask this ECU again");
      model.action_count = model.tile_count;
      if (r.state == kNotFitted)
        // Info tile in the code area (not an action): replaces the
        // misleading "No fault codes stored" empty panel.
        add("NOT FITTED", kActNone, 0, cards::kIconBolt,
            cards::kNeutral,
            "Single DME. Excluded from clears.");
      for (int c = 0; c < r.stored; ++c) {
        char t[96], cv[48];
        snprintf(t, sizeof(t), "%02X%02X%02X", r.codes[c][0],
                 r.codes[c][1], r.codes[c][2]);
        const KnownDtc* kn = known_dtc(r.codes[c]);
        snprintf(cv, sizeof(cv), "%s",
                 status_pill(r.codes[c][3]) == kPillActive
                     ? "ACTIVE"
                     : pill_label(status_pill(r.codes[c][3])));
        char sub[96];
        const CatalogEntry* cat = catalog_lookup(kEcus[i].addr, r.codes[c]);
        if (kn && kn->obd[0])
          snprintf(sub, sizeof(sub), "%s - %s",
                   subsystem_short(r.codes[c][0]), kn->obd);
        else if (cat)
          snprintf(sub, sizeof(sub), "%s", cat->title);
        else
          snprintf(sub, sizeof(sub), "%s", subsystem_short(r.codes[c][0]));
        add(t, kActDtc, c, cards::kIconAlert, cards::kBad, sub, cv);
      }
      if (r.truncated) {
        char t[96];
        snprintf(t, sizeof(t), "+ %d more", r.code_count - r.stored);
        add(t, kActNone, 0, cards::kIconNone, cards::kNeutral, NULL,
            "not shown");
      }
      snprintf(model.note, sizeof(model.note), "%s",
               r.state == kNotFitted
                   ? "DME mode is in Options (Auto / Twin / Single)."
                   : s.settings.freeze_frame
                         ? "Tap a code for breakdown, causes and "
                           "freeze-frame."
                         : "Tap a code for breakdown and causes.");
    } else if (s.screen == kDtc) {
      const int i = s.dtc_ecu; const Result& r = e.r[i];
      const int c = s.dtc_index < r.stored ? s.dtc_index : 0;
      const uint8_t* code = r.codes[c];
      const KnownDtc* kn = known_dtc(code);
      const CatalogEntry* cat = catalog_lookup(kEcus[i].addr, code);
      const ObdCc0* cc0 = kn ? obd_cc0(kn->obd) : NULL;
      snprintf(title, sizeof(title), "        %02X%02X%02X%s%s", code[0],code[1],code[2],
               kn?"  ":"", kn?kn->obd:"");
      p.title = title; p.status = kEcus[i].name;
      model.layout = cards::kLayoutDetail;
      snprintf(model.pill, sizeof(model.pill), "%s", pill_label(status_pill(code[3])));
      model.pill_tone = status_pill(code[3])==kPillActive?cards::kBad:
                        status_pill(code[3])==kPillShadow?cards::kWarn:cards::kNeutral;
      snprintf(model.big, sizeof(model.big), "%02X%02X%02X", code[0],code[1],code[2]);
      model.big_tone = cards::kBad;
      snprintf(model.headline, sizeof(model.headline), "%s",
               kn?kn->title:cat?cat->title:subsystem_label(code[0]));
      if (kn || kEcus[i].addr == 0x12 || kEcus[i].addr == 0x13)
        snprintf(model.sub, sizeof(model.sub), "%02X %s\n%s",
                 code[0], subsystem_short(code[0]),
                 kn?kn->explain:cat?"User-supplied title."
                                    :"Generic decode only. Confirm service text.");
      else
        snprintf(model.sub, sizeof(model.sub), "%s",
                 cat?"User-supplied title."
                    :"Generic decode only. Confirm service text.");
      snprintf(model.footer, sizeof(model.footer), "%s",
               kn&&kn->verified?"Verified text. Not a diagnosis."
               :cat?"Catalogue text. Not a diagnosis."
                   :"Generic guidance - not a diagnosis.");
      add("Save snapshot", kActSaveSnapshot, 0, cards::kIconCheck, cards::kGood,
          "Save snapshot file");
      if (bridge_can_clear(kEcus[i].addr))
        add("Clear this ECU", kActClearOne, i, cards::kIconStop,
            cards::kBad, "Re-read after");
      else
        add("Codes only", kActNone, 0, cards::kIconAlert, cards::kWarn,
            "Clear not in bridge policy");
      model.action_count = 2;
      // Info rows: title carries the text (detail layout shows titles).
      char row[96];
      snprintf(row,sizeof(row),"Causes: %s",
               kn?kn->causes:cat&&cat->causes[0]?cat->causes:"ISTA test plan");
      add(row, kActNone, 0, cards::kIconAlert, cards::kWarn);
      snprintf(row,sizeof(row),"Drive: %s",kn?kn->drive:"Drive gently. Flashing MIL: reduce load.");
      add(row, kActNone, 0, cards::kIconCheck, cards::kInfo);
      if (cc0) {  // CC0 generic-OBD causes for the mapped OBD code
        snprintf(row,sizeof(row),"OBD1: %s",cc0->cause1);
        add(row, kActNone, 0, cards::kIconList, cards::kInfo);
        snprintf(row,sizeof(row),"OBD2: %s",cc0->cause2);
        add(row, kActNone, 0, cards::kIconList, cards::kInfo);
      }
      // Freeze-frame in the full-width note: a chip truncates the
      // values (and their units) before they can be read.
      if (!s.settings.freeze_frame)
        snprintf(model.note, sizeof(model.note),
                 "Freeze-frame off in Options  -  Status %02X", code[3]);
      else {
        char fz[160];
        format_freeze_units(s.freeze[0]?s.freeze:(kn?kn->freeze_mock:"not captured"),
                            s.settings.units, fz, sizeof(fz));
        snprintf(model.note, sizeof(model.note), "Freeze: %s", fz);
      }
    } else if (s.screen == kSaved) {
      p.title = "///M  SAVED LOGS"; p.status = "dtc_store.json";
      model.layout = cards::kLayoutHomeTiles;
      snprintf(model.pill, sizeof(model.pill), "%d saved", s.saved_count);
      model.pill_tone = cards::kInfo;
      model.hero_icon = cards::kIconList; model.hero_icon_tone = cards::kInfo;
      snprintf(model.headline, sizeof(model.headline), "Saved snapshots");
      snprintf(model.sub, sizeof(model.sub), "%s",
               s.settings.auto_save
                   ? "Auto-saves after scan and clear. "
                     "Compare before/after repairs."
                   : "Auto-save is off in Options. "
                     "Save a snapshot manually to keep one.");
      part_footer(&s);
      add("Save snapshot now", kActSaveSnapshot, 0, cards::kIconCheck,
          cards::kGood, "Current scan results");
      add("Scan", kActScanAll, 0, cards::kIconScan, cards::kInfo,
          "Rescan covered ECUs");
      add("Home", kActHome, 0, cards::kIconHome, cards::kNeutral, "Back to start");
      add("Exit", kActExit, 0, cards::kIconStop, cards::kBad,
          "Leave the app", "Exit");
    } else if (s.screen == kBatches) {
      p.title = "///M  BATCHES";
      snprintf(status, sizeof(status), "%d at a time",
               s.settings.batch_size);
      p.status = status;
      model.layout = cards::kLayoutList;
      snprintf(model.headline, sizeof(model.headline),
               "%d batches of %d",
               batch_count_for(s.settings.batch_size, active_count()),
               s.settings.batch_size);
      snprintf(model.pill, sizeof(model.pill), "%s",
               s.route[0] ? s.route : "12 of 36 ECUs");
      model.pill_tone = cards::kInfo;
      const int bs = s.settings.batch_size;
      const int nb = batch_count_for(bs, active_count());
      for (int b = 0; b < nb; ++b) {
        char nm[96], v[48], d[16];
        const int lo = batch_lo_for(b, bs);
        const int hi = batch_hi_for(b, bs, active_count());
        snprintf(nm, sizeof(nm), "Batch %d", b + 1);
        snprintf(d, sizeof(d), "%d-%d", lo + 1, hi);
        if (e.batch_faulted(b, bs) > 0)
          snprintf(v, sizeof(v), "%d faulted", e.batch_faulted(b, bs));
        else if (e.batch_scanned(b, bs) == hi - lo)
          snprintf(v, sizeof(v), "Scanned");
        else if (e.batch_scanned(b, bs) > 0)
          snprintf(v, sizeof(v), "%d of %d scanned",
                   e.batch_scanned(b, bs), hi - lo);
        else
          snprintf(v, sizeof(v), "Not scanned");
        add(nm, kActBatch, b, cards::kIconScan,
            e.batch_faulted(b, bs) ? cards::kBad : cards::kInfo,
            NULL, v, d,
            e.batch_faulted(b, bs) ? cards::kBad : cards::kNeutral);
      }
      char allv[48];
      snprintf(allv, sizeof(allv), "%d batches", nb);
      add("Scan all 12", kActScanAll, 0, cards::kIconScan, cards::kInfo,
          NULL, allv, "12", cards::kInfo);
      add("Clear all", kActClearAll, 0, cards::kIconCheck,
          e.faulted_ecus() ? cards::kBad : cards::kNeutral,
          NULL, "per batch", "ALL",
          e.faulted_ecus() ? cards::kBad : cards::kNeutral);
    } else if (s.screen == kBatch) {
      const int bs = s.settings.batch_size;
      const int nb = batch_count_for(bs, active_count());
      const int b = s.batch < 0 ? 0 : (s.batch >= nb ? nb - 1 : s.batch);
      const int lo = batch_lo_for(b, bs);
      const int hi = batch_hi_for(b, bs, active_count());
      snprintf(title, sizeof(title), "///M  BATCH %d OF %d", b + 1, nb);
      p.title = title;
      snprintf(status, sizeof(status), "%d ECUs", hi - lo);
      p.status = status;
      model.layout = cards::kLayoutHomeTiles;
      snprintf(model.pill, sizeof(model.pill), "Batch %d of %d", b + 1,
               nb);
      model.pill_tone = cards::kInfo;
      if (e.batch_faulted(b, bs) > 0) {
        snprintf(model.big, sizeof(model.big), "%d",
                 e.batch_faulted_codes(b, bs));
        model.big_tone = cards::kBad;
        snprintf(model.headline, sizeof(model.headline),
                 "codes in %d ECU%s", e.batch_faulted(b, bs),
                 e.batch_faulted(b, bs) == 1 ? "" : "s");
      } else {
        model.hero_icon = cards::kIconScan;
        model.hero_icon_tone = cards::kInfo;
        snprintf(model.headline, sizeof(model.headline), "%s",
                 e.batch_scanned(b, bs) == hi - lo ? "Batch scanned"
                                                  : "Ready to scan");
      }
      // Address list for this batch.
      int w = snprintf(model.sub, sizeof(model.sub), "ECUs");
      for (int k = lo; k < hi; ++k)
        w += snprintf(model.sub + w, sizeof(model.sub) - w, " %02X",
                      kEcus[active_index(k)].addr);
      snprintf(model.footer, sizeof(model.footer),
               "Every clear is re-read");
      char sv[40], ssub[96];
      snprintf(sv, sizeof(sv), "%d ECUs", hi - lo);
      snprintf(ssub, sizeof(ssub), "Ask these %d ECUs", hi - lo);
      add("Scan batch", kActScanBatch, b, cards::kIconScan, cards::kInfo,
          ssub, sv);
      char cv[48];
      if (e.batch_faulted(b, bs))
        snprintf(cv, sizeof(cv), "%d ECU%s", e.batch_faulted(b, bs),
                 e.batch_faulted(b, bs) == 1 ? "" : "s");
      else
        snprintf(cv, sizeof(cv), "None");
      add("Clear batch", kActClearBatch, b, cards::kIconCheck,
          e.batch_faulted(b, bs) ? cards::kBad : cards::kNeutral,
          "Re-read after", cv);
      add("View ECUs", kActViewList, 0, cards::kIconList, cards::kNeutral,
          "Each ECU and its codes");
      add("Exit", kActExit, 0, cards::kIconStop, cards::kBad,
          "Leave the app", "Exit");
      model.action_count = model.tile_count;
      snprintf(model.note, sizeof(model.note),
               "Scan and clear run %d ECUs at a time.", bs);

    } else if (s.screen == kService) {
      // Service (beta), read-only: CBS items from the car + the
      // manual log. Push a log entry to edit it. Back goes Home.
      p.title = "///M  SERVICE (BETA)";
      p.status = "Beta";
      model.layout = cards::kLayoutList;
      snprintf(model.headline, sizeof(model.headline),
               "Service (beta)");
      snprintf(model.pill, sizeof(model.pill), "BETA");
      model.pill_tone = cards::kWarn;
      const ServiceState& sv = s.service;
      char rv[48];
      if (sv.read_done)
        snprintf(rv, sizeof(rv), "%d items", sv.item_count);
      else
        snprintf(rv, sizeof(rv), "Not read");
      add("Read service", kActServiceRead, 0, cards::kIconRescan,
          cards::kInfo, NULL, rv, "from car", cards::kInfo);
      char av[48];
      snprintf(av, sizeof(av), "%d saved", sv.log.count);
      add("Add entry", kActLogAdd, 0, cards::kIconCheck,
          cards::kGood, NULL, av, "your log", cards::kGood);
      if (sv.item_count == 0) {
        add(sv.read_done ? "No service items answered"
                         : "No service reading yet",
            kActNone, 0, cards::kIconAlert, cards::kWarn, NULL,
            "Beta", "Read service", cards::kWarn);
      }
      for (int i = 0; i < sv.item_count; ++i) {
        const CbsItem& it = sv.items[i];
        char left[48], due[48];
        cbs_format_remaining(it, left, sizeof(left));
        cbs_format_due(it, due, sizeof(due));
        const int tone = cbs_tone(it) == 3 ? cards::kBad
                         : cbs_tone(it) == 2 ? cards::kWarn
                         : cbs_tone(it) == 1 ? cards::kGood
                                             : cards::kNeutral;
        add(cbs_item_name(it.id), kActCbsItem, i, cards::kIconNone,
            tone, NULL, left, due, tone);
      }
      add("Your service log", kActNone, 0, cards::kIconList,
          cards::kNeutral, NULL, av, "newest first",
          cards::kNeutral);
      // Fit the 48-row cap: CBS items first, then newest entries.
      int shown = 0;
      for (int i = 0; i < sv.log.count &&
                      model.tile_count < 46; ++i, ++shown) {
        const ServiceEntry& e = sv.log.entries[i];
        char det[48];
        if (e.notes[0])
          snprintf(det, sizeof(det), "%d km - %s", e.km, e.notes);
        else
          snprintf(det, sizeof(det), "%d km", e.km);
        add(e.item, kActLogEntry, i, cards::kIconNone,
            cards::kInfo, NULL, e.date, det, cards::kInfo);
      }
      if (shown < sv.log.count) {
        char more[96];
        snprintf(more, sizeof(more), "+ %d older entries",
                 sv.log.count - shown);
        add(more, kActNone, 0, cards::kIconNone, cards::kNeutral,
            NULL, "in log file", NULL, cards::kNeutral);
      }
      add("Home", kActHome, 0, cards::kIconHome, cards::kNeutral,
          NULL, "Back", "go back", cards::kNeutral);
    } else if (s.screen == kServiceEdit) {
      // Manual entry editor: tilt left/right adjusts the focused
      // row, push steps bigger (date +30 days, km +1000, presets
      // cycle). Save writes service-log.tsv at once.
      p.title = "///M  SERVICE ENTRY";
      p.status = "Tilt adjusts";
      model.layout = cards::kLayoutList;
      const ServiceState& sv = s.service;
      snprintf(model.headline, sizeof(model.headline), "%s",
               sv.edit_index < 0 ? "Add service entry"
                                 : "Edit service entry");
      snprintf(model.pill, sizeof(model.pill), "BETA");
      model.pill_tone = cards::kWarn;
      const ServiceEntry& d = sv.draft;
      add("Item", kActEditRow, 0, cards::kIconManual, cards::kInfo,
          NULL, d.item, "tilt / push", cards::kInfo);
      add("Date", kActEditRow, 1, cards::kIconList, cards::kInfo,
          NULL, d.date, "tilt 1d push 30d", cards::kInfo);
      char kv[48];
      snprintf(kv, sizeof(kv), "%d km", d.km);
      add("Km", kActEditRow, 2, cards::kIconPulse, cards::kInfo,
          NULL, kv, "tilt 100 push 1000", cards::kInfo);
      add("Notes", kActEditRow, 3, cards::kIconList, cards::kInfo,
          NULL, d.notes[0] ? d.notes : "(blank)", "tilt / push",
          cards::kInfo);
      add("Save entry", kActEditSave, 0, cards::kIconCheck,
          cards::kGood, NULL, "Save", "writes log", cards::kGood);
      if (sv.edit_index >= 0)
        add("Delete entry", kActEditDelete, 0, cards::kIconStop,
            cards::kBad, NULL, "Delete", "asks first",
            cards::kBad);
      add("Cancel", kActEditCancel, 0, cards::kIconBack,
          cards::kNeutral, NULL, "Back", "no save",
          cards::kNeutral);
    } else if (s.screen == kOptions) {
      // Wheel scrolls, push changes the focused setting, Back returns,
      // Exit leaves the app. Values persist to settings.json at once.
      p.title = "///M  OPTIONS";
      p.status = "Tap / wheel";
      model.layout = cards::kLayoutList;
      snprintf(model.headline, sizeof(model.headline), "Options");
      snprintf(model.pill, sizeof(model.pill), "Saved on this car");
      model.pill_tone = cards::kInfo;
      char bv[48];
      snprintf(bv, sizeof(bv), "%d ECUs", s.settings.batch_size);
      add("Batch size", kActSetBatch, 0, cards::kIconScan,
          cards::kInfo, NULL, bv, "tap = change", cards::kInfo);
      add("Auto-save snapshots", kActSetAutoSave, 0, cards::kIconCheck,
          s.settings.auto_save ? cards::kGood : cards::kNeutral,
          NULL, s.settings.auto_save ? "On" : "Off",
          "scan / clear", s.settings.auto_save ? cards::kGood : cards::kNeutral);
      add("Freeze-frame", kActSetFreeze, 0, cards::kIconPulse,
          s.settings.freeze_frame ? cards::kWarn : cards::kNeutral,
          NULL, s.settings.freeze_frame ? "On" : "Off",
          "code opens",
          s.settings.freeze_frame ? cards::kWarn : cards::kNeutral);
      add("Units", kActSetUnits, 0, cards::kIconList, cards::kInfo,
          NULL, units_label(s.settings.units),
          units_detail(s.settings.units), cards::kInfo);
      add("DME mode", kActSetDmeMode, 0, cards::kIconBolt,
          s.settings.dme_mode == kDmeAuto ? cards::kInfo
                                          : cards::kWarn,
          NULL, dme_mode_label(s.settings.dme_mode),
          dme_mode_detail(s.settings.dme_mode),
          s.settings.dme_mode == kDmeAuto ? cards::kInfo
                                          : cards::kWarn);
      add("Done", kActBack, 0, cards::kIconBack, cards::kNeutral,
          NULL, "Back", "go back", cards::kNeutral);
      add("Exit", kActExit, 0, cards::kIconStop, cards::kBad,
          NULL, "Exit", "leave app", cards::kBad);
    } else if (s.screen == kSummary) {
      p.title = "///M  CLEAR RESULT";
      p.status = "Checked again";
      model.layout = cards::kLayoutSummary;
      const ClearSummary& c = s.summary;
      snprintf(model.pill, sizeof(model.pill), "Done");
      model.pill_tone = cards::kGood;
      snprintf(model.big, sizeof(model.big), "%d", c.verified);
      model.big_tone = cards::kGood;
      snprintf(model.headline, sizeof(model.headline), "ECUs cleared");
      snprintf(model.sub, sizeof(model.sub), "%s",
               c.not_fitted
                   ? "Every clear was re-read. DME2 not fitted "
                     "(single DME), not cleared."
                   : "Every clear was re-read.");
      struct { int v; const char* label; int tone; } cc[4] = {
          {c.still, "Still faulted", cards::kBad},
          {c.no_answer, "No answer after clear", cards::kWarn},
          {c.not_parked, "Not cleared", cards::kWarn},
          {c.not_attempted, "Not attempted", cards::kNeutral}};
      for (int i = 0; i < 4; ++i) {
        snprintf(model.cards[i].value, sizeof(model.cards[i].value), "%d",
                 cc[i].v);
        snprintf(model.cards[i].label, sizeof(model.cards[i].label), "%s",
                 cc[i].label);
        model.cards[i].tone = cc[i].v ? cc[i].tone : cards::kNeutral;
      }
      model.card_count = 4;
      snprintf(model.note, sizeof(model.note),
               "Refused %d   -   Busy %d   -   ECU refused %d   -   "
               "Errors %d", c.refused, c.busy, c.nrc, c.error);
      add("View ECUs", kActViewList, 0, cards::kIconList, cards::kInfo,
          "12 covered ECUs");
      add("Scan again", kActScanAll, 0, cards::kIconScan, cards::kInfo,
          "12 bridge ECUs");
      add("Home", kActHome, 0, cards::kIconHome, cards::kNeutral,
          "Start");
      add("Exit", kActExit, 0, cards::kIconStop, cards::kBad,
          "Leave app", "Exit");
    } else {  // kHome
      p.title = "///M  ENGINE CODES";
      p.status = "F90 M5";
      model.layout = cards::kLayoutHomeTiles;
      if (!s.diag_available) {
        snprintf(model.pill, sizeof(model.pill), "Not connected");
        model.pill_tone = cards::kBad;
        model.hero_icon = cards::kIconAlert;
        model.hero_icon_tone = cards::kBad;
        snprintf(model.headline, sizeof(model.headline), "Not connected");
        snprintf(model.sub, sizeof(model.sub),
                 "No bridge diag channel. "
                 "Check the app permissions.");
      } else if (!scanned) {
        snprintf(model.pill, sizeof(model.pill), "Ready");
        model.pill_tone = cards::kGood;
        model.hero_icon = cards::kIconScan;
        model.hero_icon_tone = cards::kInfo;
        snprintf(model.headline, sizeof(model.headline), "Ready to scan");
        snprintf(model.sub, sizeof(model.sub),
                 "Only 12 of 36 ECUs can be scanned in this "
                 "build. The other 24 are not asked.");
      } else if (e.faulted_ecus() > 0) {
        snprintf(model.pill, sizeof(model.pill), "Faults found");
        model.pill_tone = cards::kWarn;
        snprintf(model.big, sizeof(model.big), "%d", e.faulted_codes());
        model.big_tone = cards::kBad;
        snprintf(model.headline, sizeof(model.headline),
                 "codes in %d ECU%s", e.faulted_ecus(),
                 e.faulted_ecus() == 1 ? "" : "s");
        snprintf(model.sub, sizeof(model.sub), "%s",
                 e.single_dme()
                     ? "Single DME - DME2 not fitted. "
                       "Every clear is re-read."
                     : "Every clear is re-read.");
        stat_num(0, e.count_state(kClean), "Clean", cards::kGood);
        stat_num(1, e.count_state(kCleared), "Cleared", cards::kGood);
        stat_num(2, e.no_answer(), "Silent", cards::kWarn);
      } else {
        snprintf(model.pill, sizeof(model.pill), "All clear");
        model.pill_tone = cards::kGood;
        snprintf(model.big, sizeof(model.big), "0");
        model.big_tone = cards::kGood;
        snprintf(model.headline, sizeof(model.headline), "fault codes");
        snprintf(model.sub, sizeof(model.sub), "%s",
                 e.single_dme()
                     ? "Single DME - DME2 not fitted. Nothing "
                       "stored in the ECUs that answered."
                     : "Nothing stored in the ECUs that answered.");
        stat_num(0, e.count_state(kClean), "Clean", cards::kGood);
        stat_num(1, e.count_state(kCleared), "Cleared", cards::kGood);
        stat_num(2, e.no_answer(), "Silent", cards::kWarn);
      }
      part_footer(&s);
      char sv[40], fv[48], cv[48];
      snprintf(sv, sizeof(sv), "%d ECUs", active_count());
      char scansub[96];
      snprintf(scansub, sizeof(scansub), "12 ECUs, batch of %d",
               s.settings.batch_size);
      add("Scan", kActScanAll, 0, cards::kIconScan, cards::kInfo,
          scansub, sv);
      if (!scanned) snprintf(fv, sizeof(fv), "Not scanned");
      else if (e.faulted_ecus())
        snprintf(fv, sizeof(fv), "%d faulted", e.faulted_ecus());
      else snprintf(fv, sizeof(fv), "All clear");
      add("View ECUs", kActViewList, 0, cards::kIconList, cards::kNeutral,
          "Each ECU and its codes", fv);
      if (e.faulted_ecus())
        snprintf(cv, sizeof(cv), "%d faulted", e.faulted_ecus());
      else
        snprintf(cv, sizeof(cv), "%d x %d",
                 batch_count_for(s.settings.batch_size, active_count()),
                 s.settings.batch_size);
      char bsub[96];
      snprintf(bsub, sizeof(bsub), "Scan/clear %d at a time",
               s.settings.batch_size);
      add("Batches", kActBatches, 0, cards::kIconList,
          e.faulted_ecus() ? cards::kBad : cards::kInfo, bsub, cv);
      char lv[48]; snprintf(lv, sizeof(lv), "%d saved", s.saved_count);
      add("Saved logs", kActSaved, 0, cards::kIconList, cards::kNeutral,
          s.settings.auto_save ? "Before/after snapshots"
                               : "Auto-save off", lv);
      char ov[48];
      snprintf(ov, sizeof(ov), "batch %d", s.settings.batch_size);
      {
        char svc[48];
        if (s.service.read_done)
          snprintf(svc, sizeof(svc), "%d items", s.service.item_count);
        else if (s.service.log.count)
          snprintf(svc, sizeof(svc), "%d log entries",
                   s.service.log.count);
        else
          snprintf(svc, sizeof(svc), "Beta");
        add("Service (beta)", kActService, 0, cards::kIconShield,
            cards::kWarn, "Service due + your log", svc);
      }
      add("Options", kActOptions, 0, cards::kIconManual, cards::kInfo,
          "Batch, DME mode, units", ov);
      // Direct touch/wheel exit on Home (Back and MENU also leave).
      add("Exit", kActExit, 0, cards::kIconStop, cards::kBad,
          "Leave the app", "Exit");
    }
    p.header.gear = true;  // OPTION key / gear opens Options
    custom.draw = &View::draw_cb;
    custom.hit = &View::hit_cb;
    custom.context = this;
    // Focus in the redraw key or the wheel moves focus invisibly
    // (see cards::model_key_focus). Clamp to the focus slots built
    // (items + header gear/tabs), never past them.
    if (p.slots() > 0 && focus_ >= p.slots()) focus_ = p.slots() - 1;
    p.focus = focus_;
    custom.key = cards::model_key_focus(model, focus_);
    hits_key = 2166136261u;
    hits_key = (hits_key ^ (uint32_t)(model.layout + 7)) * 16777619u;
    hits_key = (hits_key ^ (uint32_t)items.count()) * 16777619u;
    for (size_t i = 0; i < items.count(); ++i) {
      hits_key = (hits_key ^ (uint32_t)(actions[i] * 131 +
                                        action_arg[i] + 17)) * 16777619u;
    }
    if (!hits_key) hits_key = 1;
    p.custom = &custom;
    if (s.service.pending_delete >= 0 &&
        s.service.pending_delete < s.service.log.count) {
      dialog = nbt::ui::Dialog();
      const ServiceEntry& e =
          s.service.log.entries[s.service.pending_delete];
      snprintf(dialog_title, sizeof(dialog_title), "Delete entry?");
      snprintf(dialog_text, sizeof(dialog_text),
               "Delete %s on %s at %d km from your service log?",
               e.item, e.date, e.km);
      dialog.title = dialog_title;
      dialog.text = dialog_text;
      dialog.lines = 3;
      dialog.items[0] = "Cancel";
      dialog.items[1] = "Delete";
      dialog.item_count = 2;
      dialog.focus = 0;  // safe default
      p.dialog = &dialog;
    } else if (s.pending_clear != -2) {
      dialog = nbt::ui::Dialog();
      snprintf(dialog_title, sizeof(dialog_title), "Clear codes?");
      if (s.pending_clear == -1)
        snprintf(dialog_text, sizeof(dialog_text),
                 "Clear %d code%s in %d faulted "
                 "ECU%s? Each ECU is re-read right after its clear.",
                 e.faulted_codes(), e.faulted_codes() == 1 ? "" : "s",
                 e.faulted_ecus(), e.faulted_ecus() == 1 ? "" : "s");
      else if (s.pending_clear <= -10) {
        const int b = -10 - s.pending_clear;
        const int bs = s.settings.batch_size;
        snprintf(dialog_text, sizeof(dialog_text),
                 "Clear %d code%s in %d faulted ECU%s "
                 "in batch %d? Each is re-read right after.",
                 e.batch_faulted_codes(b, bs),
                 e.batch_faulted_codes(b, bs) == 1 ? "" : "s",
                 e.batch_faulted(b, bs),
                 e.batch_faulted(b, bs) == 1 ? "" : "s", b + 1);
      } else
        snprintf(dialog_text, sizeof(dialog_text),
                 "Clear %d code%s in %s? "
                 "It is re-read right after.",
                 e.r[s.pending_clear].code_count,
                 e.r[s.pending_clear].code_count == 1 ? "" : "s",
                 kEcus[s.pending_clear].name);
      dialog.title = dialog_title;
      dialog.text = dialog_text;
      dialog.lines = 3;
      dialog.items[0] = "Cancel";
      dialog.items[1] = "Clear codes";
      dialog.item_count = 2;
      dialog.focus = 0;  // safe default
      p.dialog = &dialog;
    }
    if (s.toast[0]) snprintf(model.toast, sizeof(model.toast), "%s", s.toast);
  }
};

}  // namespace clear
}  // namespace mdeck
#endif
