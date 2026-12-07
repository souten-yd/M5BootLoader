// ランチャーの全画面を host で PNG に描く道具（実機なし）。src/draw.h（実機と同じ描画）を M5GFX のスプライトで動かす。
//   作る:   cmake -S tools/uishot -B build/uishot && cmake --build build/uishot -j
//   描く:   build/uishot/uishot <出力先の dir> [接頭辞（既定 after）]     → <接頭辞>_<機種>_<番号>_<名前>.png（StopWatch 466×466・CoreS3 320×240）
//   確かめ: build/uishot/uishot --check    丸い画面の円の外に描いていないか・文言の表に font に無い字（□ になる字）が無いか（ctest の uishot_check。リポジトリの直下で）
//   測る:   build/uishot/uishot --bench    画面ごとの描く時間（host。実機の値ではなく、前後の比べ用）
// 画面の中身（アプリの名前・版）は見本。文言は src/strings.h、配置は src/ui.h と同じものを使う。
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>
#include "../../src/draw.h"

using draw::Item;
using draw::Kind;
using draw::Tile;
using draw::View;

static draw::Canvas cv;
static const ui::Board *B = &ui::kStopWatch;
static draw::Caps caps;
static draw::Status st;
static bool SMALL = false;

static std::string F(const char *fmt, ...) {
  char b[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  return b;
}
static Item mk(const std::string &l1, uint16_t col = draw::kBtn, bool en = true, const std::string &l2 = "", uint16_t l2col = draw::kDim) {
  Item i;
  i.l1 = l1; i.l2 = l2; i.col = col; i.en = en; i.l2col = l2col; i.id = 1;
  return i;
}
static Item info(const std::string &l1, const std::string &l2, uint16_t l2col = draw::kDim) {
  Item i = mk(l1, draw::kCard, true, l2, l2col);
  i.info = true;
  return i;
}
static Tile app(const char *id, const char *name, const std::string &status, uint16_t col, uint8_t badges) {
  Tile t;
  t.id = id; t.name = name; t.status = status; t.statusCol = col; t.badges = badges;
  return t;
}
static std::vector<uint16_t> g_img;
static std::vector<Tile> tiles(bool withApps) {
  std::vector<Tile> v;
  if (withApps) {
    v.push_back(app("companion", "コンパニオン", F(tx::kStInstalledFmt, "0.5.2"), draw::kOk, icon::kLast));
    v.push_back(app("chaoswatch", "ChaosWatch", F(tx::kStUpdateFmt, "1.4.0"), draw::kWarn, icon::kUpdate));
    if (SMALL) v.push_back(app("splashbox", "SplashBox", F(tx::kStSdOnlyFmt, "0.2.0"), draw::kAccent, icon::kSd | icon::kNotInstalled));
    else v.push_back(app("splashbox", "SplashBox", F(tx::kStNotInstalledFmt, "0.2.0"), draw::kDim, icon::kNotInstalled));
    v.push_back(app("chaoshead", "ChaosHead", tx::kStFailed, draw::kErr, icon::kAlert));
    v.push_back(app("oiltimer", "オイルタイマー", F(tx::kStNotInstalledFmt, "0.1.0"), draw::kDim, icon::kNotInstalled));
    v.push_back(app("oldtool", "古い道具", tx::kStBlocked, draw::kErr, icon::kAlert | icon::kNotInstalled));
    if (SMALL) {   // 絵を持つアプリ（SD の app.json の icon）の見本
      if (g_img.empty()) {
        g_img.resize(1024);
        for (int y = 0; y < 32; y++)
          for (int x = 0; x < 32; x++) {
            int d = (x - 16) * (x - 16) + (y - 16) * (y - 16);
            g_img[y * 32 + x] = d < 90 ? icon::rgb565(255, 230, 90) : icon::rgb565(20 + y * 3, 60 + y * 4, 160 + x * 2);
          }
      }
      Tile t = app("paint", "おえかき", F(tx::kStInstalledSdFmt, "1.0.0"), draw::kOk, icon::kSd);
      t.img = g_img.data();
      v.push_back(t);
    }
  }
  Tile m;
  m.id = "menu"; m.name = tx::kMenu; m.status = tx::kStMenu; m.menu = true;
  v.push_back(m);
  return v;
}

struct Scene {
  std::string name;
  std::function<void()> render;   // cv へ描く
};
static View v;
static ui::ListNav nav;
static draw::Home home;

static void resetStatus() {
  st = draw::Status();
  st.timeKnown = true; st.hh = 21; st.mm = 47; st.battery = 78;
  st.date = F(tx::kDateFmt, 12, 7, tx::kWeekdays[1]);
}
static void renderView(int focus = 0, int top = 0) {
  if (!caps.pinnedRow && v.kind != Kind::Home) {
    if (v.items.empty() && v.kind != Kind::Clock) v.items.push_back(v.pin);
    v.pinned = false;
  }
  nav = ui::ListNav();
  nav.setup((int)v.items.size(), v.pinned, B->slots - v.firstSlot);
  nav.top = top;
  nav.focus = focus < 0 ? (int)v.items.size() : focus;
  nav.clamp();
  if (v.kind == Kind::Clock) draw::clock(cv, *B, caps, v, nav, st);
  else if (v.kind == Kind::Home) { if (B->round) draw::homeCarousel(cv, *B, v, home, st); else draw::homeGrid(cv, *B, v, home, st); }
  else draw::list(cv, *B, caps, v, nav, st);
}
static std::vector<std::string> wrapBody(const std::string &t) {
  if (SMALL) { cv.setFont(draw::f16()); return draw::wrap(cv, *B, t, 36, 22, 16, 5); }
  cv.setFont(draw::f20());
  return draw::wrap(cv, *B, t, 76, 26, 20, 6);
}
static View homeView(bool withApps) {
  View h;
  h.kind = Kind::Home;
  h.tiles = tiles(withApps);
  h.hintSelect = tx::kHintOpen;
  h.hintBack = tx::kHintClock;
  h.footer = F(tx::kFreeFmt, "6.2MB");
  return h;
}
static View clockView() {
  View c;
  c.kind = Kind::Clock;
  c.firstSlot = 2;
  c.items.push_back(mk(tx::kApps, draw::kGo));
  c.pin = mk(tx::kMenu);
  c.hintBack = "";
  return c;
}
static View detailView(const Tile &t) {
  View d;
  d.title = t.name; d.hasTile = true; d.tile = t; d.pin = mk(tx::kBack);
  return d;
}

static std::vector<Scene> scenes() {
  std::vector<Scene> s;
  auto add = [&](const char *n, std::function<void()> f) { s.push_back({n, [f] { resetStatus(); v = View(); home = draw::Home(); f(); }}); };
  if (!SMALL) {
    add("01_clock", [] { v = clockView(); renderView(); });
    add("02_clock_failed", [] { v = clockView(); st.battery = 14; st.warn = F(tx::kFailedCrashFmt, "panic"); renderView(); });
  }
  add("03_home", [] { v = homeView(true); home.focus = 1; renderView(); });
  add("04_home_scrolled", [] { v = homeView(true); home.focus = 4; home.page = 1; renderView(); });
  add("05_home_notice", [] { v = homeView(true); st.notice = F(tx::kNtCatalogFmt, 6); renderView(); });
  add("06_home_empty", [] { v = homeView(false); v.info[0] = tx::kHomeEmptySetup; renderView(); });
  add("07_detail_update", [] {
    v = detailView(tiles(true)[1]);
    v.info[0] = SMALL ? F(tx::kDtInstalledShortFmt, "1.3.0", "1.8MB") : F(tx::kDtInstalledFmt, "1.3.0", "1.8MB", "2.3MB"); v.infoCol[0] = draw::kFg;
    v.info[1] = (SMALL ? F(tx::kDtCatalogShortFmt, "1.4.0") : F(tx::kDtCatalogFmt, "1.4.0", "1.9MB")) + F(tx::kDtOtherFmt, "1.2.0"); v.infoCol[1] = draw::kWarn;
    v.items.push_back(SMALL ? mk(tx::kBoot, draw::kGo, true, tx::kBootReturns, draw::kFg) : mk(tx::kBoot, draw::kGo));
    v.items.push_back(mk(tx::kUpdate)); v.items.push_back(mk(F(tx::kBootOtherFmt, "1.2.0"))); v.items.push_back(mk(tx::kDelete));
    renderView();
  });
  add("08_detail_new", [] {
    v = detailView(tiles(true)[4]);
    v.info[0] = tx::kDtNotInstalled; v.info[1] = F(tx::kDtCatalogFmt, "0.1.0", "1.2MB"); v.infoCol[1] = draw::kWarn;
    v.items.push_back(mk(tx::kBoot, draw::kGo, false)); v.items.push_back(mk(tx::kInstall)); v.items.push_back(mk(tx::kDelete, draw::kBtn, false));
    renderView(1);
  });
  if (SMALL) {
    add("09_detail_sd", [] {
      v = detailView(tiles(true)[2]);
      v.info[0] = F(tx::kDtInstalledShortFmt, "0.1.0", "1.5MB"); v.infoCol[0] = draw::kFg; v.info[1] = tx::kDtNoCatalog;
      v.items.push_back(mk(tx::kSdBoot, draw::kGo, true, F(tx::kSdBootNewFmt, "0.2.0", "1.6MB"), draw::kFg));
      v.items.push_back(mk(tx::kBoot, draw::kBtn, true, tx::kBootSdUpdate, draw::kWarn));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, false, tx::kWhyNoCatalog)); v.items.push_back(mk(tx::kDelete));
      renderView();
    });
    add("10_detail_noshim", [] {
      v = detailView(tiles(true)[0]);
      v.info[0] = F(tx::kDtInstalledShortFmt, "0.4.9", "2.1MB"); v.infoCol[0] = draw::kFg; v.info[1] = F(tx::kDtCatalogShortFmt, "0.4.9");
      v.items.push_back(mk(tx::kBoot, draw::kGo, true, tx::kBootNoReturn, draw::kWarn));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, false, tx::kWhyLatest)); v.items.push_back(mk(tx::kDelete));
      renderView();
    });
    add("11_confirm_boot", [] {
      v.title = tx::kNoReturnTitle; v.titleCol = draw::kWarn; v.firstSlot = 1;
      v.body = {"コンパニオン", tx::kNoReturnBody1, tx::kNoReturnBody2};
      v.items.push_back(mk(tx::kCancel)); v.items.push_back(mk(tx::kNoReturnGo, draw::kDanger));
      renderView();
    });
  }
  add("12_confirm_delete", [] {
    v.title = tx::kDelTitle; v.titleCol = draw::kErr; v.firstSlot = 1;
    v.body = {"ChaosWatch", tx::kDelBody1, tx::kDelBody2};
    v.items.push_back(mk(tx::kDelDo, draw::kDanger)); v.pin = mk(tx::kCancel);
    if (!caps.pinnedRow) v.items.insert(v.items.begin(), v.pin);
    renderView(caps.pinnedRow ? -1 : 0);
  });
  auto menu = [] {
    v.title = tx::kMenu;
    v.items.push_back(mk(tx::kMenuSetup)); v.items.push_back(mk(tx::kMenuRefresh)); v.items.push_back(mk(tx::kMenuTime)); v.items.push_back(mk(tx::kMenuAutoOn));
    if (SMALL) v.items.push_back(mk(tx::kMenuSdScan));
    v.items.push_back(mk(tx::kMenuDiag)); v.pin = mk(tx::kBack);
  };
  add("13_menu", [menu] { menu(); renderView(); });
  add("14_menu_error", [menu] { menu(); st.notice = tx::kNtWifiFail; st.noticeErr = true; renderView(2); });
  add("15_diag", [] {
    v.title = tx::kDiagTitle;
    v.items.push_back(mk(tx::kDiagSend, draw::kBtn, true, tx::kDiagSendTo));
    v.items.push_back(info(F(tx::kDiagLauncherFmt, "0.4.0"), "poweron  heap 213456 psram 8123456"));
    v.items.push_back(info(F(tx::kDiagBatteryFmt, 78, ""), "3987mV"));
    v.items.push_back(info(tx::kDiagBoots, F(tx::kDiagBootsFmt, 12u, 11u, "  !"), draw::kWarn));
    v.items.push_back(info(tx::kDiagLink, F(tx::kDiagLinkFmt, "home-ap", tx::kPaired)));
    v.items.push_back(info(tx::kDiagFree, F(tx::kDiagFreeFmt, "6.2MB", "4.1MB")));
    v.items.push_back(info("ota_0 companion 0.5.2", "0x2E0000  2.1MB / 2.6MB"));
    v.pin = mk(tx::kBack);
    renderView(1);
  });
  add("16_setup", [] {
    v.title = tx::kSetupTitle;
    v.items.push_back(info(tx::kSetupHow, tx::kSetupHowSub, draw::kAccent));
    v.items.push_back(info(tx::kSetupWifi, "home-ap", draw::kFg));
    v.items.push_back(info(tx::kSetupUrl, "https://deck.example.lan:8443", draw::kFg));
    v.items.push_back(info(tx::kSetupPair, tx::kUnpaired, draw::kWarn));
    v.pin = mk(tx::kBack);
    renderView(caps.pinnedRow ? -1 : 0);
  });
  add("17_result_ok", [] {
    v.title = tx::kResInstalled; v.titleCol = draw::kOk; v.firstSlot = 2;
    v.body = wrapBody(F(tx::kResInstalledFmt, "ChaosWatch", "1.4.0", "0x560000"));
    v.items.push_back(mk(tx::kBootNow, draw::kGo)); v.pin = mk(tx::kLater);
    renderView();
  });
  add("18_result_nospace", [] {
    v.title = tx::kResNoSpace; v.titleCol = draw::kErr; v.firstSlot = 2;
    v.body = wrapBody(F(tx::kNsNeedFmt, "ChaosHead", "3.4MB") + F(tx::kNsFragFmt, "4.0MB", "2.1MB") + tx::kNsHint + "ChaosWatch、SplashBox。");
    v.pin = mk(tx::kBack);
    renderView(-1);
  });
  add("19_progress_install", [] { draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 0.42f); });
  add("20_progress_wifi", [] { draw::progress(cv, *B, tx::kPgWifi, "home-ap", -1); });
  add("21_splash", [] { draw::splash(cv, *B, tiles(true)[0], 0.6f, caps.buttons); });
  if (!SMALL) add("22_home_sliding", [] { v = homeView(true); home.focus = 2; home.shift = 0.5f; renderView(); });
  else add("22_home_pressed", [] { v = homeView(true); home.pressed = 1; renderView(); });
  return s;
}

