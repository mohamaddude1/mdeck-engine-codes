// SPDX-License-Identifier: MPL-2.0
/* Desktop simulator screenshot renderer: drives the real core with the
 * mock car, builds the real LVGL-kit Pages and renders them at the F90
 * panel size 1440x540 to PPM (Makefile converts to PNG). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mock.hpp"
#include "pages.hpp"
#include "nbt/ui/nav.hpp"
#include "nbt/ui/renderer.hpp"
#include "nbt/ui/nav.hpp"

using namespace mdeck::clear;

namespace {
static View g_view;
nbt::ui::Frame g_frame;
nbt::ui::PageRenderer g_renderer;

bool write_ppm(const char* path, const nbt::ui::Frame& f) {
  FILE* out = fopen(path, "wb");
  if (!out) return false;
  fprintf(out, "P6\n%u %u\n255\n", static_cast<unsigned>(f.width),
          static_cast<unsigned>(f.height));
  for (size_t y = 0; y < f.height; ++y) {
    const unsigned char* row = f.pixels + y * f.stride;
    for (size_t x = 0; x < f.width; ++x) {
      const unsigned char rgb[3] = {row[x * 4 + 2], row[x * 4 + 1],
                                    row[x * 4]};
      fwrite(rgb, 1, 3, out);
    }
  }
  return fclose(out) == 0;
}

int render(const char* dir, const char* name, AppState& s, size_t focus) {
  nbt::ui::Page page;
  g_view.build(s, page, focus);
  memset(g_frame.pixels, 0, g_frame.stride * g_frame.height);
  g_renderer.invalidate();
  g_renderer.animate(page, 0);
  if (!g_renderer.render(page, g_frame)) {
    fprintf(stderr, "render failed: %s\n", name);
    return 1;
  }
  char path[512];
  snprintf(path, sizeof(path), "%s/%s.ppm", dir, name);
  if (!write_ppm(path, g_frame)) {
    fprintf(stderr, "cannot write %s\n", path);
    return 1;
  }
  printf("%s digest %08x\n", path, g_frame.digest());
  return 0;
}

/* Wheel-scroll regression: render the SAME screen at successive focus
 * values WITHOUT invalidate() between frames, exactly like the car
 * (window.show every loop). Before the focus-in-redraw-key fix the
 * frame digest never changed - focus moved, screen froze. Every turn
 * must change pixels and report a non-empty changed area. */
int render_focus_seq(AppState& s, const size_t* focuses, int n,
                     const char* label) {
  int rc = 0;
  uint32_t prev = 0;
  for (int i = 0; i < n; ++i) {
    nbt::ui::Page page;
    g_view.build(s, page, focuses[i]);
    if (page.focus != focuses[i]) {
      printf("FAIL %s: build focus %u != %u\n", label,
             (unsigned)page.focus, (unsigned)focuses[i]);
      rc = 1;
    }
    g_renderer.animate(page, 0);
    nbt::ui::Area changed;
    if (!g_renderer.render(page, g_frame, &changed)) {
      printf("FAIL %s: render focus %u\n", label, (unsigned)focuses[i]);
      return 1;
    }
    const uint32_t d = g_frame.digest();
    printf("%s focus %u digest %08x changed %ux%u\n", label,
           (unsigned)focuses[i], d, (unsigned)changed.width,
           (unsigned)changed.height);
    if (i > 0 && (d == prev || changed.empty())) {
      printf("FAIL %s: wheel turn to focus %u did not repaint\n", label,
             (unsigned)focuses[i]);
      rc = 1;
    }
    prev = d;
  }
  if (!rc) printf("PASS %s: every wheel turn repaints\n", label);
  return rc;
}
/* Touch regression on the real renderer + SDK Nav: tap a visible ECU
 * row, drag-scroll the ECU list, tap an Options row, tap Home Exit and
 * the header gear. Coordinates come from the hits the draw recorded,
 * exactly what a finger hits in the car. */
