// ランチャーの全画面を host で PNG に描く道具（実機なし）。src/draw.h（実機と同じ描画）を M5GFX のスプライトで動かす。
//   作る:   cmake -S tools/uishot -B build/uishot && cmake --build build/uishot -j
//   描く:   build/uishot/uishot <出力先の dir> [接頭辞（既定 after）]     → <接頭辞>_<機種>_<番号>_<名前>.png（StopWatch 466×466・CoreS3 320×240）
//   確かめ: build/uishot/uishot --check    丸い画面の円の外に描いていないか・文言の表に font に無い字（□ になる字）が無いか（ctest の uishot_check。リポジトリの直下で）
//           ＋ 部分だけ描き直したコマ（滑りの途中・分の変わり目・押した手応え・選択の移動・進み具合）が、全部描いたコマと 1 画素も違わないか
//           ＋ 帯ごとに描いた絵（CoreS3 の実機の方式）が、全画面へ 1 回で描いた絵と 1 画素も違わないか・帯の外へ書いていないか
//           ＋ RAM に写した font（src/fastfont.h）の字が、元の font と 1 画素も違わないか
//   測る:   build/uishot/uishot --bench    1 コマの仕事の量（スプライトへ書く画素・画面へ送る画素・font をたどる量・アイコンを描き直す数）と host の時間。
//           host の時間は実機の時間を表さない（PC はメモリも flash も速い。2026-12-08 CoreS3 実測: host 28µs の画面が実機 135ms）。
//           実機で効くのは「量」のほう。実機の時間は、シリアルの perf で測る（docs/design.md 18.6）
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
#include "../../src/touchcal.h"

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
    v.push_back(app("companion", "コンパニオン", F(tx::kStInstalledFmt, "0.5.3"), draw::kOk, icon::kLast));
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
      Tile t = app("paint", "おえかき", F(tx::kStInstalledSdFmt, "1.0.0"), draw::kOk, icon::kSd | icon::kSync);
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
  // 詳細は「起動 1 つ・アップデート 1 つ」（CoreS3 だけ「素材を更新」が続く）。見出しの 2 行目に、区画より新しい版（目録か SD）
  auto inst = [](const char *ver, const char *mb, const char *mb2) { v.info[0] = SMALL ? F(tx::kDtInstalledShortFmt, ver, mb) : F(tx::kDtInstalledFmt, ver, mb, mb2); v.infoCol[0] = draw::kFg; };
  auto newer = [](const char *ver, bool sd) { v.info[1] = F(SMALL ? tx::kDtNewerShortFmt : tx::kDtNewerFmt, ver, sd ? tx::kDtSrcSd : tx::kDtSrcCat); v.infoCol[1] = draw::kWarn; };
  auto tail = [](bool sync) { if (SMALL && sync) v.items.push_back(mk(tx::kSyncItem, draw::kBtn, true, tx::kSyncItemSub)); v.items.push_back(mk(tx::kDelete)); };
  add("07_detail_update", [=] {   // 目録が新しい（SD の写しも古い）
    v = detailView(tiles(true)[1]);
    inst("1.3.0", "1.8MB", "2.3MB"); newer("1.4.0", false);
    v.items.push_back(SMALL ? mk(tx::kBoot, draw::kGo, true, tx::kBootReturns, draw::kDim) : mk(tx::kBoot, draw::kGo));
    v.items.push_back(mk(SMALL ? tx::kUpdate : tx::kUpdate, draw::kBtn, true, F(SMALL ? tx::kUpdSubCatSdFmt : tx::kUpdSubCatFmt, "1.4.0"), draw::kWarn));
    tail(true);
    renderView();
  });
  add("08_detail_new", [=] {   // 未インストール（目録だけ）
    v = detailView(tiles(true)[4]);
    v.info[0] = tx::kDtNotInstalled; newer("0.1.0", false);
    v.items.push_back(mk(tx::kBoot, draw::kGo, false)); v.items.push_back(mk(tx::kInstall, draw::kBtn, true, F(tx::kUpdSubCatFmt, "0.1.0"), draw::kWarn)); v.items.push_back(mk(tx::kDelete, draw::kBtn, false));
    renderView(1);
  });
  if (SMALL) {
    add("09_detail_sd", [=] {   // SD の写しが区画より新しい: 起動は SD から本体へ写す・アップデートも SD から写す
      v = detailView(tiles(true)[2]);
      inst("0.1.0", "1.5MB", ""); newer("0.2.0", true);
      v.items.push_back(mk(tx::kBoot, draw::kGo, true, tx::kBootSdUpdate, draw::kWarn));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, true, F(tx::kUpdSubSdFmt, "0.2.0"), draw::kWarn));
      tail(true);
      renderView();
    });
    add("09b_detail_sd_older", [=] {   // SD の写しが区画より古い（目録から新しい版を入れた後・目録は未取得）: 起動は本体のまま・アップデートで SD を新しくする
      v = detailView(tiles(true)[2]);
      inst("0.4.2", "1.9MB", ""); v.info[1] = tx::kDtLatestNoCat; v.infoCol[1] = draw::kDim;
      v.items.push_back(mk(tx::kBoot, draw::kGo, true));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, true, tx::kUpdSubWriteSd, draw::kWarn));
      tail(true);
      renderView();
    });
    add("09c_detail_sd_only", [=] {   // SD にだけある（本体に無い）
      v = detailView(tiles(true)[2]);
      v.info[0] = tx::kDtNotInstalled; newer("0.2.0", true);
      v.items.push_back(mk(tx::kBoot, draw::kGo, true, tx::kBootFromSd, draw::kWarn));
      v.items.push_back(mk(tx::kInstall, draw::kBtn, true, F(tx::kUpdSubSdFmt, "0.2.0"), draw::kWarn));
      tail(true);
      renderView();
    });
    add("09d_detail_latest", [=] {   // 何も古くない: アップデートは押せない
      v = detailView(tiles(true)[2]);
      inst("0.4.2", "1.9MB", ""); v.info[1] = tx::kDtLatest; v.infoCol[1] = draw::kDim;
      v.items.push_back(mk(tx::kBoot, draw::kGo, true));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, false, tx::kWhyLatest));
      tail(true);
      renderView();
    });
    add("10_detail_noshim", [=] {
      v = detailView(tiles(true)[0]);
      inst("0.4.9", "2.1MB", ""); v.info[1] = tx::kDtLatest; v.infoCol[1] = draw::kDim;
      v.items.push_back(mk(tx::kBoot, draw::kGo, true, tx::kBootNoReturn, draw::kWarn));
      v.items.push_back(mk(tx::kUpdate, draw::kBtn, false, tx::kWhyLatest));
      tail(true);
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
    v.items.push_back(mk(tx::kMenuTouch, draw::kBtn, true, tx::kMenuTouchOff));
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
    v.items.push_back(info(tx::kSetupWifi2, tx::kNone, draw::kFg));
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
  add("23_catalog_updating", [] { draw::catalogWait(cv, *B, tx::kPgCatUpdating, F(tx::kPgCatUpdatingFmt, "ChaosHead", "0.4.3"), F(tx::kPgCatElapsedFmt, 12), caps.buttons ? tx::kPgCatCancelKeys : tx::kPgCatCancelTouch, false); });
  add("21_splash", [] { draw::splash(cv, *B, tiles(true)[0], 0.6f, caps.buttons); });
  if (!SMALL) add("22_home_sliding", [] { v = homeView(true); home.focus = 2; home.shift = 0.5f; renderView(); });
  else add("22_home_pressed", [] { v = homeView(true); home.pressed = 1; renderView(); });
  // 素材の更新（SD・CoreS3）
  add("23_confirm_sync", [] {
    v.title = tx::kSyncTitle; v.firstSlot = 1;
    v.body = {"ChaosHead", F(tx::kSyncBodyFmt, 4218, "507.5MB"), F(tx::kSyncEtaFmt, "31 分")};
    v.items.push_back(mk(tx::kCancel)); v.items.push_back(mk(tx::kSyncGo, draw::kGo));
    renderView();
  });
  add("24_confirm_sync_install", [] {
    v.title = tx::kSyncInstTitle; v.firstSlot = 1;
    v.body = {"ChaosHead", F(tx::kSyncInstBodyFmt, "1.6MB", "507.5MB"), F(tx::kSyncEtaFmt, F(tx::kDurHourFmt, 1, 5).c_str())};
    v.items.push_back(mk(tx::kCancel)); v.items.push_back(mk(tx::kSyncInstGo, draw::kGo));
    renderView();
  });
  add("25_confirm_sync_launch", [] {
    v.title = tx::kSyncLaunchTitle; v.titleCol = draw::kWarn; v.firstSlot = 1;
    v.body = {"ChaosHead", F(tx::kSyncLaunchBodyFmt, "12.4MB"), F(tx::kSyncEtaFmt, F(tx::kDurMinFmt, 2).c_str())};
    v.items.push_back(mk(tx::kSyncLaunchGo, draw::kGo)); v.items.push_back(mk(tx::kSyncLaunchSkip));
    renderView();
  });
  add("26_progress_sync", [] {
    draw::progress(cv, *B, tx::kPgSyncFetch, F(tx::kPgSyncCountFmt, 1530, 4218) + F(tx::kPgSyncFailedFmt, 2) + F(tx::kPgSyncEtaFmt, F(tx::kDurMinFmt, 14).c_str()), 0.36f, F(tx::kPgSyncHintRateFmt, "812KB"));
  });
  add("26b_progress_sync_confirm", [] {   // 1 回目のタッチの後（もう一度で中止）
    draw::progress(cv, *B, tx::kPgSyncCheck, F(tx::kPgSyncCountFmt, 3198, 4180), 0.76f, tx::kPgSyncConfirm);
  });
  add("27_result_sync_partial", [] {
    v.title = tx::kResSyncPartial; v.titleCol = draw::kErr; v.firstSlot = 2;
    v.body = wrapBody(F(tx::kResSyncPartialFmt, 3));
    v.pin = mk(tx::kBack);
    renderView(-1);
  });
  add("28_detail_sync", [] {
    v = detailView(tiles(true)[1]);
    v.items.push_back(mk(tx::kBoot, draw::kGo));
    v.items.push_back(mk(tx::kSyncItem, draw::kBtn, true, F(tx::kSyncAvailFmt, "12.4MB"), draw::kWarn));
    v.items.push_back(mk(tx::kDelete));
    renderView();
  });
  // タッチの補正（22 章）
  add("29_touchcal_menu", [] {
    v.title = tx::kTcTitle;
    v.items.push_back(info(tx::kTcHow, tx::kTcHowSub, draw::kAccent));
    v.items.push_back(mk(tx::kTcStart, draw::kGo, true, tx::kTcNowOn));
    v.items.push_back(mk(tx::kTcReset, draw::kBtn, true, tx::kTcResetSub));
    v.pin = mk(tx::kBack);
    renderView(1);
  });
  auto target = [](int i) {
    touchcal::Pt tg[touchcal::kN];
    touchcal::targets(B->round, B->w, B->h, tg);
    draw::touchTarget(cv, *B, (int)tg[i].x, (int)tg[i].y, F(tx::kTcStepFmt, i + 1, touchcal::kN), tx::kTcPrompt, caps.buttons ? tx::kTcCancelKeys : tx::kTcCancelTouch, !caps.buttons);
  };
  add("30_touchcal_target_center", [=] { target(0); });
  add("30b_touchcal_target_bottom", [=] { target(2); });
  add("30c_touchcal_target_corner", [=] { target(SMALL ? 4 : 3); });
  add("31_touchcal_result", [] {
    v.title = tx::kTcResultTitle; v.titleCol = draw::kOk; v.firstSlot = 2;
    v.body = {F(tx::kTcBeforeFmt, 14.3), F(tx::kTcAfterFmt, 2.1)};
    v.items.push_back(mk(tx::kTcSave, draw::kGo)); v.items.push_back(mk(tx::kTcAgain)); v.pin = mk(tx::kTcQuit);
    renderView();
  });
  add("32_touchcal_fail", [] {
    v.title = tx::kTcFailTitle; v.titleCol = draw::kErr; v.firstSlot = 2;
    v.body = wrapBody(tx::kTcFailFar);
    v.items.push_back(mk(tx::kTcAgain, draw::kGo)); v.pin = mk(tx::kTcQuit);
    renderView();
  });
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

// ---- 部分だけ描き直したコマが、全部描いたコマと同じ絵になること（--check）
static std::vector<uint16_t> grab() {
  const uint16_t *p = (const uint16_t *)cv.getBuffer();
  return std::vector<uint16_t>(p, p + B->w * B->h);
}
static int diffCount(const std::vector<uint16_t> &a) {
  const uint16_t *p = (const uint16_t *)cv.getBuffer();
  int n = 0;
  for (size_t i = 0; i < a.size(); i++) n += a[i] != p[i];
  return n;
}
static void fresh() { draw::shown() = draw::kShownNone; }
static void setupList() {
  v = View();
  v.title = tx::kMenu;
  v.items.push_back(mk(tx::kApps, draw::kGo));
  v.items.push_back(mk(tx::kBootNow));
  v.items.push_back(mk(tx::kLater, draw::kBtn, true, "sub"));
  v.pin = mk(tx::kBack);
}
// partial() が描いたスプライトと、full() が描いたスプライトを比べる
static int samePixels(const char *what, std::function<void()> before, std::function<void()> partial, std::function<void()> full) {
  resetStatus();
  fresh(); before();
  partial();
  auto got = grab();
  fresh(); full();
  int d = diffCount(got);
  if (d) printf("FAIL %s %s: 部分の描き直しが、全部描いた絵と %d 画素ちがう\n", B->name, what, d);
  return d ? 1 : 0;
}
static int partialChecks() {
  int fail = 0;
  resetStatus();
  if (B->round) {
    v = homeView(true);
    for (int step = 0; step < 6; step++) {   // 滑り: いろいろな位置から、アイコンの帯だけ／名前も
      float sh[] = {0.9f, 0.5f, 0.12f, 0, -0.6f, 1.7f};
      fail += samePixels("home_slide",
        [&] { home = draw::Home(); home.focus = step % 5; home.shift = sh[(step + 1) % 6]; draw::homeCarousel(cv, *B, v, home, st); },
        [&] { home.focus = (step + 1) % 5; home.shift = sh[step]; draw::homeCarousel(cv, *B, v, home, st, draw::kIcons | draw::kLabel);
              home.shift = sh[(step + 2) % 6]; draw::homeCarousel(cv, *B, v, home, st, draw::kIcons); },
        [&] { draw::homeCarousel(cv, *B, v, home, st); });
    }
    fail += samePixels("home_minute",
      [&] { home = draw::Home(); draw::homeCarousel(cv, *B, v, home, st); },
      [&] { st.mm = 48; st.battery = 9; draw::homeCarousel(cv, *B, v, home, st, draw::kTop); },
      [&] { draw::homeCarousel(cv, *B, v, home, st); });
  } else {
    v = homeView(true);
    fail += samePixels("home_press",
      [&] { home = draw::Home(); draw::homeGrid(cv, *B, v, home, st); },
      [&] { home.pressed = 4; draw::homeGrid(cv, *B, v, home, st, 0, 4); home.pressed = 1; draw::homeGrid(cv, *B, v, home, st, 0, 4); draw::homeGrid(cv, *B, v, home, st, 0, 1); },
      [&] { draw::homeGrid(cv, *B, v, home, st); });
    fail += samePixels("home_minute",
      [&] { home = draw::Home(); draw::homeGrid(cv, *B, v, home, st); },
      [&] { st.mm = 48; st.battery = 9; draw::homeGrid(cv, *B, v, home, st, draw::kTop); },
      [&] { draw::homeGrid(cv, *B, v, home, st); });
  }
  // 一覧・時計: 選択が動いた 2 行だけ
  for (int k = 0; k < 2; k++) {
    if (k == 1 && !B->round) break;
    std::vector<ui::Cell> cells;
    auto drawAll = [&] {
      cells = k == 0 ? draw::list(cv, *B, caps, v, nav, st) : draw::clock(cv, *B, caps, v, nav, st);
    };
    fail += samePixels(k == 0 ? "list_move" : "clock_move",
      [&] { if (k == 0) setupList(); else v = clockView();
            if (!caps.pinnedRow) v.pinned = false;
            nav = ui::ListNav(); nav.setup((int)v.items.size(), v.pinned, B->slots - v.firstSlot); nav.focus = 0; drawAll(); },
      [&] { int y0, y1; int old = nav.focus; nav.focus = 1; draw::rowsOnly(cv, *B, v, cells, nav.focus, old, nav.focus, y0, y1); },
      drawAll);
  }
  // 進み具合・起動前の画面: 伸びた分だけ
  fail += samePixels("progress_step",
    [&] { draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 0.0f); draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 0.1f); },
    [&] { for (int p = 12; p <= 100; p += 2) draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, p / 100.f); },
    [&] { draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 1.0f); });
  {
    std::string sub = F(tx::kPgCatUpdatingFmt, "ChaosHead", "0.4.3"), hint = tx::kPgCatCancelTouch;
    fail += samePixels("catalog_wait_step",
      [&] { draw::catalogWait(cv, *B, tx::kPgCatUpdating, sub, F(tx::kPgCatElapsedFmt, 3), hint, false); },
      [&] { for (int s = 4; s <= 12; s++) draw::catalogWait(cv, *B, tx::kPgCatUpdating, sub, F(tx::kPgCatElapsedFmt, s), hint, true); },
      [&] { draw::catalogWait(cv, *B, tx::kPgCatUpdating, sub, F(tx::kPgCatElapsedFmt, 12), hint, false); });
  }
  Tile t0 = tiles(true)[0];
  fail += samePixels("splash_step",
    [&] { draw::splash(cv, *B, t0, 0.0f, caps.buttons); },
    [&] { for (int p = 1; p <= 73; p++) draw::splash(cv, *B, t0, p / 100.f, caps.buttons); },
    [&] { draw::splash(cv, *B, t0, 0.73f, caps.buttons); });
  // 輪: 少しずつ伸ばしても、1 回で描いても同じ
  if (B->round) {
    fail += samePixels("ring_steps",
      [&] { cv.fillScreen(0); },
      [&] { int a = 0; for (int d = 7; d <= 331; d += 9) { draw::ring(cv, 233, 233, 215, 227, a, d, draw::kAccent); a = d; } },
      [&] { cv.fillScreen(0); draw::ring(cv, 233, 233, 215, 227, 0, 331, draw::kAccent); });
  }
  return fail;
}
// RAM に写した font の字が、元の font と同じ絵になること（RAM が足りず元の font へ落ちる場合も）
static int fontChecks() {
  struct Pair { const lgfx::IFont *fast; const lgfx::IFont *rom; const uint8_t *raw; };
  Pair ps[] = {{draw::f16(), &lgfx::fonts::lgfxJapanGothicP_16, lgfx_font_japan_gothic_p_16}, {draw::f20(), &lgfx::fonts::lgfxJapanGothicP_20, lgfx_font_japan_gothic_p_20},
               {draw::f24(), &lgfx::fonts::lgfxJapanGothicP_24, lgfx_font_japan_gothic_p_24}, {draw::f28(), &lgfx::fonts::lgfxJapanGothicP_28, lgfx_font_japan_gothic_p_28}};
  const char *lines[] = {"ControlDeck 0.4.0 (v1.2) #%&@", "アップデートあり・未インストール", "電源を切らないでください。起動します", "前回は異常終了しました（月火水木金土日）", "\xE2\x80\xBA は無い字"};
  int fail = 0;
  for (auto &p : ps) {
    fastfont::Font small(p.raw, 64);   // すぐ一杯になる: 入らない字は元の font で描く
    const lgfx::IFont *cand[] = {p.fast, &small};
    for (auto *f : cand) {
      for (int pass = 0; pass < 2; pass++) {   // 2 回目は RAM に入った後
        cv.fillScreen(0);
        int y = 4;
        for (auto *l : lines) { draw::text(cv, p.rom, draw::kFg, l, 2, y, lgfx::top_left); y += 32; }
        int wRom = 0, wFast = 0;
        cv.setFont(p.rom);
        for (auto *l : lines) wRom += cv.textWidth(l);
        auto want = grab();
        cv.fillScreen(0);
        y = 4;
        for (auto *l : lines) { draw::text(cv, f, draw::kFg, l, 2, y, lgfx::top_left); y += 32; }
        cv.setFont(f);
        for (auto *l : lines) wFast += cv.textWidth(l);
        int d = diffCount(want);
        if (d || wRom != wFast) { fail++; printf("FAIL font: RAM に写した font の絵が元と %d 画素ちがう（幅 %d / %d）\n", d, wFast, wRom); }
      }
    }
  }
  return fail;
}