static void setBoard(bool cores3) {
  B = cores3 ? &ui::kCoreS3 : &ui::kStopWatch;
  SMALL = cores3;
  caps.buttons = !cores3; caps.bar = cores3; caps.pinnedRow = !cores3;
  cv.deleteSprite();
  cv.setColorDepth(16);
  cv.createSprite(B->w, B->h);
}
static bool savePng(const std::string &path) {
  size_t n = 0;
  void *p = cv.createPng(&n, 0, 0, B->w, B->h);
  if (!p) return false;
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) { free(p); return false; }
  fwrite(p, 1, n, f);
  fclose(f);
  free(p);
  return true;
}
// 丸い画面: 円の外（半径 + 1 より外）に黒でない画素が無いこと
static int outsideCircle() {
  if (!B->round) return 0;
  int bad = 0, r = B->w / 2;
  for (int y = 0; y < B->h; y++)
    for (int x = 0; x < B->w; x++) {
      int dx = x - r, dy = y - r;
      if (dx * dx + dy * dy > (r + 1) * (r + 1) && cv.readPixel(x, y) != 0) bad++;
    }
  return bad;
}

// 文言の表（src/strings.h）の "…" の中に、画面の font に無い字（□ になる字）が無いこと。見つけた数を返す
static int missingGlyphs(const char *path) {
  FILE *f = fopen(path, "rb");
  if (!f) { printf("FAIL %s を開けません（リポジトリの直下で実行する）\n", path); return 1; }
  std::string src;
  char buf[4096];
  size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) src.append(buf, n);
  fclose(f);
  int bad = 0, line = 1;
  bool inStr = false, inComment = false;
  for (size_t i = 0; i < src.size();) {
    unsigned char c = (unsigned char)src[i];
    if (c == '\n') { line++; inComment = false; inStr = false; i++; continue; }
    if (!inStr && c == '/' && i + 1 < src.size() && src[i + 1] == '/') inComment = true;
    if (inComment) { i++; continue; }
    if (c == '"') { inStr = !inStr; i++; continue; }
    size_t len = c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : (c >= 0xC0 ? 2 : 1));
    if (inStr && len > 1 && i + len <= src.size()) {
      uint32_t cp = len == 2 ? (c & 0x1F) : (len == 3 ? (c & 0x0F) : (c & 0x07));
      for (size_t k = 1; k < len; k++) cp = (cp << 6) | ((unsigned char)src[i + k] & 0x3F);
      const lgfx::IFont *fs[] = {draw::f16(), draw::f20(), draw::f24(), draw::f28()};
      for (auto *ft : fs) {
        lgfx::FontMetrics m;
        if (!ft->updateFontMetric(&m, (uint16_t)cp)) { bad++; printf("FAIL %s:%d  font に無い字: %s (U+%04X)\n", path, line, src.substr(i, len).c_str(), (unsigned)cp); break; }
      }
    }
    i += len;
  }
  return bad;
}