int tap_slot(AppState& s, int slot, nbt::ui::Action* out) {
  nbt::ui::Page page;
  g_view.build(s, page, 0);
  g_renderer.invalidate();
  g_renderer.animate(page, 0);
  if (!g_renderer.render(page, g_frame)) return 1;
  for (int i = 0; i < g_view.hits.count; ++i) {
    const mdeck::cards::Rect& r = g_view.hits.rects[i];
    if (r.slot != slot) continue;
    nbt::ui::NavEvent ev = {nbt::ui::kNavTap, r.x + r.w / 2,
                            r.y + r.h / 2};
    *out = nbt::ui::handle(page, ev, g_renderer);
    return 0;
  }
  return 1;  // slot not drawn (not touchable)
}
int check_touch(AppState& lst, AppState& opt, AppState& home) {
  int rc = 0;
  nbt::ui::Action a;
  // Tap ECU row 3 in the list -> choose that ECU.
  if (tap_slot(lst, 3, &a) || a.kind != nbt::ui::Action::kChoose ||
      a.index != 3 || g_view.actions[a.index] != kActEcu) {
    printf("FAIL touch-list tap\n"); rc = 1;
  }
  // Drag up 3 rows on the list -> 3x kNavNext, focus 0 -> 3.
  {
    nbt::ui::Page page;
    g_view.build(lst, page, 0);
    g_renderer.invalidate(); g_renderer.animate(page, 0);
    if (!g_renderer.render(page, g_frame)) return 1;
    nbt::ui::Nav nav;
    nbt::touch::Event down = {nbt::touch::Down, 720, 420};
    nav.touch(down, 0);
    for (int y = 400; y >= 240; y -= 20) {
      nbt::touch::Event mv = {nbt::touch::Move, 720, y};
      nav.touch(mv, 16);
    }
    nbt::touch::Event up = {nbt::touch::Up, 720, 240};
    nav.touch(up, 32);
    int nexts = 0;
    for (nbt::ui::NavEvent ev; nav.next(32, &ev);) {
      if (ev.key == nbt::ui::kNavNext) ++nexts;
      nbt::ui::handle(page, ev, g_renderer);
    }
    if (nexts < 2 || page.focus != (size_t)nexts) {
      printf("FAIL touch-list drag nexts=%d focus=%u\n", nexts,
             (unsigned)page.focus);
      rc = 1;
    }
  }
  // Tap Batch size in Options -> editable setting action.
  if (tap_slot(opt, 0, &a) || a.kind != nbt::ui::Action::kChoose ||
      g_view.actions[a.index] != kActSetBatch) {
    printf("FAIL touch-options tap\n"); rc = 1;
  }
  // Tap Exit in Options (row 6, after DME mode) and on Home.
  if (tap_slot(opt, 6, &a) || g_view.actions[a.index] != kActExit) {
    printf("FAIL touch-options exit\n"); rc = 1;
  }
  if (tap_slot(home, 6, &a) || a.kind != nbt::ui::Action::kChoose ||
      g_view.actions[a.index] != kActExit) {
    printf("FAIL touch-home exit\n"); rc = 1;
  }
  // Tap the header gear -> kGear (opens Options).
  {
    nbt::ui::Page page;
    g_view.build(home, page, 0);
    g_renderer.invalidate(); g_renderer.animate(page, 0);
    if (!g_renderer.render(page, g_frame)) return 1;
    nbt::ui::NavEvent ev = {nbt::ui::kNavTap, 1400, 36};
    a = nbt::ui::handle(page, ev, g_renderer);
    if (a.kind != nbt::ui::Action::kGear) {
      printf("FAIL touch-gear kind=%d\n", (int)a.kind); rc = 1;
    }
  }
  if (!rc) printf("PASS touch tap/drag list+options+home-exit+gear\n");
  return rc;
}
int check_window() {
  using namespace mdeck::cards;
  struct { int count, focus, per, cols, want; } t[] = {
      {36, 0, 12, 2, 0}, {36, 5, 12, 2, 0}, {36, 11, 12, 2, 4},
      {36, 20, 12, 2, 14}, {36, 35, 12, 2, 24}, {36, 34, 12, 2, 24},
      {11, 10, 12, 2, 0}, {13, 12, 12, 2, 2}, {20, 19, 6, 2, 14},
      {20, 2, 6, 2, 0}, {0, 0, 12, 2, 0}};
  int rc = 0;
  for (size_t i = 0; i < sizeof(t) / sizeof(t[0]); ++i) {
    const int got = list_window_start(t[i].count, t[i].focus, t[i].per,
                                      t[i].cols);
    const bool visible = t[i].count == 0 ||
        (t[i].focus >= got && t[i].focus < got + t[i].per);
    if (got != t[i].want || !visible) {
      printf("FAIL window count=%d focus=%d per=%d got=%d want=%d\n",
             t[i].count, t[i].focus, t[i].per, got, t[i].want);
      rc = 1;
    }
  }
  if (!rc) printf("PASS list_window_start sliding window\n");
  return rc;
}
/* Touch regression, exactly like the car loop: build + show, then
 * build + show AGAIN with no invalidate (unchanged page: the renderer
 * does not redraw, so the Custom draw callback does not run again),
 * then tap. View::build used to clear the recorded touch rectangles
 * every frame, so after the second build every tap hit an empty
 * list - "not touchscreen" on a static screen (the screenshot
 * renderer masked it: render() invalidates every time). Every tile
 * on every screen must choose its slot; the gear, the confirm
 * dialog, a list drag-scroll and a swipe-right Back are checked too. */