// 帯ごとに描く方式（CoreS3 の実機。src/main.cpp の paint）: 内蔵 RAM の帯 1 本へ、切り抜きを合わせて同じ描画を帯の数だけ走らせる。
// その絵が、全画面のスプライトへ 1 回で描いた絵と 1 画素も違わないこと（帯の外へ書いていないことも、前後の番兵で確かめる）
static int stripCheck(const Scene &sc, bool cores3) {
  const int W = B->w, H = B->h, ROWS = 80, GUARD = 64;
  fresh();
  sc.render();
  auto want = grab();
  std::vector<uint16_t> buf(W * ROWS + 2 * GUARD, 0xA55A), got(W * H, 0);
  int bad = 0;
  for (int ys = 0; ys < H; ys += ROWS) {
    int rows = std::min(ROWS, H - ys);
    std::fill(buf.begin(), buf.end(), 0xA55A);
    cv.setBuffer((uint8_t *)(buf.data() + GUARD) - (ptrdiff_t)ys * W * 2, W, H, 16);
    cv.setClipRect(0, ys, W, rows);
    fresh();
    sc.render();
    for (int i = 0; i < GUARD; i++) bad += buf[i] != 0xA55A;
    for (size_t i = GUARD + (size_t)W * rows; i < buf.size(); i++) bad += buf[i] != 0xA55A;
    memcpy(got.data() + ys * W, buf.data() + GUARD, (size_t)W * rows * 2);
  }
  int d = 0;
  for (int i = 0; i < W * H; i++) d += got[i] != want[i];
  setBoard(cores3);   // 全画面のスプライトへ戻す
  if (d || bad) printf("FAIL %s %s: 帯ごとに描いた絵が全画面の絵と %d 画素ちがう・帯の外へ %d 語書いた\n", B->name, sc.name.c_str(), d, bad);
  return (d || bad) ? 1 : 0;
}