int main(int argc, char **argv) {
  bool check = argc > 1 && !strcmp(argv[1], "--check"), bench = argc > 1 && !strcmp(argv[1], "--bench");
  if (argc < 2) { fprintf(stderr, "usage: uishot <outdir> [prefix] | --check | --bench\n"); return 2; }
  std::string dir = argv[1], prefix = argc > 2 ? argv[2] : "after";
  int fail = 0, n = 0;
  for (int b = 0; b < 2; b++) {
    setBoard(b == 1);
    for (auto &sc : scenes()) {
      n++;
      if (bench) {
        const int N = 100;
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < N; i++) sc.render();
        double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / N;
        printf("%-10s %-22s %8.1f us\n", B->name, sc.name.c_str(), us);
        continue;
      }
      sc.render();
      if (check) {
        int bad = outsideCircle();
        if (bad) { fail++; printf("FAIL %s %s: 円の外に %d 画素\n", B->name, sc.name.c_str(), bad); }
        continue;
      }
      std::string path = dir + "/" + prefix + "_" + B->name + "_" + sc.name + ".png";
      if (!savePng(path)) { fprintf(stderr, "書けません: %s\n", path.c_str()); return 1; }
    }
  }
  if (check) {
    fail += missingGlyphs("src/strings.h");
    printf("uishot --check: %d 画面 / %d 失敗\n", n, fail);
  }
  return fail ? 1 : 0;
}