void render_car(AppState& s, size_t focus, nbt::ui::Page& page,
                bool invalidate) {
  g_view.build(s, page, focus);
  if (invalidate) g_renderer.invalidate();
  g_renderer.animate(page, 0);
  g_renderer.render(page, g_frame);
}
nbt::ui::Action finger(nbt::ui::Page& page, const int* xs, const int* ys,
                       int n, uint64_t hold_ms) {
  nbt::ui::Nav nav;
  nav.configure_touch(g_renderer.row_height(), 540 / 20, 1440 / 4, 1000);
  nbt::touch::Event e;
  e.phase = nbt::touch::Down; e.x = xs[0]; e.y = ys[0];
  nav.touch(e, 1000);
  for (int i = 1; i < n; ++i) {
    e.phase = nbt::touch::Move; e.x = xs[i]; e.y = ys[i];
    nav.touch(e, 1000 + (uint64_t)i * 50);
  }
  e.phase = nbt::touch::Up; e.x = xs[n - 1]; e.y = ys[n - 1];
  nav.touch(e, 1000 + hold_ms);
  nbt::ui::Action a;
  a.kind = nbt::ui::Action::kNone; a.index = 0;
  for (nbt::ui::NavEvent ev; nav.next(1000 + hold_ms, &ev);)
    a = nbt::ui::handle(page, ev, g_renderer);
  return a;
}
nbt::ui::Action tap(nbt::ui::Page& page, int x, int y,
                    uint64_t hold_ms = 100) {
  const int xs[1] = {x}, ys[1] = {y};
  return finger(page, xs, ys, 1, hold_ms);
}
int check_touch_screen(const char* label, AppState& s, size_t focus) {
  int rc = 0;
  nbt::ui::Page page;
  render_car(s, focus, page, true);
  mdeck::cards::Rect rects[mdeck::cards::kMaxTiles];
  const int n = g_view.hits.count;
  for (int i = 0; i < n; ++i) rects[i] = g_view.hits.rects[i];
  if (n == 0) {
    printf("FAIL touch %s: no touch rectangles recorded\n", label);
    return 1;
  }
  for (int i = 0; i < n; ++i) {
    // Next car-loop frame: rebuild + show, page unchanged.
    render_car(s, focus, page, false);
    const int cx = rects[i].x + rects[i].w / 2;
    const int cy = rects[i].y + rects[i].h / 2;
    const nbt::ui::Action a = tap(page, cx, cy);
    if (a.kind != nbt::ui::Action::kChoose ||
        (int)a.index != rects[i].slot) {
      printf("FAIL touch %s: tap slot %d at %d,%d -> kind %d index %u\n",
             label, rects[i].slot, cx, cy, (int)a.kind,
             (unsigned)a.index);
      rc = 1;
    }
  }
  if (!rc) printf("PASS touch %s: %d tiles tap to their slot\n", label, n);
  return rc;
}
int check_touch() {
  int rc = 0;
  MockTransport mock;
  AppState base; base.init(); base.diag_available = true;
  scan_all(mock, base.engine, NULL, NULL, NULL);
  service_read_all(mock, &base.service);
  {
    ServiceEntry e; e.init();
    snprintf(e.date, sizeof(e.date), "2026-12-01");
    e.km = 66500;
    snprintf(e.item, sizeof(e.item), "Engine oil");
    snprintf(e.notes, sizeof(e.notes), "DIY");
    base.service.log.add(e);
    base.service.draft = e;
  }
  struct { const char* label; int screen; size_t focus; } cases[] = {
      {"home", kHome, 0},     {"ecu-list", kList, 0},
      {"ecu-list-end", kList, 11}, {"detail", kDetail, 0},
      {"dtc", kDtc, 0},       {"saved", kSaved, 0},
      {"batches", kBatches, 0}, {"batch", kBatch, 0},
      {"options", kOptions, 0}, {"summary", kSummary, 0},
      {"service", kService, 0}, {"service-edit", kServiceEdit, 0},
      {"working", kWorking, 0}};
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    AppState s = base;
    s.screen = cases[i].screen;
    s.detail = 0; s.dtc_ecu = 0; s.dtc_index = 0; s.saved_count = 3;
    s.working = s.screen == kWorking;
    snprintf(s.work_phase, sizeof(s.work_phase), "Scanning");
    s.work_current = 3; s.work_done = 3; s.work_total = active_count();
    rc |= check_touch_screen(cases[i].label, s, cases[i].focus);
  }
  // Header gear tap opens Options (kit target, slot after items).
  {
    AppState s = base; s.screen = kHome;
    nbt::ui::Page page;
    render_car(s, 0, page, true);
    render_car(s, 0, page, false);
    int gx = -1, gy = -1;
    for (int y = 0; y < 90 && gx < 0; ++y)
      for (int x = 1200; x < 1440; ++x) {
        const nbt::ui::Hit h = g_renderer.hit(x, y);
        if (h.kind == nbt::ui::Hit::kSlot &&
            h.index == g_view.items.count()) { gx = x; gy = y; break; }
      }
    const nbt::ui::Action a = gx >= 0 ? tap(page, gx, gy)
                                      : nbt::ui::Action();
    if (a.kind != nbt::ui::Action::kGear) {
      printf("FAIL touch gear: at %d,%d kind %d\n", gx, gy, (int)a.kind);
      rc = 1;
    } else printf("PASS touch gear at %d,%d\n", gx, gy);
    // Long press on a tile: kHold for that slot (main maps it to
    // choose, so a slow finger still works).
    render_car(s, 0, page, false);
    const mdeck::cards::Rect& r = g_view.hits.rects[0];
    const nbt::ui::Action h =
        tap(page, r.x + r.w / 2, r.y + r.h / 2, 1200);
    if (h.kind != nbt::ui::Action::kHold || h.index != 0) {
      printf("FAIL touch hold: kind %d index %u\n", (int)h.kind,
             (unsigned)h.index);
      rc = 1;
    } else printf("PASS touch hold slot 0\n");
    // Stale screen: build Options but tap before it is drawn - the
    // home rectangles must not fire Options actions.
    AppState opt = base; opt.screen = kOptions;
    g_view.build(opt, page, 0);
    const nbt::ui::Action stale =
        tap(page, r.x + r.w / 2, r.y + r.h / 2);
    if (stale.kind == nbt::ui::Action::kChoose) {
      printf("FAIL touch stale: undrawn screen chose %u\n",
             (unsigned)stale.index);
      rc = 1;
    } else printf("PASS touch stale screen ignored\n");
  }
  // Confirm dialog: tap Cancel, tap Clear codes, tap outside.
  {
    AppState s = base; s.screen = kHome; s.pending_clear = -1;
    nbt::ui::Page page;
    render_car(s, 0, page, true);
    int px[2] = {-1, -1}, py[2] = {-1, -1};
    for (int y = 0; y < 540; ++y)
      for (int x = 0; x < 1440; ++x) {
        const nbt::ui::Hit h = g_renderer.hit(x, y);
        if (h.kind == nbt::ui::Hit::kDialogItem && h.index < 2 &&
            px[h.index] < 0) { px[h.index] = x + 20; py[h.index] = y + 10; }
      }
    for (int i = 0; i < 2; ++i) {
      render_car(s, 0, page, false);
      const nbt::ui::Action a = tap(page, px[i], py[i]);
      if (a.kind != nbt::ui::Action::kAnswer || (int)a.index != i) {
        printf("FAIL touch dialog %d: at %d,%d kind %d index %u\n", i,
               px[i], py[i], (int)a.kind, (unsigned)a.index);
        rc = 1;
      }
    }
    render_car(s, 0, page, false);
    const nbt::ui::Action out = tap(page, 40, 500);
    if (out.kind != nbt::ui::Action::kDismiss) {
      printf("FAIL touch dialog outside: kind %d\n", (int)out.kind);
      rc = 1;
    }
    if (!rc) printf("PASS touch dialog cancel/clear/outside\n");
  }
  // ECU list drag-scroll (finger up) and swipe-right Back.
  {
    AppState s = base; s.screen = kList;
    nbt::ui::Page page;
    render_car(s, 0, page, true);
    render_car(s, 0, page, false);
    page.focus = 0;
    const int xs[] = {720, 720, 720, 720};
    const int ys[] = {420, 340, 260, 180};
    finger(page, xs, ys, 4, 200);
    if (page.focus == 0) {
      printf("FAIL touch drag: focus stuck at 0\n");
      rc = 1;
    } else printf("PASS touch drag scrolls focus to %u\n",
                  (unsigned)page.focus);
    render_car(s, page.focus, page, false);
    const int bx[] = {200, 420, 640};
    const int by[] = {270, 272, 274};
    const nbt::ui::Action back = finger(page, bx, by, 3, 200);
    if (back.kind != nbt::ui::Action::kBack) {
      printf("FAIL touch swipe-back: kind %d\n", (int)back.kind);
      rc = 1;
    } else printf("PASS touch swipe-right is Back\n");
  }
  return rc;
}
}  // namespace