// ---- 1 コマの仕事の量（--bench）
struct Work {
  const char *name;
  std::function<void()> prep;   // 測る前の状態を作る（全部描く）
  std::function<void()> frame;  // 測る 1 コマ
  int pushed;                   // 画面へ送る画素
};
static void benchRow(const char *name, const std::function<void()> &prep, const std::function<void()> &frame, int pushed) {
  // 書いた画素: スプライトを印の色で埋めてから 1 コマ描き、印でなくなった画素を数える（黒を塗った所も数えるため、印は使わない色）
  const uint16_t kMark = 0x0821;
  if (prep) prep();
  uint16_t *p = (uint16_t *)cv.getBuffer();
  std::vector<uint16_t> keep(p, p + B->w * B->h);
  frame();   // 作り置き（アイコン・font）を温める
  if (prep) prep();
  for (int i = 0; i < B->w * B->h; i++) p[i] = kMark;
  fastfont::Stats f0 = fastfont::stats();
  draw::TileStats t0 = draw::tileStats();
  frame();
  fastfont::Stats f1 = fastfont::stats();
  draw::TileStats t1 = draw::tileStats();
  int wrote = 0;
  for (int i = 0; i < B->w * B->h; i++) wrote += p[i] != kMark;
  const int N = 200;
  double us = 0;
  for (int i = 0; i < N; i++) {
    if (prep) prep();
    auto a = std::chrono::steady_clock::now();
    frame();
    us += std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - a).count();
  }
  printf("%-10s %-22s %7d %7d %6u %6u %8u %5u %9.1f\n", B->name, name, wrote, pushed < 0 ? B->w * B->h : pushed, (unsigned)(f1.lookups - f0.lookups),
         (unsigned)(f1.walks - f0.walks), (unsigned)(f1.walkBytes - f0.walkBytes), (unsigned)(t1.renders - t0.renders), us / N);
}
static void benchPartials() {
  resetStatus();
  const int W = B->w;
  if (B->round) {
    v = homeView(true);
    auto prep = [] { fresh(); home = draw::Home(); home.focus = 1; home.shift = 0.6f; draw::homeCarousel(cv, *B, v, home, st); };
    benchRow("~home_slide_frame", prep, [] { home.shift = 0.4f; draw::homeCarousel(cv, *B, v, home, st, draw::kIcons); }, W * (draw::kCarIconsY1 - draw::kCarIconsY0));
    benchRow("~home_move_first", prep, [] { home.focus = 2; home.shift = 1; draw::homeCarousel(cv, *B, v, home, st, draw::kIcons | draw::kLabel); }, W * (draw::kCarLabelY1 - draw::kCarIconsY0));
    benchRow("~home_minute", prep, [] { draw::homeCarousel(cv, *B, v, home, st, draw::kTop); }, W * draw::kCarTopH);
  } else {
    v = homeView(true);
    auto prep = [] { fresh(); home = draw::Home(); draw::homeGrid(cv, *B, v, home, st); };
    benchRow("~home_press", prep, [] { home.pressed = 1; draw::homeGrid(cv, *B, v, home, st, 0, 1); }, ui::gridCellW(*B) * ui::gridCellH(*B));
    benchRow("~home_minute", prep, [] { draw::homeGrid(cv, *B, v, home, st, draw::kTop); }, W * ui::kGridTop);
  }
  static std::vector<ui::Cell> cells;
  auto prepList = [] {
    fresh(); setupList();
    if (!caps.pinnedRow) v.pinned = false;
    nav = ui::ListNav(); nav.setup((int)v.items.size(), v.pinned, B->slots - v.firstSlot); nav.focus = 0;
    cells = draw::list(cv, *B, caps, v, nav, st);
  };
  benchRow("~list_move", prepList, [] { int y0, y1; draw::rowsOnly(cv, *B, v, cells, 1, 0, 1, y0, y1); }, W * (2 * B->rowH + B->gap));
  auto prepProg = [] { fresh(); draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 0.40f); };
  benchRow("~progress_step", prepProg, [] { draw::progress(cv, *B, tx::kPgInstall, tx::kPgKeepPower, 0.42f); }, B->round ? 240 * 84 + 60 * 60 : W * 68);
  static Tile t0;
  t0 = tiles(true)[0];
  auto prepSplash = [] { fresh(); draw::splash(cv, *B, t0, 0.40f, caps.buttons); };
  benchRow("~splash_step", prepSplash, [] { draw::splash(cv, *B, t0, 0.42f, caps.buttons); }, B->round ? 40 * 40 : (W - 80) * 8);
}

int main(int argc, char **argv) {
  bool check = argc > 1 && !strcmp(argv[1], "--check"), bench = argc > 1 && !strcmp(argv[1], "--bench");
  if (argc < 2) { fprintf(stderr, "usage: uishot <outdir> [prefix] | --check | --bench\n"); return 2; }
  std::string dir = argv[1], prefix = argc > 2 ? argv[2] : "after";
  int fail = 0, n = 0;
  for (int b = 0; b < 2; b++) {
    setBoard(b == 1);
    if (bench && b == 0) {
      printf("1 コマの仕事の量。実機で時間になるのは左の 6 列（host の時間は実機を表さない。実機はシリアルの perf で測る）\n");
      printf("~ の行は、部分だけ描き直すコマ（滑りの途中・分の変わり目・押した手応え・選択の移動・進み具合）\n");
      printf("%-10s %-22s %7s %7s %6s %6s %8s %5s %9s\n", "機種", "画面", "書く画素", "送る画素", "字", "font探し", "探すbyte", "icon描き", "host µs");
    }
    for (auto &sc : scenes()) {
      n++;
      if (bench) {
        benchRow(sc.name.c_str(), nullptr, [&] { fresh(); sc.render(); }, -1);
        continue;
      }
      fresh();
      sc.render();
      if (check) {
        int bad = outsideCircle();
        if (bad) { fail++; printf("FAIL %s %s: 円の外に %d 画素\n", B->name, sc.name.c_str(), bad); }
        fail += stripCheck(sc, b == 1);
        continue;
      }
      std::string path = dir + "/" + prefix + "_" + B->name + "_" + sc.name + ".png";
      if (!savePng(path)) { fprintf(stderr, "書けません: %s\n", path.c_str()); return 1; }
    }
    if (bench) benchPartials();
    if (check) fail += partialChecks();
  }
  if (check) fail += fontChecks();
  if (bench) {
    fastfont::Stats fs = fastfont::stats();
    printf("font: 全画面を描いた後、RAM に持つ字 %u・RAM %u バイト（4 つの大きさの合計。英数字の部分を含む）・入りきらず元の font で描いた回数 %u\n", (unsigned)fs.glyphs, (unsigned)fs.ramBytes, (unsigned)fs.fallbacks);
    size_t tb = 0;
    for (auto &e : draw::tileCache()) tb += (size_t)e.spr->width() * e.spr->height() * 2;
    printf("icon: 作り置き %u 個・%u バイト（実機では PSRAM）\n", (unsigned)draw::tileCache().size(), (unsigned)tb);
  }
  if (check) {
    fail += missingGlyphs("src/strings.h");
    printf("uishot --check: %d 画面 / %d 失敗\n", n, fail);
  }
  return fail ? 1 : 0;
}