int main(int argc, char** argv) {
  const char* dir = argc > 1 ? argv[1] : "screenshots";
  g_frame.width = 1440; g_frame.height = 540;
  g_frame.stride = g_frame.width * 4;
  g_frame.pixels = static_cast<unsigned char*>(
      calloc(g_frame.stride, g_frame.height));
  if (!g_frame.pixels) return 1;
  int rc = 0;
  /* No catalogue is bundled: user TSV only, none in the repo, so
   * this logs catalog=0 and unknown codes render generic titles. */
  printf("catalog=%d\n", load_catalog_dirs("", ""));

  MockTransport mock;
  AppState s; s.init();
  s.diag_available = true;

  // 1: home before scan.  8 (rendered last): no diag channel.
  rc |= render(dir, "01-home", s, 0);

  // 2: scanning, mid-way (first 5 covered ECUs really scanned).
  AppState scanning = s;
  for (int k = 0; k < 5; ++k)
    scan_one(mock, scanning.engine, active_index(k));
  scanning.screen = kWorking;
  snprintf(scanning.work_phase, sizeof(scanning.work_phase), "Scanning");
  scanning.work_current = active_index(5); scanning.work_done = 5;
  scanning.work_batch = 1; scanning.work_batch_total = 1;
  scanning.work_total = active_count(); scanning.working = true;
  rc |= render(dir, "02-scanning", scanning, 0);

  // Full scan on the demo car.
  MockTransport mock2;
  scan_all(mock2, s.engine, NULL, NULL, NULL);
  printf("scan: %d faulted ECUs, %d codes, %d no answer\n",
         s.engine.faulted_ecus(), s.engine.faulted_codes(),
         s.engine.no_answer());

  // 3: ECU list after scan.  4: DME right detail (ident read too).
  s.screen = kList;
  rc |= render(dir, "03-ecu-list", s, 0);
  read_ident(mock2, s.engine, 0);
  s.screen = kDetail; s.detail = 0;
  rc |= render(dir, "04-detail-dme-right", s, 0);

  // 5: clear confirm dialog for clear-all (Cancel focused).
  s.screen = kHome; s.pending_clear = -1;
  rc |= render(dir, "05-confirm-clear-all", s, 2);
  s.pending_clear = -2;

  // 6: clearing progress (snapshot after the first ECU verified).
  AppState clearing = s;
  MockTransport mock3 = mock2;
  clear_one(mock3, clearing.engine, 0);
  clearing.screen = kWorking; clearing.working = true;
  snprintf(clearing.work_phase, sizeof(clearing.work_phase), "Clearing");
  clearing.work_current = 1; clearing.work_done = 1; clearing.work_total = 4;
  rc |= render(dir, "06-clearing", clearing, 0);

  // 7: summary after clear-all on the demo car (verified / still /
  // no-answer all present by script).
  s.summary = clear_faulted(mock2, s.engine, NULL, NULL, NULL);
  s.have_summary = true; s.screen = kSummary;
  printf("clear-all: verified %d still %d no-answer %d not-parked %d\n",
         s.summary.verified, s.summary.still, s.summary.no_answer,
         s.summary.not_parked);
  rc |= render(dir, "07-clear-summary", s, 0);

  // 8: list after clear (Cleared / Still / No answer after clear rows).
  s.screen = kList;
  rc |= render(dir, "08-ecu-list-after-clear", s, 0);

  // 10: DTC breakdown (mock 120308) + 11: saved logs.
  AppState dtc; dtc.init(); dtc.diag_available=true;
  MockTransport mock4; scan_all(mock4, dtc.engine, NULL, NULL, NULL);
  dtc.screen=kDtc; dtc.dtc_ecu=0; dtc.dtc_index=0;
  snprintf(dtc.freeze,sizeof(dtc.freeze),"%s",known_dtc(dtc.engine.r[0].codes[0])->freeze_mock);
  rc |= render(dir, "10-dtc-breakdown", dtc, 0);
  dtc.screen=kSaved; dtc.saved_count=3;
  rc |= render(dir, "11-saved-logs", dtc, 0);

  // 12: batches list + 13: batch detail (after full scan).
  AppState bat; bat.init(); bat.diag_available = true;
  snprintf(bat.route, sizeof(bat.route),
           "Bridge only: 12 of 36 ECUs");
  MockTransport mock5; scan_all(mock5, bat.engine, NULL, NULL, NULL);
  bat.screen = kBatches;
  rc |= render(dir, "12-batches", bat, 0);
  bat.screen = kBatch; bat.batch = 0;
  rc |= render(dir, "13-batch-1", bat, 0);

  // 14: Options (wheel scroll, push to change, Back, Exit), defaults.
  AppState opt; opt.init(); opt.diag_available = true;
  opt.screen = kOptions;
  rc |= render(dir, "14-options", opt, 0);
  // 15: Options after edits (batch 18, auto-save off, imperial).
  opt.settings.batch_size = 18; opt.settings.auto_save = false;
  opt.settings.units = kUnitsImperial;
  snprintf(opt.toast, sizeof(opt.toast), "Units: Imperial - saved");
  rc |= render(dir, "15-options-edited", opt, 3);
  opt.toast[0] = 0;
  // 16: DTC breakdown with imperial freeze-frame units.
  AppState imp = dtc; imp.screen = kDtc;
  imp.settings.units = kUnitsImperial;
  rc |= render(dir, "16-dtc-imperial", imp, 0);
  // 17: batch clear confirm (Cancel focused).
  AppState conf; conf.init(); conf.diag_available = true;
  MockTransport mock6; scan_all(mock6, conf.engine, NULL, NULL, NULL);
  conf.screen = kBatch; conf.batch = 0; conf.pending_clear = -10;
  rc |= render(dir, "17-confirm-clear-batch", conf, 1);

  // 18/19: ECU list scrolled by the wheel (focus mid-list, then last).
  AppState lst = conf; lst.screen = kList; lst.pending_clear = -2;
  rc |= render(dir, "18-ecu-list-scroll", lst, 6);
  rc |= render(dir, "19-ecu-list-end", lst, 11);
  // 20: Options with Exit focused (wheel reached the last row).
  rc |= render(dir, "20-options-exit", opt, 6);
  // 21: Home with the Exit tile focused (touch/wheel exit).
  {
    AppState home; home.init(); home.diag_available = true;
    rc |= render(dir, "21-home-exit", home, 6);
  }
  // 22: DTC breakdown for an unknown code (ZGW CD0600): no bundled
  // catalogue, so the title is the generic subsystem decode.
  {
    AppState cat; cat.init(); cat.diag_available = true;
    Result& r = cat.engine.r[9];  // 0x10 ZGW in registry order
    r.stored = 1; r.code_count = 1;
    r.codes[0][0] = 0xCD; r.codes[0][1] = 0x06;
    r.codes[0][2] = 0x00; r.codes[0][3] = 0x0E;
    cat.screen = kDtc; cat.dtc_ecu = 9; cat.dtc_index = 0;
    rc |= render(dir, "22-dtc-generic", cat, 0);
  }
  // 23-27: single-DME powertrain (Auto detection: DME1 answers, DME2
  // silent through its probes -> NOT FITTED - SINGLE DME).
  {
    MockTransport smock; smock.single_dme();
    AppState single; single.init(); single.diag_available = true;
    scan_all(smock, single.engine, NULL, NULL, NULL);
    printf("single-dme scan: faulted %d no-answer %d layout %s\n",
           single.engine.faulted_ecus(), single.engine.no_answer(),
           single.engine.dme_layout_label());
    single.screen = kHome;
    rc |= render(dir, "23-home-single-dme", single, 0);
    single.screen = kList;
    rc |= render(dir, "24-ecu-list-single-dme", single, 1);
    single.screen = kDetail; single.detail = 1;  // DME2 0x13
    rc |= render(dir, "25-detail-dme2-not-fitted", single, 0);
    // Mid-scan working screen on the single-DME car.
    MockTransport smock2; smock2.single_dme();
    AppState sscan; sscan.init(); sscan.diag_available = true;
    for (int k = 0; k < 5; ++k)
      scan_one(smock2, sscan.engine, active_index(k));
    sscan.screen = kWorking; sscan.working = true;
    snprintf(sscan.work_phase, sizeof(sscan.work_phase), "Scanning");
    sscan.work_current = active_index(5); sscan.work_done = 5;
    sscan.work_batch = 1; sscan.work_batch_total = 1;
    sscan.work_total = active_count();
    rc |= render(dir, "26-scanning-single-dme", sscan, 0);
    // Options with DME MODE focused, set to Single.
    AppState sopt; sopt.init(); sopt.diag_available = true;
    sopt.screen = kOptions; sopt.settings.dme_mode = kDmeSingle;
    snprintf(sopt.toast, sizeof(sopt.toast), "DME mode: Single - saved");
    rc |= render(dir, "27-options-dme-mode", sopt, 4);
  }
  // Wheel regression on the real renderer, no invalidate between turns:
  // list 0->1->5->11 (window slides), home 0->1->2, options.
  {
    const size_t seq[] = {0, 1, 5, 11, 10, 0};
    rc |= render_focus_seq(lst, seq, 6, "wheel-list");
    AppState home; home.init(); home.diag_available = true;
    const size_t hseq[] = {0, 1, 2, 3, 4, 5, 6, 7, 0};
    rc |= render_focus_seq(home, hseq, 9, "wheel-home");
    rc |= check_touch(lst, opt, home);
    const size_t oseq[] = {0, 1, 2, 3, 4, 5, 6, 0};
    rc |= render_focus_seq(opt, oseq, 8, "wheel-options");
    rc |= check_window();
  }

  rc |= check_touch();

  // 28: home on the bridge-only route: never claims all 36.
  {
    AppState fb; fb.init(); fb.diag_available = true;
    snprintf(fb.route, sizeof(fb.route),
             "Bridge only: 12 of 36 ECUs");
    snprintf(fb.toast, sizeof(fb.toast),
             "Scan: 12/12 answered, 1 faulted, 0 no answer");
    rc |= render(dir, "28-home-bridge-only", fb, 0);
  }

  // 29-31: Service (beta) read-only: CBS list + manual log,
  // entry editor, empty state. No reset dialog in this build.
  {
    MockTransport smock;
    AppState svc; svc.init(); svc.diag_available = true;
    service_read_all(smock, &svc.service);
    ServiceEntry e; e.init();
    snprintf(e.date, sizeof(e.date), "2026-12-01");
    e.km = 66500;
    snprintf(e.item, sizeof(e.item), "Engine oil");
    snprintf(e.notes, sizeof(e.notes), "DIY");
    svc.service.log.add(e);
    svc.screen = kService;
    rc |= render(dir, "29-service-beta", svc, 0);
    AppState edit = svc;
    edit.screen = kServiceEdit;
    edit.service.edit_index = 0;
    edit.service.draft = edit.service.log.entries[0];
    rc |= render(dir, "30-service-entry-edit", edit, 2);
    AppState empty; empty.init(); empty.diag_available = true;
    empty.screen = kService;
    rc |= render(dir, "31-service-empty", empty, 1);
  }

  // 9: diagnostics channel not granted.
  AppState dead; dead.init();
  dead.diag_available = false;
  snprintf(dead.toast, sizeof(dead.toast), "Diagnostics not available");
  rc |= render(dir, "09-no-diag", dead, 0);

  free(g_frame.pixels);
  return rc;
}
