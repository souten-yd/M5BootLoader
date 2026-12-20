// ControlDeck ランチャー（最小の BIOS）v2。設計: docs/design.md
// 役目: 待ち受け（時刻・日付・電池）／アプリの一覧（入っている・更新あり・未導入）／入れる・更新する／起動（自動・選んで・前の版で）／
//       設定の表示（Wi-Fi・住所・組み付けは ControlDeck が USB で書く: prov）／診断（画面・ControlDeck・USB シリアル）／アプリの領域の管理（区画表を時計の中で書き換える）。
// 画面: ホームはアイコン式（StopWatch = 横のカルーセル・CoreS3 = 3×2 の格子）。詳細・メニューは大きい行のリスト。
// スイッチ（黄・青）でもタッチでも同じ操作ができる（input_m5.h・input_cores3.h・ui.h）。絵は draw.h、文言は strings.h、色と頭文字は icon.h。
#include <M5Unified.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_rtc_time.h>
#include <sys/time.h>
#include <cstdarg>
#include <map>
#include <string>
#include <vector>
#include "applru.h"
#include "nvstidy.h"
#include "board.h"
#include "ctl.h"
#include "catwait.h"
#include "compact.h"
#include "draw.h"
#include "icon.h"
#include "image.h"
#if defined(BOARD_CORES3)
#include "input_cores3.h"
#include "sdfile.h"
#include "sdremote.h"
#include "sdstore.h"
#include "sdsyncrun.h"
#else
#include "input_m5.h"
#endif
#include "installer.h"
#include "instplan.h"
#include "ptable.h"
#include "sdcat.h"
#include "updplan.h"
#include "sdlock.h"
#include "sdsync.h"
#include "selfupd.h"
#include "ptflash.h"
#include "store.h"
#include "strings.h"
#include "ui.h"
#include "touchstore.h"
#include "psbuf.h"
#if defined(M5OS)
#include <FFat.h>
#include "osplan.h"
#include "../os/appstore.h"
#include "../os/elfrun.h"
#if defined(M5OS_FLEET_USB_ENABLE)
#include "../os/fleet_store.h"
#endif
#include "savesyncrun.h"
#include "sdremote.h"
#endif

#if defined(BOARD_CORES3)
#define LAUNCHER_BOARD "cores3"
#else
#define LAUNCHER_BOARD "stopwatch"
#endif
#if defined(M5OS)
// M5OS の印（自己更新で届いた像がこの機種の M5OS かを確かめる。docs/os.md）。ランチャーの印とは別（ランチャーの像を OS の面へ入れない）
#define OS_MARK_PREFIX "M5OS-SELF:1|" LAUNCHER_BOARD "|"
const char kSelfMark[] = OS_MARK_PREFIX LAUNCHER_VERSION "|";
// アプリは loop のタスクで動かす（elfrun::run の stackBytes = 0）。別のタスクのスタックを内蔵 RAM に取らないため
SET_LOOP_TASK_STACK_SIZE(16 * 1024);
#else
// ランチャーの印（自己更新の照合に使う。selfupd::kMarkPrefix と同じ形。design.md 19 章）。起動のたびにシリアルへ出す（リンクで消えないように）
const char kSelfMark[] = "CDLAUNCHER-SELF:1|" LAUNCHER_BOARD "|" LAUNCHER_VERSION "|";
#endif

// bootloader のロールバック（pioarduino の既定で有効）: Arduino は起動の最初に「この像は正常」と自動で知らせるが、ランチャーは
// 自己更新の写しで動くときだけ、自分で確かめてから知らせる（selfUpdateOnBoot）。factory で動くときは関係しない。
extern "C" bool verifyRollbackLater() { return true; }

namespace {
// 色は draw.h の 1 か所（ここは短い別名）
constexpr uint16_t C_FG = draw::kFg, C_DIM = draw::kDim, C_ACCENT = draw::kAccent, C_WARN = draw::kWarn, C_ERR = draw::kErr, C_OK = draw::kOk;
constexpr uint16_t C_BTN = draw::kBtn, C_GO = draw::kGo, C_DANGER = draw::kDanger;
constexpr uint32_t AUTO_SPLASH_MS = 1500;   // 起動の最初にランチャーに留まれる時間
constexpr uint32_t AUTO_SPLASH_USB_MS = 10000;   // PC が USB から再起動させたときの待ち（命令が届けば留まる）
constexpr int kMaxSlots = ptable::kMaxApps;
const ui::Board &B = board::kScreen;
const int W = B.w, CX = B.w / 2;
const bool SMALL = B.h < 300;   // CoreS3（320×240）。見出し・本文・時計・進み具合の位置を小さい画面用にする
#if defined(BOARD_CORES3)
using InputReader = inputcores3::Reader;
#else
using InputReader = inputm5::Reader;
#endif

// ------------------------------------------------------------ 状態
struct Slot {
  const esp_partition_t *part = nullptr;
  uint32_t off = 0, size = 0;
  bool valid = false;   // 先頭が 0xE9 で、アプリの記述（esp_app_desc_t）が読める
  uint32_t imgLen = 0;  // 画像の長さ（見出しから計算）。画像でなければ 0
  String id, ver;       // 台帳（cdlaunch の p<開始位置>）の名乗り。無ければ id は "slotN"・名前は「不明のアプリ」
  bool known = false;
  int8_t shim = -1;     // 像に launcher_shim.h の目印があるか（-1 = 未確認・0 = 無い・1 = ある）。CoreS3 だけ見る
  String sha;           // M5OS: app.json の sha256（台帳の代わり）
};
std::vector<Slot> slots;
std::vector<sdcat::App> sdApps;   // マイクロ SD の /apps にあるアプリ（SD が無ければ空）。CoreS3 だけ
Cfg cfg;
bool sdPresent = false;   // 直近の読み取りでカードが読めたか（CoreS3。bootSlot が cdenv の sd に使う）
std::vector<ctl::App> catalog;
bool catalogLoaded = false;
String notice, noticeErr;    // 操作の早見の 1 行目に出す 1 行（noticeErr が空でなければ赤）
String lastInstallMsg = "-"; // 診断の ota 欄
ctl::LauncherOffer selfOffer;   // ランチャーの配信（自己更新）。selfKnown = 確かめた（-1 = まだ・0 = 配信なし・1 = あり）
int selfKnown = -1;
bool selfNewer() { return selfKnown == 1 && ctl::cmpVer(selfOffer.version, LAUNCHER_VERSION) > 0; }
struct Err { uint32_t t; String m; } errRing[20];
int errCount = 0;

M5Canvas cv(&M5.Display);
enum class Screen { Clock, Home, Detail, Menu, Diag, Setup, Result, Confirm, ConfirmBoot, ConfirmSelf, ConfirmSync, TouchCal, TouchCalResult } screen = Screen::Clock;
enum Bid { B_NONE, B_BOOT, B_INSTALL, B_DEL, B_BACK, B_TO_APPS, M_OPEN, M_SETUP, M_REFRESH, M_TIME, M_AUTO, M_DIAG, M_SENDDIAG, M_SDSCAN, R_BOOT, C_DELDO, C_BOOTGO, C_INFO, M_SELF, C_SELFGO, B_SYNC, C_SYNCGO, C_SYNCSKIP, M_TOUCH, C_TCSTART, C_TCRESET, C_TCSAVE, B_NETBOOT, M_NETCACHE, B_ROW0 = 100 };

using draw::Item;
using draw::View;
View view;
draw::Home home;                      // ホームの選択・ページ・動きの途中のずれ
std::vector<ui::IconPos> homeIcons;   // 直近に描いたカルーセルのアイコン（タップの当たり）
std::vector<ui::Cell> homeCells;      // 直近に描いた格子のタイル
bool homeInit = false;
bool animating = false;               // カルーセルが滑っている最中
float animFrom = 0;
uint32_t animT0 = 0;
ui::ListNav nav;
std::vector<ui::Cell> curCells;
bool navReset = true;
InputReader reader;

String detailId;
// 素材の更新（SD・CoreS3。design.md 20 章）の確認の画面が持つ内容。Manual = 手で「素材を更新」・Install = 目録からのインストール・アップデートに続けて取り込む・Launch = 起動の前の確認
enum class SyncMode { Manual, Install, Launch };
struct SyncCtx {
  SyncMode mode = SyncMode::Manual;
  String id, name;
  sdsync::Work w;            // Manual: 計画した作業（件数・取る大きさ）
  uint64_t dataBytes = 0;    // Install・Launch: 目録の合計の大きさ（計画の前の見込み）
  uint32_t files = 0;
  uint32_t appSize = 0;      // Install: アプリの bin の大きさ
  int slot = -1;             // Launch: 起動する区画（-1 = M5OS の SD のアプリ。id で起動する）
} sy;
int bootTarget = -1;    // 「戻れないアプリです」の確認の対象（slots の番号）
int pendingBoot = -1;   // 入れた直後に「この版で起動」できる区画の開始位置（-1 = なし）
#if defined(M5OS)
String pendingBootId;                                     // M5OS: 入れた直後に「今すぐ起動」するアプリの id と置き場（SD に入れたアプリは区画の台帳に無い）
appstore::Where pendingBootWhere = appstore::Where::Flash;
#endif
String resultTitle, resultLine;
bool resultOk = true;
std::vector<std::string> resultBody;
bool failedBoot = false;      // 前の起動が確認できなかった・異常終了した
String failedReason;
uint32_t lastAct = 0;
bool awake = true, dimmed = false;
int lastMinute = -1;
bool tapTouchStay = false;
String osRunErr;   // 要求のアプリを起動できなかった理由（一覧で結果の画面に出す）
bool osReqSeen = false;

const char *resetName(esp_reset_reason_t r) {
  switch (r) {
    case ESP_RST_POWERON: return "poweron";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "int_wdt";
    case ESP_RST_TASK_WDT: return "task_wdt";
    case ESP_RST_WDT: return "wdt";
    case ESP_RST_DEEPSLEEP: return "deepsleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_EXT: return "ext";
    case ESP_RST_USB: return "usb";
    default: return "other";
  }
}

void logErr(const String &m) {
  errRing[errCount % 20] = {millis() / 1000, m};
  errCount++;
  Serial.println("[err] " + m);
}

String fmtMB(uint32_t bytes) { return String(bytes / 1048576.0, 1) + "MB"; }
String fmtSize(uint64_t b) { return b >= 1073741824ull ? String(b / 1073741824.0, 1) + "GB" : String(b / 1048576.0, 1) + "MB"; }
String hex6(uint32_t v) { char b[16]; snprintf(b, sizeof(b), "0x%06X", (unsigned)v); return b; }
int batteryPct() { return M5.Power.getBatteryLevel(); }
bool charging() { return M5.Power.isCharging(); }
String batteryRefusal() {
  if (charging() || batteryPct() >= 50) return "";
  char b[160];
  snprintf(b, sizeof(b), tx::kNtBatteryFmt, batteryPct());
  return b;
}

// ------------------------------------------------------------ 区画表（flash の今の表）
bool readLayout(ptable::Layout &l, bool dropStorage = true) {
  PSBUF(raw, ptable::kTableSize);
  std::string err;
  if (!ptflash::readTable(raw) || !ptable::parse(raw, raw_n, board::kArea, dropStorage, l, err)) {
    logErr(String("区画表を読めません: ") + err.c_str());
    return false;
  }
  return true;
}

// 区画表を RAM で検査して書く（再起動はしない）。成功で true。失敗は false（表は元のまま、または書き直し中の最悪は USB で戻す）。
// 詰め直し（compact）は、1 つ動かすたびにこれで表を書く。checkBattery = false は、電源断の続き（途中で止められない）
bool commitTable(const ptable::Layout &cur, const ptable::Layout &next, bool checkBattery = true) {
  std::string err;
  if (!ptable::check(next, err)) { logErr(String("表の検査に失敗: ") + err.c_str()); return false; }
  if (!ptable::sameFixed(cur, next)) { logErr("固定の区画が変わる表は書きません"); return false; }
  std::vector<uint8_t> tbl = ptable::build(next);
  ptable::Layout chk;
  if (!ptable::parse(tbl.data(), tbl.size(), board::kArea, false, chk, err) || ptable::build(chk) != tbl) { logErr("組み立てた表が読み戻せません"); return false; }
  if (checkBattery) {
    String why = batteryRefusal();
    if (why.length()) { logErr(why); return false; }
  }
  Serial.print(ptable::dump(cur, "partition table BEFORE").c_str());
  Serial.print(ptable::dump(next, "partition table AFTER (planned)").c_str());
  if (!ptflash::writeTable(tbl)) { logErr("区画表の書き込みに失敗"); return false; }
  ptable::Layout back;
  PSBUF(raw, ptable::kTableSize);
  if (ptflash::readTable(raw) && ptable::parse(raw, raw_n, board::kArea, false, back, err)) Serial.print(ptable::dump(back, "partition table AFTER (read back)").c_str());
  return true;
}

// 区画表を書き換えて、次の起動をランチャーにして再起動する（成功すると戻らない）。失敗は false。
// 手順: RAM で検査 → 書く → 読み戻して一致 → otadata を消す → 再起動。区画表は起動時にしか読まれないため。
bool applyTable(const ptable::Layout &cur, const ptable::Layout &next, bool stay) {
  if (!commitTable(cur, next)) return false;
  ptflash::eraseOtadata();
  if (stay) { Preferences p; if (p.begin("cdlaunch", false)) { p.putUChar("stay", 1); p.end(); } }
  Serial.println("[pt] done: restarting into launcher");
  delay(300);
  esp_restart();
  for (;;) {}
  return true;
}

// ------------------------------------------------------------ 区画と台帳
// shim（launcher_shim.h）の目印: shim 入りのアプリは像の中にこの文字列を持つ（shim/cores3/launcher_shim.h）。無いアプリは自分では
// ランチャーへ戻れない（otadata を消す部品が無い）。像を読んで探す（4KB ずつ・境目をまたぐ分は持ち越す）。
constexpr char kShimMark[] = "CDLAUNCHER-SHIM:1";
int scanShim(const esp_partition_t *p, uint32_t len) {
  static uint8_t buf[4096 + sizeof(kShimMark)];
  const size_t m = sizeof(kShimMark) - 1;
  size_t carry = 0;
  for (uint32_t o = 0; o < len; o += 4096) {
    size_t n = min((uint32_t)4096, len - o);
    if (esp_partition_read(p, o, buf + carry, n) != ESP_OK) return 0;
    size_t total = carry + n;
    if (total >= m && memmem(buf, total, kShimMark, m)) return 1;
    carry = min(m - 1, total);
    memmove(buf, buf + total - carry, carry);
  }
  return 0;
}
// PC の道具が区画の末尾 4KB に残した名乗り（"CDID1|id|版"）。最初の起動で台帳へ写して消す（nvs を PC から書かないため）
String readSeed(const esp_partition_t *p) {
  if (p->size < 0x20000) return "";
  uint8_t b[64];
  if (esp_partition_read(p, p->size - 4096, b, sizeof(b)) != ESP_OK || memcmp(b, "CDID1|", 6) != 0) return "";
  b[63] = 0;
  String v = String((const char *)b + 6);
  int nl = v.indexOf('\n');
  if (nl >= 0) v = v.substring(0, nl);
  int bar = v.indexOf('|');
  if (bar <= 0 || bar >= (int)v.length() - 1) return "";
  esp_partition_erase_range(p, p->size - 4096, 4096);   // 1 回だけ使う
  return v;
}

bool selfRecLoad(selfupd::Rec &r);
#if defined(M5OS)
// M5OS: 「区画」は本体の FAT（ffat）の /apps/<id>/app.elf。off は id から決まる番号（台帳の lastoff・u<off> の鍵に使う）
uint32_t osKey(const String &id) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < id.length(); i++) { h ^= (uint8_t)id[i]; h *= 16777619u; }
  h &= 0x7FFFFFFFu;
  return h ? h : 1;
}
void scanSlots() {
  slots.clear();
  std::vector<appstore::App> v;
  appstore::scanOne(appstore::Where::Flash, v);
  for (auto &a : v) {
    Slot s;
    s.id = a.id.c_str();
    s.ver = a.version.c_str();
    s.sha = a.sha256.c_str();
    s.off = osKey(s.id);
    s.size = s.imgLen = a.size;
    s.valid = true;
    s.known = true;
    s.shim = 1;
    slots.push_back(s);
  }
}
#else
void scanSlots() {
  slots.clear();
  std::vector<const esp_partition_t *> parts;
  selfupd::Rec su;
  bool suActive = selfRecLoad(su);   // 自己更新の写しの面はアプリとして見せない
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  for (; it; it = esp_partition_next(it)) {
    const esp_partition_t *p = esp_partition_get(it);
    if (suActive && p->address == su.off) continue;
    if (p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && p->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MIN + kMaxSlots) parts.push_back(p);
  }
  esp_partition_iterator_release(it);
  std::sort(parts.begin(), parts.end(), [](const esp_partition_t *a, const esp_partition_t *b) { return a->address < b->address; });
  // 旧版のアプリの begin() は面の番号（sN）で名乗る。その番号は「今の表」の ota_N なので、表を書き換える前のここで開始位置の名乗りへ移す
  for (auto *p : parts) {
    String legacy = ledger::slotKey(p->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);
    String v = ledger::get(legacy.c_str());
    if (v.length()) {
      ledger::put(ledger::partKey(p->address).c_str(), v);
      ledger::remove(legacy.c_str());
    }
  }
  auto byIndex = [&](int idx) -> const esp_partition_t * {
    for (auto *p : parts)
      if ((int)(p->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN) == idx) return p;
    return nullptr;
  };
  for (auto *p : parts) {   // 旧 A_<id>（面の番号）→ O_<id>（開始位置）
    String v = ledger::get(ledger::partKey(p->address).c_str());
    int bar = v.indexOf('|');
    if (bar <= 0) continue;
    String id = v.substring(0, bar);
    if (ledger::has(ledger::actKey(id).c_str()) && !ledger::has(ledger::offKey(id).c_str())) {
      Preferences pr;
      int idx = -1;
      if (pr.begin("cdlaunch", true)) { idx = pr.getInt(ledger::actKey(id).c_str(), -1); pr.end(); }
      if (const esp_partition_t *t = byIndex(idx)) ledger::putU(ledger::offKey(id).c_str(), t->address);
    }
    ledger::remove(ledger::actKey(id).c_str());
  }
  if (ledger::has("last") && !ledger::has("lastoff")) {   // 旧 last（面の番号）
    Preferences pr;
    int idx = -1;
    if (pr.begin("cdlaunch", true)) { idx = pr.getInt("last", -1); pr.end(); }
    if (const esp_partition_t *t = byIndex(idx)) ledger::putU("lastoff", t->address);
  }
  ledger::remove("last");
  // 区画表を書き換える前に残した印: 新しい区画が表に載ったら、名乗りと起動先を台帳へ載せ、古い区画の名乗りを消す
  String pend = ledger::get("pend");
  if (pend.length()) {
    int a = pend.indexOf('|'), b2 = pend.indexOf('|', a + 1), c2 = pend.indexOf('|', b2 + 1), d2 = pend.indexOf('|', c2 + 1);
    if (a > 0 && b2 > a && c2 > b2 && d2 > c2) {
      String id = pend.substring(0, a), ver = pend.substring(a + 1, b2);
      uint32_t nOff = pend.substring(b2 + 1, c2).toInt(), oOff = pend.substring(c2 + 1, d2).toInt();
      bool exists = false;
      for (auto *p : parts) exists |= p->address == nOff;
      if (exists) {
        ledger::put(ledger::partKey(nOff).c_str(), id + "|" + ver);
        ledger::putU(ledger::offKey(id).c_str(), nOff);
        if (oOff) ledger::put(ledger::partKey(oOff).c_str(), "");
      }
    }
    ledger::remove("pend");
  }
  for (auto *p : parts) {
    Slot s;
    s.part = p;
    s.off = p->address;
    s.size = p->size;
    esp_app_desc_t d;
    s.valid = esp_ota_get_partition_description(p, &d) == ESP_OK;   // 先頭の 0xE9 と記述の確認
    if (s.valid) {
      auto rd = [&](uint32_t o, uint8_t *b, size_t n) { return esp_partition_read(p, o, b, n) == ESP_OK; };
      s.imgLen = image::length(rd, p->size);
      String v = ledger::get(ledger::partKey(p->address).c_str());
      if (v.isEmpty() && board::kSeedIds) {
        v = readSeed(p);
        if (v.length()) ledger::put(ledger::partKey(p->address).c_str(), v);
      }
      int bar = v.indexOf('|');
      if (bar > 0) {
        s.id = v.substring(0, bar);
        s.ver = v.substring(bar + 1);
        s.known = true;
      } else {
        s.id = String("slot") + (p->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_MIN);   // USB で直に書かれたもの。最初の起動で begin() が名乗る
      }
    }
    slots.push_back(s);
  }
}
#endif

int slotByOff(uint32_t off) {
  for (size_t i = 0; i < slots.size(); i++)
    if (slots[i].off == off) return (int)i;
  return -1;
}

int actSlot(const String &id) {   // そのアプリが選んだとき起動する区画（台帳の O_<id>。無効なら一番新しい版）
  uint32_t want = ledger::getU(ledger::offKey(id).c_str(), ledger::kNone);
  int w = want == ledger::kNone ? -1 : slotByOff(want);
  if (w >= 0 && slots[w].valid && slots[w].id == id) return w;
  int best = -1;
  for (size_t i = 0; i < slots.size(); i++)
    if (slots[i].valid && slots[i].id == id && (best < 0 || ctl::cmpVer(slots[i].ver, slots[best].ver) > 0)) best = (int)i;
  return best;
}
void setAct(const String &id, uint32_t off) { ledger::putU(ledger::offKey(id).c_str(), off); }

String slotSha(int i) {
#if defined(M5OS)
  return slots[i].sha;
#else
  return ledger::get(ledger::shaKey(slots[i].off).c_str());
#endif
}

struct Row {
  String id, name;
  int act = -1, other = -1;   // 起動する区画・別の版の区画（slots の番号）
  String ver;                 // 入っている版（起動する区画）
  const ctl::App *cat = nullptr;
  const sdcat::App *sd = nullptr;   // マイクロ SD にあるもの（CoreS3）
  bool update = false, blocked = false;
  bool sdUpd = false;         // SD の版が、面に入っている版と違う（新しい）。起動のとき入れ替える
  updplan::Boot boot = updplan::Boot::None;   // 「起動」の道（updplan.h）
  updplan::Plan upd;                          // 「アップデート」でやること（updplan.h）
  String newVer;                              // 手元の区画より新しい版（目録か SD）。無ければ空
  bool newSd = false;                         // その新しい版は SD にある（false = 目録）
};
std::vector<Row> rows;

const ctl::App *findCat(const String &id) {
  for (auto &a : catalog)
    if (a.id == id) return &a;
  return nullptr;
}

String unknownName(uint32_t off) {
  char b[96];
  snprintf(b, sizeof(b), tx::kUnknownAppFmt, hex6(off).c_str());
  return b;
}
void buildRows() {
  rows.clear();
  auto add = [&](const String &id, const String &fallbackName) {
    for (auto &r : rows)
      if (r.id == id) return;
    Row r;
    r.id = id;
    r.cat = findCat(id);
    r.name = r.cat ? r.cat->name : fallbackName;
    r.act = actSlot(id);
    for (int i = 0; i < (int)slots.size(); i++)
      if (i != r.act && slots[i].valid && slots[i].id == id) r.other = i;
    if (r.act >= 0) r.ver = slots[r.act].ver;
    if (r.cat) {
      String newest = r.ver;
      for (auto &s : slots)
        if (s.valid && s.id == id && ctl::cmpVer(s.ver, newest) > 0) newest = s.ver;
      r.update = r.act < 0 || newest.isEmpty() || ctl::cmpVer(r.cat->version, newest) > 0;
      r.blocked = r.cat->minLauncher.length() && ctl::cmpVer(r.cat->minLauncher, LAUNCHER_VERSION) > 0;
    }
    rows.push_back(r);
  };
  for (size_t i = 0; i < slots.size(); i++)
    if (slots[i].valid) add(slots[i].id, slots[i].known ? slots[i].id : unknownName(slots[i].off));
  for (auto &a : catalog) add(a.id, a.name);
  for (auto &a : sdApps) add(String(a.id.c_str()), String(a.name.c_str()));
  for (auto &a : sdApps)
    for (auto &r : rows)
      if (r.id == a.id.c_str()) {
        r.sd = &a;
        if (!r.cat) r.name = a.name.c_str();
        if (r.act >= 0)
          r.sdUpd = sdcat::needsUpdate(true, slotSha(r.act).c_str(), r.ver.c_str(), a.sha256, a.version);
      }
  // 起動の道とアップデートの中身（最新だけを使う。updplan.h）
  for (auto &r : rows) {
    updplan::Input in;
    in.hasPart = r.act >= 0;
    if (in.hasPart) {
      in.partVer = r.ver.c_str();
      in.partSha = slotSha(r.act).c_str();
    }
    if (r.sd) { in.hasSd = true; in.sdVer = r.sd->version; in.sdSha = r.sd->sha256; }
    in.cardPresent = board::kHasSd && sdPresent;
    if (r.cat && !r.blocked && cfg.ready()) { in.hasCat = true; in.catVer = r.cat->version.c_str(); }
    r.boot = updplan::bootWay(in);
    r.upd = updplan::updatePlan(in);
    // 見出しに出す「新しい版」: 目録・SD のうち区画より新しい方（同じ版の作り直しは SD）
    bool sdNew = r.sd && (r.act < 0 || r.sdUpd);
    bool catNew = r.cat && (r.act < 0 || ctl::cmpVer(r.cat->version, r.ver) > 0);
    if (sdNew && (!catNew || ctl::cmpVer(String(r.sd->version.c_str()), r.cat->version) >= 0)) { r.newVer = r.sd->version.c_str(); r.newSd = true; }
    else if (catNew) { r.newVer = r.cat->version; r.newSd = false; }
#if defined(M5OS)
    // M5OS: SD の ELF はそのまま起動する（本体へ写さない）。同じ版なら SD（CoreS3 は SD が主）。アップデートは目録の ELF だけ
    if (r.sd && (r.act < 0 || ctl::cmpVer(String(r.sd->version.c_str()), r.ver) >= 0)) r.boot = updplan::Boot::FromSd;
    else r.boot = r.act >= 0 ? updplan::Boot::Partition : updplan::Boot::None;
    r.upd = updplan::Plan();
    String have = r.ver;
    if (r.sd && ctl::cmpVer(String(r.sd->version.c_str()), have) > 0) have = r.sd->version.c_str();
    if (r.cat && !r.blocked && cfg.ready() && r.cat->elfUrl.length() && (have.isEmpty() || ctl::cmpVer(r.cat->version, have) > 0)) r.upd.part = updplan::PartSrc::Catalog;
    r.update = r.upd.part == updplan::PartSrc::Catalog && (r.act >= 0 || r.sd);
#endif
  }
}
Row *findRow(const String &id) {
  for (auto &r : rows)
    if (r.id == id) return &r;
  return nullptr;
}
String nameOfId(const String &id) {
  if (const ctl::App *a = findCat(id)) return a->name;
  return id;
}

#if defined(M5OS)
// M5OS: 起動は「要求を残して再起動」。次の起動の最初に OS がアプリを読み込んで実行する（elfrun.h）
// 起動の前の台帳・環境の用意（置き場からも Net からも同じ）
void osPrepareLaunch(const String &id, appstore::Where w) {
  savesyncrun::waitIdle(3000);   // 同期が途中なら最大 3 秒待つ（書き戻しの途中は打ち切らない）。docs/savesync.md 4 章
  uint32_t key = osKey(id);
  setAct(id, key);
  ledger::noteBoot(key);
  ledger::touch(key);
  ledger::put("lastid", id);
  ledger::putU("lastwh", (uint32_t)w);
  envstore::publish(board::kHasSd ? "cores3" : "stopwatch", LAUNCHER_VERSION, board::kHasSd && sdPresent, cfg.ready(), id, cfg.url);
}
[[noreturn]] void osLaunch(const String &id, appstore::Where w) {
  osPrepareLaunch(id, w);
  Serial.printf("[os] launch %s from %s\n", id.c_str(), w == appstore::Where::Sd ? "sd" : "flash");
  Serial.flush();
  elfrun::request(id.c_str(), (uint8_t)w);
}
// 目録からその場で起動（置き場に書かずに URL から取る）。keep: 1=Wi-Fi をつないだまま渡す・0=切って渡す・-1=目録の net_keep か設定（既定は つないだまま）。
// 要求に不備があれば false（err に理由）。成功したら再起動して戻らない
constexpr uint32_t kNetKeepDefault = 1;
bool osLaunchNet(const ctl::App &a, int keep, String &err) {
  if (!cfg.ready()) { err = tx::kErrNetCfg; return false; }
  if (a.elfUrl.isEmpty() || a.elfBad || a.elfSize == 0 || !osplan::validSha256(a.elfSha256.c_str())) { err = tx::kErrNetBadElf; return false; }
  osplan::NetReq n;
  n.id = a.id.c_str();
  n.sha = a.elfSha256.c_str();
  n.size = (uint32_t)a.elfSize;
  n.url = ctl::elfUrl(cfg, a).c_str();
  n.name = a.name.c_str();
  n.version = a.version.c_str();
  n.color = a.color;
  n.stack = a.stack;
  n.keep = keep >= 0 ? keep : a.netKeep;   // 目録の印があればそれ。なければ -1（OS 側で設定の既定へ）
  std::string chk;
  uint8_t wh = 0;
  osplan::NetReq back;
  if (!osplan::decode(osplan::encodeNet(n), wh, chk, &back)) { err = tx::kErrNetBadElf; return false; }   // 往復で通らない要求は出さない（id・版が空など）
  appstore::Where pref = board::kHasSd && sdPresent ? appstore::Where::Sd : appstore::Where::Flash;   // 写しを書くなら、ここ（OS 側で空きを見る）
  osPrepareLaunch(a.id, pref);
  Serial.printf("[os] launch %s from net keep=%d\n", a.id.c_str(), n.keep);
  Serial.flush();
  elfrun::requestNet(n);
}
[[noreturn]] void bootSlot(int i) { osLaunch(slots[i].id, appstore::Where::Flash); }
#else
[[noreturn]] void bootSlot(int i) {
  if (slots[i].valid) setAct(slots[i].id, slots[i].off);
  ledger::noteBoot(slots[i].off);
  ledger::touch(slots[i].off);
  // 起動するアプリへ今の環境を渡す（cdenv）。自動起動・一覧から・前の版からの起動はすべてこの関数を通る
  envstore::publish(board::kHasSd ? "cores3" : "stopwatch", LAUNCHER_VERSION, board::kHasSd && sdPresent, cfg.ready(),
                    slots[i].valid ? slots[i].id : String(""), cfg.url);
  esp_ota_set_boot_partition(slots[i].part);   // その時点の表から決める（番号に依らない）
  esp_restart();
  for (;;) {}
}
#endif

#if defined(M5OS)
bool hasShim(int) { return true; }   // M5OS: 戻るのは OS の再起動（どのアプリも戻れる）
#else
bool hasShim(int i) {
  if (slots[i].shim < 0) slots[i].shim = scanShim(slots[i].part, slots[i].imgLen ? slots[i].imgLen : slots[i].size);
  return slots[i].shim == 1;
}
#endif
String confirmKey(uint32_t off) { char b[12]; snprintf(b, sizeof(b), "w%x", (unsigned)off); return b; }

// 起動操作の入口。CoreS3 で shim を持たないアプリは、戻れないことを確認してから起動する（1 回確認したら、その区画では聞かない）
void go(Screen s);
void sdBoot(const String &id, bool bootAfter = true);
bool syncLaunchPrompt(int slot);
void syncCheckIds(const std::vector<String> &ids);
void launchSlot(int i, bool prompt = true) {
  if (prompt && syncLaunchPrompt(i)) return;   // 素材の更新があるときは、起動の前に聞く（CoreS3）
  if (board::kWarnNoShim && !hasShim(i) && !ledger::has(confirmKey(slots[i].off).c_str())) {
    bootTarget = i;
    go(Screen::ConfirmBoot);
    return;
  }
  bootSlot(i);
}

void setNotice(const String &m, bool err = false) {
  notice = err ? "" : m;
  noticeErr = err ? m : "";
}

// ------------------------------------------------------------ 時刻
bool clockKnown() { return time(nullptr) > 1735689600; }   // 2025-01-01 以降

void restoreClockFromRtc() {
  setenv("TZ", "UTC0", 1);
  tzset();
  if (!M5.Rtc.isEnabled()) return;
  m5::rtc_datetime_t dt;
  if (!M5.Rtc.getDateTime(&dt) || dt.date.year < 2024) return;
  struct tm tmv = {};
  tmv.tm_year = dt.date.year - 1900;
  tmv.tm_mon = dt.date.month - 1;
  tmv.tm_mday = dt.date.date;
  tmv.tm_hour = dt.time.hours;
  tmv.tm_min = dt.time.minutes;
  tmv.tm_sec = dt.time.seconds;
  struct timeval tv = {mktime(&tmv), 0};
  settimeofday(&tv, nullptr);
}

void setClock(time_t epoch) {
  struct timeval tv = {epoch, 0};
  settimeofday(&tv, nullptr);
  if (M5.Rtc.isEnabled()) {
    struct tm tmv;
    gmtime_r(&epoch, &tmv);
    M5.Rtc.setDateTime(&tmv);   // RTC は UTC で持つ
  }
  ledger::putU("sn", (uint32_t)epoch);
}

void localTm(struct tm &out) {
  time_t t = time(nullptr) + (time_t)cfg.tzMin * 60;
  gmtime_r(&t, &out);
}

// Wi-Fi が入っている間に呼ぶ。SNTP で合わせる（失敗したら ControlDeck の now）。時差は ControlDeck の status から
bool syncTime(String &how) {
  if (WiFi.status() != WL_CONNECTED) return false;
  bool done = false;
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTime(0, 0, "ntp.nict.jp", "pool.ntp.org");
  for (int i = 0; i < 60 && !done; i++) {
    delay(100);
    done = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
  }
  if (done) {
    setClock(time(nullptr));
    how = "SNTP";
  }
  uint32_t now = 0;
  int tz = cfg.tzMin;
  String err;
  if (cfg.url.length() && cfg.key.length() && ctl::fetchTime(cfg, now, tz, err)) {
    if (tz != cfg.tzMin) {
      cfg.tzMin = tz;
      store::saveTz(tz);
    }
    if (!done && now > 1735689600) {
      setClock(now);
      done = true;
      how = "ControlDeck";
    }
  }
  return done;
}

// ------------------------------------------------------------ 描く（絵の中身は draw.h。ここは機器の状態を集めて渡すだけ）
// 描く間だけ CPU を 240MHz に上げ、終わったら 80MHz に戻す（2026-12-08 司令塔の判断。止まっている間は 80MHz のまま＝電池）。
// 上げるのは描画の入口（render ほか）。戻すのは loop() の先頭（滑りの途中は戻さない）と、長い処理に入る前の showProgress の終わり
bool cpuBoosted = false;
void cpuFast() {
  if (!cpuBoosted) { setCpuFrequencyMhz(240); cpuBoosted = true; }
}
bool cpuHold = false;   // 素材の取り込み中は 240MHz のまま（Wi-Fi の速さのため）
void cpuSlow() {
  if (cpuBoosted && !cpuHold) { setCpuFrequencyMhz(80); cpuBoosted = false; }
}
// 帯ごとに描く方式（CoreS3）。画面のスプライトを PSRAM に置くと、書くだけで遅い（2026-12-08 実測: 320×240 の塗りつぶしだけで 37ms。
// 56px のアイコン 1 つを写すのに 5ms）。内蔵 RAM に全画面（150KB）は置けないので、内蔵 RAM の帯（320×80・51KB）を 1 本だけ持ち、
// 画面を上から帯ごとに「同じ描画をもう一度走らせて → 送る」。cv は全画面の大きさのまま、切り抜きを帯に合わせ、メモリの先頭を帯の分だけずらす
// （帯の外へは切り抜きで書かれない）。一部だけ直すときも、その範囲を含む帯だけ同じように描いて送る（前の絵は持っていない）。
// strip が無い（StopWatch・確保できなかった）ときは、PSRAM の全画面のスプライトに描く従来の方式
uint8_t *strip = nullptr;
constexpr int kStripRows = 80;
void bindStrip(int y0, int rows) {
  cv.setBuffer(strip - (ptrdiff_t)y0 * B.w * 2, B.w, B.h, 16);
  cv.setClipRect(0, y0, B.w, rows);
}
// 画面への転送は SD と同じ SPI バスを使う。SD を触る区間と直列にする（sdlock.h）
void pushScreen() {   // 全画面のスプライトのときだけ使う
  sdlock::Guard g;
  cv.pushSprite(0, 0);
}
// 画面の一部（帯）だけを送る。送る量が 1 コマの時間を決めるので、変わった所だけにする
// （StopWatch のパネルは偶数の位置・幅でしか受け取らない。偶数へ広げる。M5GFX のフレームバッファも偶数へ広げて送る）
void pushRect(int x, int y, int w, int h) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (B.round) {
    x &= ~1; y &= ~1;
    w = (w + 2) & ~1; h = (h + 2) & ~1;
  }
  if (x + w > B.w) w = B.w - x;
  if (y + h > B.h) h = B.h - y;
  if (w <= 0 || h <= 0) return;
  sdlock::Guard g;
  M5.Display.setClipRect(x, y, w, h);
  cv.pushSprite(0, 0);
  M5.Display.clearClipRect();
}
// 帯ごとに描く方式: 範囲 (x, y, w, h) を含む帯を、fn（画面を全部描く関数）で描いて送る。push = false なら描くだけ（計測用）
template <typename F>
void paint(int x, int y, int w, int h, F fn, bool push = true) {
  if (x < 0) { w += x; x = 0; }
  if (y < 0) { h += y; y = 0; }
  if (x + w > B.w) w = B.w - x;
  if (y + h > B.h) h = B.h - y;
  for (int ys = y; ys < y + h; ys += kStripRows) {
    int rows = min(kStripRows, y + h - ys);
    bindStrip(ys, rows);
    draw::shown() = draw::kShownNone;   // 前の絵は無い。必ず全部描かせる
    fn();
    if (push) pushRect(x, ys, w, rows);
  }
}
std::string S(const String &s) { return std::string(s.c_str()); }
String tf(const char *fmt, ...) {   // 文言の表（strings.h）の %s・%d を埋める
  char b[256];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(b, sizeof(b), fmt, ap);
  va_end(ap);
  return String(b);
}

String fmtDur(uint32_t sec) {   // 「約 N 分」「約 H 時間 M 分」の数の部分（文は strings.h）
  if (sec < 60) return tx::kDurLess;
  uint32_t m = (sec + 30) / 60;
  if (m < 60) return tf(tx::kDurMinFmt, (int)m);
  return tf(tx::kDurHourFmt, (int)(m / 60), (int)(m % 60));
}

// 決定の手応え（StopWatch）。短く 1 回。待たせる処理（Wi-Fi・再起動）の前に必ず止めて戻る
void hapticTick() {
  if (!board::kHasHaptic) return;
  static int8_t can = -1;
  if (can < 0) can = (M5.Power.getPowerOutputCaps() & m5::Power_Class::cap_set_vibration) ? 1 : 0;
  if (!can) return;
  M5.Power.setVibration(140);
  delay(18);
  M5.Power.setVibration(0);
}

draw::Status status() {
  draw::Status st;
  struct tm t;
  localTm(t);
  st.timeKnown = clockKnown();
  st.hh = t.tm_hour;
  st.mm = t.tm_min;
  st.date = S(tf(tx::kDateFmt, t.tm_mon + 1, t.tm_mday, tx::kWeekdays[t.tm_wday % 7]));
  // 電池は I2C で読む。動きの途中のコマごとに読まない（2 秒は前の値を使う）
  static uint32_t readAt = 0;
  static int pct = 0;
  static bool chg = false;
  if (!readAt || millis() - readAt > 2000) { pct = batteryPct(); chg = charging(); readAt = millis() | 1; }
  st.battery = pct;
  st.charging = chg;
  st.noticeErr = noticeErr.length() > 0;
  st.notice = S(st.noticeErr ? noticeErr : notice);
  if (failedBoot) st.warn = S(failedReason);
#if defined(BOARD_CORES3)
  st.pressedBtn = reader.barOn ? reader.pressedBtn : -1;
#endif
  return st;
}

const draw::Caps kCaps = {board::kHasButtons, board::kHasBar, board::kHasPinnedRow};
bool reader_barOn() {
#if defined(BOARD_CORES3)
  return reader.barOn;
#else
  return false;
#endif
}

bool fullNext = false;   // 次の描画は必ず全部（知らせを消した直後など、部分だけでは古い表示が残るとき）
void pushDirty(const draw::Dirty &d) {
  if (d.full) { pushScreen(); return; }
  for (int i = 0; i < d.n; i++) pushRect(d.r[i].x, d.r[i].y, d.r[i].w, d.r[i].h);
}
void composeCore() {   // 今の画面を全部描く
  draw::Status st = status();
  switch (view.kind) {
    case draw::Kind::Clock: curCells = draw::clock(cv, B, kCaps, view, nav, st); break;
    case draw::Kind::Home:
      if (B.round) homeIcons = draw::homeCarousel(cv, B, view, home, st);
      else homeCells = draw::homeGrid(cv, B, view, home, st);
      break;
    default: curCells = draw::list(cv, B, kCaps, view, nav, st); break;
  }
}
void compose() {   // 描くだけ（転送はしない。計測用）
  fullNext = false;
  if (strip) { paint(0, 0, B.w, B.h, composeCore, false); return; }
  draw::shown() = draw::kShownNone;   // ホームも必ず全部描く
  composeCore();
}
void render() {   // 全部描いて送る
  cpuFast();
  fullNext = false;
  if (strip) { paint(0, 0, B.w, B.h, composeCore); return; }
  draw::shown() = draw::kShownNone;
  composeCore();
  pushScreen();
}
// ホームの一部だけを描いて送る（parts は draw::Part の組）。滑りの途中・分の変わり目・押した手応えに使う
void renderHome(unsigned parts, int onlyItem = -1) {
  if (view.kind != draw::Kind::Home || fullNext || draw::shown() != (B.round ? draw::kShownCarousel : draw::kShownGrid)) { render(); return; }
  cpuFast();
  if (strip) {   // 帯ごとに描く方式: 変わる範囲だけ、全部描く関数で描き直す
    if (B.round) { render(); return; }
    if (onlyItem >= 0) {
      ui::Rect r = {0, 0, 0, 0};
      for (auto &c : homeCells)
        if (c.item == onlyItem) r = c.r;
      if (r.w > 0) paint(r.x, r.y, r.w, r.h, composeCore);
    } else if (parts == draw::kTop) {
      paint(0, 0, B.w, ui::kGridTop, composeCore);
    } else {
      render();
    }
    return;
  }
  draw::Status st = status();
  if (B.round) {
    homeIcons = draw::homeCarousel(cv, B, view, home, st, parts);
    if (parts & draw::kTop) pushRect(0, 0, B.w, draw::kCarTopH);
    if ((parts & draw::kIcons) && (parts & draw::kLabel)) pushRect(0, draw::kCarIconsY0, B.w, draw::kCarLabelY1 - draw::kCarIconsY0);
    else if (parts & draw::kIcons) pushRect(0, draw::kCarIconsY0, B.w, draw::kCarIconsY1 - draw::kCarIconsY0);
    else if (parts & draw::kLabel) pushRect(0, draw::kCarLabelY0, B.w, draw::kCarLabelY1 - draw::kCarLabelY0);
    if (parts & draw::kLegend) pushRect(0, draw::kCarLegendY0, B.w, draw::kCarLegendY1 - draw::kCarLegendY0);
    return;
  }
  homeCells = draw::homeGrid(cv, B, view, home, st, parts, onlyItem);
  if (onlyItem >= 0) {
    for (auto &c : homeCells)
      if (c.item == onlyItem) pushRect(c.r.x, c.r.y, c.r.w, c.r.h);
  } else if (parts == draw::kTop) {
    pushRect(0, 0, B.w, ui::kGridTop);
  } else {
    pushScreen();
  }
}
// 一覧・時計で選択が動いただけのとき: 変わった 2 行だけ描いて送る。一覧が送られた（top が動いた）ときは全部描く
void renderMove(int oldFocus, int oldTop) {
  bool listShown = draw::shown() == draw::kShownList || draw::shown() == draw::kShownClock;
  if (view.kind == draw::Kind::Home || nav.top != oldTop || curCells.empty() || fullNext || !listShown) { render(); return; }
  if (nav.focus == oldFocus) return;
  cpuFast();
  int y0 = B.h, y1 = 0;
  if (strip) {
    for (auto &c : curCells)
      if (c.item == oldFocus || c.item == nav.focus) { y0 = min(y0, c.r.y); y1 = max(y1, c.r.y + c.r.h); }
    if (y1 > y0) paint(0, y0, B.w, y1 - y0, composeCore);
    else render();
    return;
  }
  draw::rowsOnly(cv, B, view, curCells, nav.focus, oldFocus, nav.focus, y0, y1);
  if (y1 > y0) pushRect(0, y0, B.w, y1 - y0);
  else render();
}
// 下の帯（CoreS3）の押し色だけを描き直す
void renderBar() {
  if (draw::shown() != draw::kShownList || !reader_barOn() || fullNext || B.barH <= 0) { render(); return; }
  cpuFast();
  if (strip) { paint(0, B.h - B.barH, B.w, B.barH, composeCore); return; }
  cv.fillRect(0, B.h - B.barH, B.w, B.barH, draw::kBg);
  draw::bar(cv, B, status());
  pushRect(0, B.h - B.barH, B.w, B.barH);
}

// 長い処理の途中経過（描画だけ。入力は受けない）
void showProgress(const String &title, const String &line, float frac = -1, const String &hint = "") {
  cpuFast();
  if (strip) {   // 帯ごとに描く方式: 同じ題・同じ行で割合だけ進んだときは、棒と数字の範囲だけ
    static String lastTitle, lastLine;
    static float last = -1;
    bool same = !B.round && draw::shown() == draw::kShownProgress && lastTitle == title && lastLine == line && frac >= 0 && last >= 0 && frac >= last;
    lastTitle = title; lastLine = line; last = frac;
    auto fn = [&] { draw::progress(cv, B, S(title), S(line), frac, S(hint)); };
    if (same) paint(0, 128, B.w, 68, fn);
    else paint(0, 0, B.w, B.h, fn);
  } else {
    pushDirty(draw::progress(cv, B, S(title), S(line), frac, S(hint)));
  }
  cpuSlow();   // この後は長い処理（Wi-Fi・書き込み）。80MHz で進める
}
bool progressCancelHint = false;   // true の間は進み具合の画面に「ボタンかタッチで中止」を出す（M5OS の ELF の取得）
void progressCb(float f) {
  static int lastPct = -1;
  int pct = (int)(f * 100);
  if (pct == lastPct || (pct % 2)) return;   // 2% ごとに描く
  lastPct = pct;
  showProgress(tx::kPgInstall, tx::kPgKeepPower, f, progressCancelHint ? String(tx::kPgDlCancel) : String(""));
}

// ------------------------------------------------------------ 画面の中身
// 前回の起動に失敗したアプリか
bool failedHere(const Row &r) {
  int ls = slotByOff(ledger::lastOff());
  return failedBoot && ls >= 0 && slots[ls].id == r.id;
}
// ホームの状態の 1 行
String stateText(const Row &r, uint16_t &col) {
  if (failedHere(r)) { col = C_ERR; return tx::kStFailed; }
  if (r.blocked) { col = C_ERR; return tx::kStBlocked; }
  if (r.act < 0 && r.sd) { col = C_ACCENT; return tf(tx::kStSdOnlyFmt, r.sd->version.c_str()); }
  if (r.sdUpd) { col = C_WARN; return tf(tx::kStSdUpdateFmt, r.sd->version.c_str()); }
  if (r.act < 0) { col = C_DIM; return r.cat ? tf(tx::kStNotInstalledFmt, r.cat->version.c_str()) : String(tx::kStNotInstalled); }
  if (r.update) { col = C_WARN; return tf(tx::kStUpdateFmt, r.cat->version.c_str()); }
  col = C_OK;
  return tf(r.sd ? tx::kStInstalledSdFmt : tx::kStInstalledFmt, r.ver.c_str());
}
// 素材の更新ありの印（台帳 sa_<id> の値 = 目録の合計バイト）。ホームの描画が NVS を読まないよう、1 度読んだら RAM に持つ
#if defined(BOARD_CORES3)
std::map<String, uint64_t> syncAvailCache;
uint64_t syncAvailOf(const String &id) {
  auto it = syncAvailCache.find(id);
  if (it != syncAvailCache.end()) return it->second;
  uint64_t v = sdsyncrun::availBytes(id);
  syncAvailCache[id] = v;
  return v;
}
void syncAvailSet(const String &id, uint64_t bytes) {
  syncAvailCache[id] = bytes;
  sdsyncrun::setAvail(id, bytes);
}
#else
uint64_t syncAvailOf(const String &) { return 0; }
#endif
// アプリ 1 つのアイコン（絵は SD の app.json → 目録 の順。無ければ色と頭文字）
draw::Tile tileOf(const Row &r) {
  draw::Tile t;
  t.id = S(r.id);
  t.name = S(r.name);
  t.status = S(stateText(r, t.statusCol));
  if (r.sd && !r.sd->icon.empty()) t.img = r.sd->icon.data();
  else if (r.cat && !r.cat->icon.empty()) t.img = r.cat->icon.data();
  std::string color = r.sd && !r.sd->color.empty() ? r.sd->color : (r.cat ? r.cat->color : std::string());
  t.hasColor = icon::parseColor(color, t.color);
  int ls = slotByOff(ledger::lastOff());
  bool failed = failedHere(r);
  if (failed || r.blocked) t.badges |= icon::kAlert;
  if (r.act >= 0 && (r.update || r.sdUpd)) t.badges |= icon::kUpdate;
  if (r.act < 0) t.badges |= icon::kNotInstalled;
  if (r.sd) t.badges |= icon::kSd;
  if (board::kHasSd && syncAvailOf(r.id) > 0) t.badges |= icon::kSync;
  if (r.act >= 0 && !failed && ls >= 0 && slots[ls].id == r.id) t.badges |= icon::kLast;
  return t;
}

touchcal::Result tcRes;   // 補正の結果（TouchCalResult の画面が出す・保存する）

Item mk(const String &l1, int id, uint16_t col = C_BTN, bool en = true, const String &l2 = "", uint16_t l2col = C_DIM) {
  Item i;
  i.l1 = S(l1); i.l2 = S(l2); i.id = id; i.col = col; i.en = en; i.l2col = l2col;
  return i;
}
Item mkInfo(const String &l1, const String &l2, uint16_t l2col = C_DIM) {   // 読むだけの行
  Item i = mk(l1, C_INFO, draw::kCard, true, l2, l2col);
  i.info = true;
  return i;
}

// 空きの計算用（valid だけ見る。台帳・SD は見ない）
std::vector<instplan::Slot> planSlotsBare() {
  std::vector<instplan::Slot> v;
  for (auto &s : slots) {
    instplan::Slot p;
    p.off = s.off;
    p.valid = s.valid;
    v.push_back(p);
  }
  return v;
}
uint32_t freeTotal = 0, freeLargest = 0;
#if defined(M5OS)
void refreshFree() {
  appstore::Where w = board::kHasSd && sdPresent ? appstore::Where::Sd : appstore::Where::Flash;
  uint64_t f = appstore::freeBytes(w);
  freeTotal = freeLargest = (uint32_t)min<uint64_t>(f, 0xFFFFFFFFu);
}
#else
void refreshFree() {
  ptable::Layout l;
  freeTotal = freeLargest = 0;
  if (readLayout(l)) {   // 中身の無い面は空きとして数える（入れるときに再利用する）
    ptable::Layout e = instplan::reclaimEmpty(l, planSlotsBare(), -1);
    freeTotal = ptable::totalFree(e);
    freeLargest = ptable::largestFree(e);
  }
}
#endif

View buildView() {
  View v;
  switch (screen) {
    case Screen::Clock:
      v.kind = draw::Kind::Clock;
      v.firstSlot = 2;
      v.items.push_back(mk(tx::kApps, B_TO_APPS, C_GO));
      v.pin = mk(tx::kMenu, M_OPEN);
      v.hintBack = "";   // 最初の画面。戻る先は無い
      break;
    case Screen::Home: {
      buildRows();
      v.kind = draw::Kind::Home;
      for (auto &r : rows) v.tiles.push_back(tileOf(r));
      draw::Tile m;
      m.id = "menu";
      m.name = tx::kMenu;
      m.status = tx::kStMenu;
      m.menu = true;
      if (selfNewer()) { m.status = S(tf(tx::kStMenuSelfFmt, selfOffer.version.c_str())); m.badges |= icon::kUpdate; }
      v.tiles.push_back(m);
      v.hintSelect = tx::kHintOpen;
      v.hintBack = tx::kHintClock;
      if (rows.empty()) v.info[0] = cfg.ready() ? tx::kHomeEmptyReady : tx::kHomeEmptySetup;
      v.footer = S(tf(tx::kFreeFmt, fmtMB(freeTotal).c_str()));
      break;
    }
    case Screen::Detail: {
      buildRows();
      Row *r = findRow(detailId);
      if (!r) { screen = Screen::Home; return buildView(); }
      v.title = S(r->name);
      v.hasTile = true;
      v.tile = tileOf(*r);
      if (r->act >= 0) {
        const Slot &s = slots[r->act];
        v.info[0] = S(SMALL ? tf(tx::kDtInstalledShortFmt, r->ver.c_str(), fmtMB(s.imgLen).c_str())
                            : tf(tx::kDtInstalledFmt, r->ver.c_str(), fmtMB(s.imgLen).c_str(), fmtMB(s.size).c_str()));
        v.infoCol[0] = C_FG;
      } else {
        v.info[0] = tx::kDtNotInstalled;
      }
      // 見出しの 2 行目: 区画より新しい版（目録か SD）があればそれ。無ければ最新（目録が未取得ならそう添える）
      if (r->newVer.length()) {
        v.info[1] = S(tf(SMALL ? tx::kDtNewerShortFmt : tx::kDtNewerFmt, r->newVer.c_str(), r->newSd ? tx::kDtSrcSd : tx::kDtSrcCat));
        v.infoCol[1] = C_WARN;
      } else {
        v.info[1] = (r->cat || catalogLoaded) ? tx::kDtLatest : tx::kDtLatestNoCat;
        v.infoCol[1] = C_DIM;
      }
      // 起動は 1 つ: 手元にある最新（区画と SD の写しの新しい方）で起動する。通信しない（updplan.h）
      String bootL2;
      uint16_t bootCol = C_DIM;
      if (board::kWarnNoShim && r->act >= 0) {
        bool sh = hasShim(r->act);
        bootL2 = sh ? tx::kBootReturns : tx::kBootNoReturn;
        bootCol = sh ? C_DIM : C_WARN;
      }
      if (r->sd && r->sd->description.length() && bootL2.isEmpty()) { bootL2 = r->sd->description.c_str(); }
      if (r->boot == updplan::Boot::FromSd) { bootL2 = r->act >= 0 ? tx::kBootSdUpdate : tx::kBootFromSd; bootCol = C_WARN; }
#if defined(M5OS)
      if (r->boot == updplan::Boot::None && r->cat && r->act < 0 && !r->sd) {   // 置き場に無い目録のアプリ: インストールせずに、取ってそのまま動かす
        bool canNet = cfg.ready() && !r->cat->elfBad && r->cat->elfUrl.length() && r->cat->elfSize > 0;
        v.items.push_back(mk(tx::kNetBoot, B_NETBOOT, C_GO, canNet, canNet ? String(tx::kNetBootSub) : String(tx::kWhyNotReady), C_DIM));
      } else
#endif
      v.items.push_back(mk(tx::kBoot, B_BOOT, C_GO, r->boot != updplan::Boot::None, bootL2, bootCol));
      // アップデートは 1 つ: 古い物だけを新しくする（区画・SD の写し・素材）。何も古くなければ押せない
      uint64_t av = board::kHasSd ? syncAvailOf(r->id) : 0;
      bool syncOnly = !r->upd.any() && av > 0 && cfg.ready();
      bool canUpd = r->upd.any() || syncOnly;
      String updSub;
      if (r->upd.part == updplan::PartSrc::Catalog) updSub = tf(r->upd.writeSd ? tx::kUpdSubCatSdFmt : tx::kUpdSubCatFmt, r->newVer.c_str());
      else if (r->upd.part == updplan::PartSrc::Sd) updSub = tf(tx::kUpdSubSdFmt, r->sd->version.c_str());
      else if (r->upd.writeSd) updSub = tx::kUpdSubWriteSd;
      else if (syncOnly) updSub = tf(tx::kSyncAvailFmt, fmtSize(av).c_str());
      String why;
      if (!canUpd) {
        if (r->cat && r->blocked) why = tx::kWhyBlocked;
        else if (r->cat && r->update && !cfg.ready()) why = tx::kWhyNotReady;
        else if (!r->cat && r->act < 0 && !r->sd) why = catalogLoaded ? tx::kWhyNoCatalog : tx::kDtCatalogNotRead;
        else why = tx::kWhyLatest;
      }
      v.items.push_back(mk(r->act >= 0 ? tx::kUpdate : tx::kInstall, B_INSTALL, C_BTN, canUpd, canUpd ? updSub : why, canUpd ? C_WARN : C_DIM));
      if (board::kHasSd) {   // 素材（SD）の更新。手で行う入口（インストール・起動のときも自動で聞く）
        v.items.push_back(mk(tx::kSyncItem, B_SYNC, C_BTN, cfg.ready(), !cfg.ready() ? String(tx::kWhyNotReady) : (av ? tf(tx::kSyncAvailFmt, fmtSize(av).c_str()) : String(tx::kSyncItemSub)),
                             av ? C_WARN : C_DIM));
      }
      v.items.push_back(mk(tx::kDelete, B_DEL, C_BTN, r->act >= 0 || r->other >= 0));
      v.pin = mk(tx::kBack, B_BACK);
      break;
    }
    case Screen::ConfirmSync: {
      v.firstSlot = 1;
      v.initFocus = 0;
      uint32_t eta = sdsync::estimateSec(sy.mode == SyncMode::Manual ? sy.w.files : sy.files, sy.mode == SyncMode::Manual ? sy.w.bytes : sy.dataBytes);
      String etaL = tf(tx::kSyncEtaFmt, fmtDur(eta).c_str());
      if (sy.mode == SyncMode::Manual) {
        v.title = tx::kSyncTitle;
        v.body = {S(sy.name), S(tf(tx::kSyncBodyFmt, (int)sy.w.files, fmtSize(sy.w.bytes).c_str())), S(etaL)};
        v.items.push_back(mk(tx::kCancel, B_BACK));
        v.items.push_back(mk(tx::kSyncGo, C_SYNCGO, C_GO));
      } else if (sy.mode == SyncMode::Install) {
        v.title = tx::kSyncInstTitle;
        v.body = {S(sy.name), S(tf(tx::kSyncInstBodyFmt, fmtSize(sy.appSize).c_str(), fmtSize(sy.dataBytes).c_str())), S(etaL)};
        v.items.push_back(mk(tx::kCancel, B_BACK));
        v.items.push_back(mk(tx::kSyncInstGo, C_SYNCGO, C_GO));
      } else {
        v.title = tx::kSyncLaunchTitle;
        v.titleCol = C_WARN;
        v.body = {S(sy.name), S(tf(tx::kSyncLaunchBodyFmt, fmtSize(sy.dataBytes).c_str())), S(etaL)};
        v.items.push_back(mk(tx::kSyncLaunchGo, C_SYNCGO, C_GO));
        v.items.push_back(mk(tx::kSyncLaunchSkip, C_SYNCSKIP, C_BTN));
        v.pin = mk(tx::kBack, B_BACK);
      }
      if (sy.mode != SyncMode::Launch) v.pin = mk(tx::kCancel, B_BACK);
      break;
    }
    case Screen::Confirm: {
      Row *r = findRow(detailId);
      v.title = tx::kDelTitle;
      v.titleCol = C_ERR;
      v.firstSlot = 1;
      v.body = {r ? S(r->name) : S(detailId), tx::kDelBody1, tx::kDelBody2};
      v.items.push_back(mk(tx::kDelDo, C_DELDO, C_DANGER));
      v.pin = mk(tx::kCancel, B_BACK);
      v.initFocus = -1;   // 危ない操作は「キャンセル」から始める
      if (!board::kHasPinnedRow) { v.items.insert(v.items.begin(), v.pin); v.initFocus = 0; }   // 戻る行が無いので「キャンセル」を先頭の行にする
      break;
    }
    case Screen::ConfirmBoot: {
      v.title = tx::kNoReturnTitle;
      v.titleCol = C_WARN;
      v.firstSlot = 1;
      String nm = bootTarget >= 0 && bootTarget < (int)slots.size() ? nameOfId(slots[bootTarget].id) : String("");
      v.body = {S(nm), tx::kNoReturnBody1, tx::kNoReturnBody2};
      v.items.push_back(mk(tx::kCancel, B_BACK));
      v.items.push_back(mk(tx::kNoReturnGo, C_BOOTGO, C_DANGER));
      v.initFocus = 0;
      break;
    }
    case Screen::ConfirmSelf:
      v.title = tx::kSelfTitle;
      v.titleCol = C_WARN;
      v.firstSlot = 1;
      v.body = {S(tf(tx::kSelfFromToFmt, LAUNCHER_VERSION, selfOffer.version.c_str())), tx::kSelfBody1, tx::kSelfBody2};
      v.items.push_back(mk(tx::kCancel, B_BACK));
      v.items.push_back(mk(tx::kSelfGo, C_SELFGO, C_GO));
      v.initFocus = 0;   // 「キャンセル」から始める
      break;
    case Screen::Menu:
      v.title = tx::kMenu;
      v.items.push_back(mk(tx::kMenuSetup, M_SETUP));
      v.items.push_back(mk(tx::kMenuRefresh, M_REFRESH, C_BTN, cfg.ready()));
      v.items.push_back(mk(tx::kMenuTime, M_TIME, C_BTN, cfg.wifiSet()));
      v.items.push_back(mk(cfg.autoStart ? tx::kMenuAutoOn : tx::kMenuAutoOff, M_AUTO));
#if defined(M5OS)
      v.items.push_back(mk(ledger::getU("netcache", 1) ? tx::kMenuNetCacheOn : tx::kMenuNetCacheOff, M_NETCACHE));
#endif
      if (board::kHasSd) v.items.push_back(mk(tx::kMenuSdScan, M_SDSCAN));
      v.items.push_back(mk(tx::kMenuSelf, M_SELF, C_BTN, cfg.ready(),
                           !cfg.ready() ? String(tx::kWhyNotReady)
                                        : (selfNewer() ? tf(tx::kSelfAvailFmt, selfOffer.version.c_str())
                                                       : (selfKnown >= 0 ? tf(tx::kSelfLatestFmt, LAUNCHER_VERSION) : String(tx::kSelfCheck))),
                           selfNewer() ? C_WARN : C_DIM));
      v.items.push_back(mk(tx::kMenuTouch, M_TOUCH, C_BTN, true, touchstore::current().set ? tx::kMenuTouchOn : tx::kMenuTouchOff));
      v.items.push_back(mk(tx::kMenuDiag, M_DIAG));
      v.pin = mk(tx::kBack, B_BACK);
      break;
    case Screen::Diag: {
      v.title = tx::kDiagTitle;
      uint32_t t = ledger::getU("try"), ok = ledger::getU("ok");
      v.items.push_back(mk(tx::kDiagSend, M_SENDDIAG, C_BTN, cfg.ready(), cfg.ready() ? tx::kDiagSendTo : tx::kWhyNotReady));
      v.items.push_back(mkInfo(tf(tx::kDiagLauncherFmt, LAUNCHER_VERSION), String(resetName(esp_reset_reason())) + "  heap " + ESP.getFreeHeap() + " psram " + ESP.getFreePsram()));
      v.items.push_back(mkInfo(tf(tx::kDiagBatteryFmt, batteryPct(), charging() ? (String(" ") + tx::kCharging).c_str() : ""), String(M5.Power.getBatteryVoltage()) + "mV"));
      v.items.push_back(mkInfo(tx::kDiagBoots, tf(tx::kDiagBootsFmt, (unsigned)t, (unsigned)ok, t != ok ? "  !" : ""), t != ok ? C_WARN : C_DIM));
      v.items.push_back(mkInfo(tx::kDiagLink, tf(tx::kDiagLinkFmt, cfg.wifiSet() ? cfg.ssid.c_str() : tx::kUnset, cfg.key.length() ? tx::kPaired : tx::kUnpaired)));
      if (board::kHasSd) v.items.push_back(mkInfo(tx::kDiagSd, sdApps.empty() ? String(tx::kDiagSdNone) : tf(tx::kDiagSdFmt, (int)sdApps.size())));
      v.items.push_back(mkInfo(tx::kDiagFree, tf(tx::kDiagFreeFmt, fmtMB(freeTotal).c_str(), fmtMB(freeLargest).c_str())));
      for (size_t i = 0; i < slots.size(); i++)
        v.items.push_back(mkInfo(String("ota_") + i + " " + (slots[i].valid ? slots[i].id + " " + slots[i].ver : String(tx::kDiagSlotEmpty)),
                                 hex6(slots[i].off) + "  " + fmtMB(slots[i].imgLen) + " / " + fmtMB(slots[i].size)));
      v.pin = mk(tx::kBack, B_BACK);
      break;
    }
    case Screen::Setup:
      // 設定は機器では入れない。ControlDeck が USB シリアルの prov で書く（2026-12-06 利用者: キャプティブの設定ページ・Wi-Fi 転送・USB ストレージを廃止）
      v.title = tx::kSetupTitle;
      v.items.push_back(mkInfo(tx::kSetupHow, tx::kSetupHowSub, C_ACCENT));
      v.items.push_back(mkInfo(tx::kSetupWifi, cfg.wifiSet() ? cfg.ssid : String(tx::kUnset), cfg.wifiSet() ? C_DIM : C_WARN));
      v.items.push_back(mkInfo(tx::kSetupWifi2, cfg.ssid2.length() ? cfg.ssid2 : String(tx::kNone), C_DIM));
      v.items.push_back(mkInfo(tx::kSetupUrl, cfg.url.length() ? cfg.url : String(tx::kUnset), cfg.url.length() ? C_DIM : C_WARN));
      v.items.push_back(mkInfo(tx::kSetupPair, cfg.key.length() ? tf(tx::kSetupPairedFmt, cfg.name.c_str()) : String(tx::kUnpaired), cfg.key.length() ? C_DIM : C_WARN));
      v.pin = mk(tx::kBack, B_BACK);
      v.initFocus = board::kHasPinnedRow ? -1 : 0;
      break;
    case Screen::TouchCal:
      v.title = tx::kTcTitle;
      v.items.push_back(mkInfo(tx::kTcHow, tx::kTcHowSub, C_ACCENT));
      v.items.push_back(mk(tx::kTcStart, C_TCSTART, C_GO, true, touchstore::current().set ? tx::kTcNowOn : tx::kTcNowOff));
      v.items.push_back(mk(tx::kTcReset, C_TCRESET, C_BTN, touchstore::current().set, tx::kTcResetSub));
      v.pin = mk(tx::kBack, B_BACK);
      v.initFocus = 1;
      break;
    case Screen::TouchCalResult:
      if (tcRes.why == touchcal::Why::Ok) {
        v.title = tx::kTcResultTitle;
        v.titleCol = C_OK;
        v.firstSlot = 2;
        v.body = {S(tf(tx::kTcBeforeFmt, tcRes.errBefore)), S(tf(tx::kTcAfterFmt, tcRes.errAfter))};
        v.items.push_back(mk(tx::kTcSave, C_TCSAVE, C_GO));
        v.items.push_back(mk(tx::kTcAgain, C_TCSTART));
      } else {
        v.title = tx::kTcFailTitle;
        v.titleCol = C_ERR;
        v.firstSlot = 2;
        v.body = {tcRes.why == touchcal::Why::TooFar ? tx::kTcFailFar
                  : tcRes.why == touchcal::Why::BadScale ? tx::kTcFailScale
                  : tcRes.why == touchcal::Why::BadShift ? tx::kTcFailShift : tx::kTcFailDegenerate};
        v.items.push_back(mk(tx::kTcAgain, C_TCSTART, C_GO));
      }
      v.pin = mk(tx::kTcQuit, B_BACK);
      break;
    case Screen::Result:
      v.title = S(resultTitle);
      v.titleCol = resultOk ? C_OK : C_ERR;
      v.firstSlot = 2;   // 本文を広く取る（行は 1 つ）
      v.body = resultBody;
      if (resultOk && pendingBoot >= 0) {
        v.items.push_back(mk(tx::kBootNow, R_BOOT, C_GO));
        v.pin = mk(tx::kLater, B_BACK);
      } else {
        v.pin = mk(tx::kBack, B_BACK);
        v.initFocus = -1;
      }
      break;
  }
  if (!board::kHasPinnedRow && v.kind != draw::Kind::Home) {   // 固定の「戻る」の行は無い（帯の戻る）。一覧が空なら戻る行を 1 つだけ置く
    if (v.items.empty() && v.kind != draw::Kind::Clock) v.items.push_back(v.pin);
    v.pinned = false;
  }
  return v;
}

std::vector<bool> enabledVec() {
  std::vector<bool> e;
  for (auto &i : view.items) e.push_back(i.en);
  return e;
}

void redraw() {
  view = buildView();
  nav.setup((int)view.items.size(), view.pinned, B.slots - view.firstSlot);
  if (navReset) {
    navReset = false;
    nav.top = 0;
    nav.focus = view.initFocus < 0 ? (int)view.items.size() : view.initFocus;
    nav.clamp();
    if (nav.focus < (int)view.items.size() && !view.items[nav.focus].en) nav.move(+1, enabledVec());
  }
  if (view.kind == draw::Kind::Home) {   // ホームの選択は覚えておく（詳細から戻ったとき同じアプリにいる）
    int n = (int)view.tiles.size();
    if (!homeInit) {   // 最初は前回起動したアプリ
      homeInit = true;
      int ls = slotByOff(ledger::lastOff());
      for (int i = 0; i < (int)rows.size(); i++)
        if (ls >= 0 && rows[i].id == slots[ls].id) home.focus = i;
    }
    home.focus = min(max(home.focus, 0), n - 1);
    home.page = B.round ? 0 : min(max(home.page, 0), ui::gridPages(n) - 1);
    home.pressed = -1;
  }
#if defined(BOARD_CORES3)
  reader.barOn = view.kind != draw::Kind::Home;   // ホームは格子だけ（帯なし）
  reader.oneShot = view.kind == draw::Kind::Home; // 1 回のなぞりで 1 ページ
#endif
  render();
}
void go(Screen s) {
  if (s == Screen::Clock && !board::kHasClockFace) s = Screen::Home;   // 時計の面が無い機種は、ホームが最初の画面
  screen = s;
  navReset = true;
  home.shift = 0;
  animating = false;
  redraw();
}

void setResult(bool ok, const String &title, const String &text) {
  resultOk = ok;
  resultTitle = title;
  resultLine = text;
  if (SMALL) {
    cv.setFont(draw::f16());
    resultBody = draw::wrap(cv, B, S(text), 36, 22, 16, 5);
  } else {
    cv.setFont(draw::f20());
    resultBody = draw::wrap(cv, B, S(text), 76, 26, 20, 6);
  }
}

// ------------------------------------------------------------ 診断（ControlDeck へ・USB シリアルへ）
String buildDiag() {
  JsonDocument d;
  d["kind"] = "launcher";
  d["fw"] = LAUNCHER_VERSION;
  d["uptime_s"] = millis() / 1000;
  d["reset"] = resetName(esp_reset_reason());
  JsonObject b = d["battery"].to<JsonObject>();
  b["mv"] = M5.Power.getBatteryVoltage();
  b["pct"] = batteryPct();
  b["charging"] = charging();
  JsonObject w = d["wifi"].to<JsonObject>();
  w["rssi"] = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
  JsonObject m = d["mem"].to<JsonObject>();
  m["heap"] = ESP.getFreeHeap();
  m["heap_min"] = ESP.getMinFreeHeap();
  m["psram"] = ESP.getFreePsram();
  // 台帳。ControlDeck は入れ子 1 段・文字列の配列しか残さないので、区画は "id|版" の文字列で並べる（番号は ota_N の順）
  JsonObject lg = d["ledger"].to<JsonObject>();
  lg["try"] = ledger::getU("try");
  lg["ok"] = ledger::getU("ok");
  lg["last"] = (int)slotByOff(ledger::lastOff());
  lg["auto"] = cfg.autoStart;
  JsonArray sl = d["slots"].to<JsonArray>();
  String summary;
  for (size_t i = 0; i < slots.size(); i++) {
    String s = slots[i].valid ? slots[i].id + "|" + slots[i].ver : String("");
    sl.add(s);
    if (s.length()) summary += (summary.length() ? ", " : "") + String("ota_") + i + ":" + slots[i].id + " " + slots[i].ver;
  }
  // ControlDeck は文字列を 160 字で切るので、大事な順（空き → 区画 → 直近の結果）に並べる
  d["ota"] = String("launcher ") + LAUNCHER_VERSION + " / 空き " + fmtMB(freeTotal) + "(連続 " + fmtMB(freeLargest) + ") / " + (summary.length() ? summary : String("アプリなし")) + " / " + lastInstallMsg;
  JsonArray errs = d["errors"].to<JsonArray>();
  int n = min(errCount, 20);
  for (int i = max(0, errCount - n); i < errCount; i++) {
    JsonObject e = errs.add<JsonObject>();
    e["t"] = errRing[i % 20].t;
    e["m"] = errRing[i % 20].m;
  }
  String out;
  serializeJson(d, out);
  return out;
}

bool sendDiag() {   // Wi-Fi が入っているときに呼ぶ
  if (!cfg.ready() || WiFi.status() != WL_CONNECTED) return false;
  return ctl::postDiag(cfg, buildDiag());
}

// ------------------------------------------------------------ 操作
bool connectWifi() {
#if defined(M5OS)
  savesyncrun::waitIdle(8000);   // 裏の同期が Wi-Fi を使っている間は待つ（終わりに切られないように）
#endif
  if (!cfg.wifiSet()) { setNotice(tx::kNtWifiUnset, true); return false; }
  showProgress(tx::kPgWifi, cfg.ssid);
  if (!ctl::wifiConnect(cfg, 20000)) {
    ctl::wifiOff();
    setNotice(tx::kNtWifiFail, true);
    logErr("wifi connect failed");
    return false;
  }
  return true;
}

// ランチャーの配信を確かめる（Wi-Fi はつないである前提）。結果は selfOffer・selfKnown と知らせの 1 行
bool checkLauncher() {
  String err;
  ctl::LauncherOffer o;
  int n = ctl::fetchLauncher(cfg, o, err);
  if (n < 0) {
    logErr("launcher offer: " + err);
    setNotice(tf(tx::kNtSelfFailFmt, err.c_str()), true);
    return false;
  }
  selfKnown = n;
  selfOffer = o;
  Serial.printf("[self] offer %s\n", n ? (o.version + " size=" + o.size + " sha=" + o.sha256).c_str() : "none");
  setNotice(n == 0 ? String(tx::kNtSelfNone) : (selfNewer() ? tf(tx::kNtSelfAvailFmt, o.version.c_str()) : String(tx::kNtSelfLatest)));
  return true;
}
void selfUpdateRun(bool force, selfupd::Stop stop);


// 目録の更新待ちの画面。経過の行だけ描き直す（partial。最初の 1 コマは全部）
void showCatalogWait(const String &sub, int elapsedSec, bool partial) {
  cpuFast();
  std::string hint = board::kHasButtons ? tx::kPgCatCancelKeys : tx::kPgCatCancelTouch;
  std::string el = S(tf(tx::kPgCatElapsedFmt, elapsedSec));
  auto fn = [&](bool p) { return draw::catalogWait(cv, B, tx::kPgCatUpdating, S(sub), el, hint, p); };
  if (strip) {
    if (partial) { ui::Rect r = draw::waitElapsedRect(B); paint(r.x, r.y, r.w, r.h, [&] { fn(false); }); }
    else paint(0, 0, B.w, B.h, [&] { fn(false); });
  } else {
    pushDirty(fn(partial));
  }
  cpuSlow();
}
bool waitCancelled() {
  M5.update();
  return (board::kHasButtons && (M5.BtnA.wasPressed() || M5.BtnB.wasPressed())) || M5.Touch.getDetail().wasPressed();
}
// ControlDeck が目録の更新中（GitHub から取り込み中）と返したとき、終わるまで待って更新後の目録を catalog へ入れる。
// retry_after 秒ごと（2〜10 秒）に取り直す・最大 120 秒・タッチかボタンでやめる・通信の失敗で終える（今の目録を残す）。Wi-Fi はつないだまま。
// 返り値: 出す知らせ（空なら通常の知らせ）。判断は src/catwait.h
String waitCatalogUpdate(ctl::CatalogInfo info) {
  String sub = tx::kPgCatUpdatingGeneric;
  auto setSub = [&] {
    if (info.updateId.isEmpty()) return;
    String nm = nameOfId(info.updateId);
    sub = tf(tx::kPgCatUpdatingFmt, (nm.isEmpty() ? info.updateId : nm).c_str(), info.updateVersion.c_str());
  };
  setSub();
  uint32_t t0 = millis();
  int shownSec = 0;
  showCatalogWait(sub, 0, false);
  waitCancelled();   // 直前の押しを捨てる
  for (;;) {
    uint32_t until = millis() + catwait::intervalSec(info.retryAfter) * 1000UL;
    while ((int32_t)(millis() - until) < 0) {   // 間隔を待つ。経過の行は秒が変わったときだけ描く
      if (waitCancelled()) return String();
      int sec = (millis() - t0) / 1000;
      if (sec != shownSec) { shownSec = sec; showCatalogWait(sub, sec, true); }
      delay(50);
    }
    std::vector<ctl::App> fresh;
    ctl::CatalogInfo ni;
    String err;
    int n = ctl::fetchApps(cfg, fresh, err, &ni);
    uint32_t el = millis() - t0;
    switch (catwait::next(n >= 0, ni.updating, el, false)) {
      case catwait::Next::Show: catalog = fresh; return String();
      case catwait::Next::Failed: logErr("catalog wait: " + err); return tx::kNtCatalogWaitFail;
      case catwait::Next::GiveUp: return tx::kNtCatalogWaitTimeout;
      default: break;
    }
    catalog = fresh;   // まだ更新中。取れた目録は今ある物（更新前）なので、やめても出せるよう持っておく
    info = ni;
    setSub();
  }
}

bool refreshCatalog() {
  if (!cfg.ready()) { setNotice(tx::kNtNeedSetup, true); return false; }
  if (!connectWifi()) return false;
  showProgress(tx::kPgCatalog, cfg.url);
  String err;
  ctl::CatalogInfo info;
  int n = ctl::fetchApps(cfg, catalog, err, &info);
  String waitNote;
  if (n >= 0 && info.updating) {
    waitNote = waitCatalogUpdate(info);
    n = (int)catalog.size();
  }
  if (n < 0) {
    setNotice(tf(tx::kNtCatalogFailFmt, err.c_str()), true);
    logErr("catalog: " + err);
    sendDiag();
    ctl::wifiOff();
    return false;
  }
  catalogLoaded = true;
  checkLauncher();   // 同じ接続でランチャーの配信も見る（新しい版があればホームのメニューに印）
  if (board::kHasSd) {   // 素材（SD）の更新ありの印も、同じ接続で見る
    std::vector<String> ids;
    for (auto &a2 : catalog) ids.push_back(a2.id);
    syncCheckIds(ids);
  }
  String how;
  uint32_t sn = ledger::getU("sn");
  if (!clockKnown() || (clockKnown() && time(nullptr) - (time_t)sn > 86400)) syncTime(how);   // 時刻は 1 日 1 回まで
  sendDiag();   // 状態の更新のついで（同じ接続）
  ctl::wifiOff();
  if (waitNote.length()) setNotice(waitNote, true);
  else setNotice(selfNewer() ? tf(tx::kNtSelfAvailFmt, selfOffer.version.c_str()) : tf(tx::kNtCatalogFmt, n));
  return true;
}

// 入らないときの説明: あと何 MB・何を消せば入るか
String noSpaceText(const ptable::Plan &p, const String &name) {
  if (!p.msg.empty()) return tf(tx::kNsMsgFmt, p.msg.c_str());
  String s = tf(tx::kNsNeedFmt, name.c_str(), fmtMB(p.need).c_str());
  if (p.fragmented) s += tf(tx::kNsFragFmt, fmtMB(p.freeTotal).c_str(), fmtMB(p.freeLargest).c_str());
  else s += tf(tx::kNsShortFmt, fmtMB(p.freeLargest).c_str(), fmtMB(p.shortBytes + 52429).c_str());
  if (p.hints.empty()) {
    s += tx::kNsNoHint;
  } else {
    s += tx::kNsHint;
    for (size_t i = 0; i < p.hints.size(); i++) {
      int k = slotByOff(p.hints[i]);
      String nm = k >= 0 ? (slots[k].known ? nameOfId(slots[k].id) : String(tx::kNsUnknownApp)) : String("?");
      s += (i ? "、" : "") + nm;
    }
    s += "。";
  }
  return s;
}

// 入れる 1 件の要求。Wi-Fi（目録）も SD（保管庫）も同じ手順（空きの計画 → 書く → 検証 → 台帳 → 必要なら区画表）を通る
struct InstallReq {
  String id, name, version, sha;   // sha が空なら宣言なし（SD の app.json は任意）。読み戻しは数えた値と照合する
  size_t size = 0;
  ctl::App app;                    // Wi-Fi のとき
  const uint8_t *data = nullptr;   // SD のとき（PSRAM に読み込んだ像。sha は読み込み時に検証済み）
  bool bootAfter = false;          // 入れたらそのまま起動する（SD の「入れて起動」）
  bool fromSd() const { return data != nullptr; }
};

// 場所を決めるための、面の一覧（instplan.h）。id = 入れようとしているアプリ（空なら、どのアプリでもない）
std::vector<instplan::Slot> planSlots(const String &id) {
  std::vector<instplan::Slot> v;
  for (auto &s : slots) {
    instplan::Slot p;
    p.off = s.off;
    p.valid = s.valid;
    p.sameId = s.valid && s.id == id;
    p.used = ledger::getU(ledger::useKey(s.off).c_str(), 0);
    for (auto &a : sdApps) p.backed |= s.valid && s.known && s.id == a.id.c_str();
    v.push_back(p);
  }
  return v;
}

// 表から外れる面（空けた面・空きへ戻した中身の無い面）の台帳を片づける
void forgetSlots(const std::vector<uint32_t> &offs) {
  for (uint32_t v : offs) {
    int k = slotByOff(v);
    if (k >= 0 && slots[k].valid && ledger::getU(ledger::offKey(slots[k].id).c_str(), ledger::kNone) == v) ledger::remove(ledger::offKey(slots[k].id).c_str());
    ledger::put(ledger::partKey(v).c_str(), "");
    ledger::remove(ledger::shaKey(v).c_str());
    ledger::remove(ledger::useKey(v).c_str());
    ledger::remove(confirmKey(v).c_str());
  }
}

// ------------------------------------------------------------ アプリの詰め直し（compact.h・design.md 13.3）
// 機器に触れる部分（compact::Env）。判断・手順は compact.h（host 試験 test_compact）。
struct CompactEnv {
  int idx = 0, count = 1;   // 何個目の移動か
  String name;              // 今動かしているアプリの名前
  bool readLayout(ptable::Layout &l) { return ::readLayout(l); }
  bool writeLayout(const ptable::Layout &next) {
    ptable::Layout cur;
    return ::readLayout(cur) && commitTable(cur, next, false);   // 電池は始める前に確かめた。途中では止めない
  }
  bool read(uint32_t off, uint8_t *p, size_t n) { return ptflash::rawRead(off, p, n); }
  bool erase(uint32_t off, uint32_t n) { return ptflash::rawErase(off, n); }
  bool write(uint32_t off, const uint8_t *p, size_t n) { return ptflash::rawWrite(off, p, n); }
  std::string sha(uint32_t off, uint32_t len) { return installer::flashSha(off, len).c_str(); }
  uint32_t imageLen(uint32_t off, uint32_t size) {
    return image::length([&](uint32_t o, uint8_t *b, size_t n) { return ptflash::rawRead(off + o, b, n); }, size);
  }
  void eraseOtadata() { ptflash::eraseOtadata(); }
  bool saveRec(const compact::Rec &r) { ledger::put("cmv", String(compact::encode(r).c_str())); return true; }
  bool loadRec(compact::Rec &r) {
    String v = ledger::get("cmv");
    if (v.isEmpty()) return false;
    if (compact::decode(v.c_str(), r)) return true;
    Serial.println("[compact] unreadable record dropped");
    ledger::remove("cmv");
    return false;
  }
  void clearRec() { ledger::remove("cmv"); }
  // 台帳（cdlaunch）
  bool getS(const std::string &k, std::string &v) {
    Preferences p;
    bool ok = false;
    if (p.begin("cdlaunch", true)) {
      if (p.isKey(k.c_str()) && p.getType(k.c_str()) == PT_STR) { v = p.getString(k.c_str(), "").c_str(); ok = true; }
      p.end();
    }
    return ok;
  }
  bool hasK(const std::string &k) { return ledger::has(k.c_str()); }
  uint32_t getU(const std::string &k, uint32_t def) { return ledger::getU(k.c_str(), def); }
  void putU(const std::string &k, uint32_t v) { ledger::putU(k.c_str(), v); }
  // 型ごと写して旧を消す（h・p は文字列、u は UInt、w は UChar など）
  void moveKey(const std::string &a, const std::string &b) {
    Preferences p;
    if (!p.begin("cdlaunch", false)) return;
    if (p.isKey(a.c_str())) {
      switch (p.getType(a.c_str())) {
        case PT_STR: p.putString(b.c_str(), p.getString(a.c_str(), "")); break;
        case PT_U8: p.putUChar(b.c_str(), p.getUChar(a.c_str(), 0)); break;
        case PT_U32: p.putUInt(b.c_str(), p.getUInt(a.c_str(), 0)); break;
        case PT_I32: p.putInt(b.c_str(), p.getInt(a.c_str(), 0)); break;
        default: break;
      }
      p.remove(a.c_str());
    }
    p.end();
  }
  void moveLedger(uint32_t from, uint32_t to) { compact::moveLedger(*this, from, to); }
  void progress(uint32_t done, uint32_t total) {
    float f = total ? ((float)idx + (float)done / total) / count : 0;
    showProgress(tx::kPgCompact, tf(tx::kPgCompactFmt, idx + 1, count, name.c_str()), f, tx::kPgKeepPower);
  }
  void log(const char *m) { Serial.println(m); }
};

// 動かすアプリの名前（台帳の名乗り。無ければ ?）
String compactNameAt(uint32_t off) {
  int k = slotByOff(off);
  return k >= 0 && slots[k].valid ? (slots[k].known ? nameOfId(slots[k].id) : String(tx::kNsUnknownApp)) : String("?");
}

// 詰め直しを行って、表を読み直すために再起動する（戻らない。結果は次の起動で res の画面）。
// reclaimed = 中身の無い面（先に表から外す）。next = 詰め直しの後に行いたいこと（結果の文）。失敗でも再起動する（表は 1 つずつ書いてあるので、読み直せば正しい）
// 再起動する理由: 区画の一覧（esp_partition）は起動のときの表のままで、書き換えた後は古い。アプリの導入・自己更新はその一覧
// （slots）で台帳・名前を引くので、続けるなら読み直しが要る。導入・自己更新の続きは、もう一度行ってもらう（今は入る）。
// 戻るのは、始める前の関門で断ったとき（false）だけ。
bool runCompaction(const ptable::Layout &cur, const std::vector<uint32_t> &reclaimed, const std::vector<compact::Move> &moves, const String &then) {
  instplan::Decision g;   // 関門は instplan::safe（移動の範囲が、固定の区画・残す面・領域の外に重ならないか）
  g.reclaimed = reclaimed;
  g.moves = moves;
  std::string why;
  if (!instplan::safe(cur, g, why)) { logErr(String("compact refused: ") + why.c_str()); setResult(false, tx::kResCompactFailed, why.c_str()); go(Screen::Result); return false; }
  String low = batteryRefusal();
  if (low.length()) { setNotice(low, true); return false; }
  String names;
  for (auto &m : moves) names += (names.length() ? "、" : "") + compactNameAt(m.from);
  uint32_t bytes = 0;
  for (auto &m : moves) bytes += m.size;
  Serial.printf("[compact] %u moves, %u bytes: %s\n", (unsigned)moves.size(), (unsigned)bytes, names.c_str());
  showProgress(tx::kPgCompact, tx::kPgKeepPower, 0);
  forgetSlots(reclaimed);   // 空きへ戻す中身の無い面の台帳（表からも外す）
  bool ok = true;
  if (!reclaimed.empty()) {
    ptable::Layout base = cur;
    for (uint32_t r : reclaimed) base = ptable::withoutApp(base, r);
    ok = commitTable(cur, base, false);
  }
  CompactEnv env;
  env.count = (int)moves.size();
  for (size_t i = 0; i < moves.size() && ok; i++) {
    env.idx = (int)i;
    env.name = compactNameAt(moves[i].from);
    ok = compact::runMove(env, moves[i]);
  }
  String res = ok ? String("1|") + tx::kResCompacted + "|" + tf(tx::kResCompactedFmt, names.c_str(), then.c_str()) + "|-1"
                  : String("0|") + tx::kResCompactFailed + "|" + tx::kResCompactFailedText + "|-1";
  ledger::put("res", res);
  ptflash::eraseOtadata();
  Serial.printf("[compact] %s: restarting\n", ok ? "done" : "FAILED");
  delay(300);
  esp_restart();
  for (;;) {}
  return true;
}

// 起動の最初（自己更新の続きの前）: 電源が切れた詰め直しの続き。多くは再起動して戻らない
#if defined(M5OS)
void compactResumeOnBoot() {}
#else
void compactResumeOnBoot() {
  CompactEnv env;
  compact::Resume r = compact::resume(env);
  if (r == compact::Resume::None) return;
  if (r == compact::Resume::Failed) {   // 移しかけのアプリを自動で起動しない（重なる移動では元が壊れている）。手で選ぶ・次の起動でやり直す
    logErr("compact: 続きに失敗しました（次の起動でやり直します）");
    failedBoot = true;
    failedReason = tx::kFailedCompact;
    return;
  }
  ledger::put("res", String("1|") + tx::kResCompacted + "|" + tx::kResCompactResumed + "|-1");
  ptflash::eraseOtadata();
  delay(300);
  esp_restart();
  for (;;) {}
}
#endif

String wsdId;   // 目録から入れた後、続けて SD の写しも書くアプリ（RAM。区画表を書き直して再起動するときは台帳 "wsd" へ移す）
String writeSdCopy(const String &id);
void rescanSd();
#if defined(M5OS)
struct OsDl {
  appstore::Writer *w;
  size_t got, total;
  int lastPct;
  bool fail;
};
bool osDlSink(const uint8_t *b, size_t n, void *u) {
  OsDl *d = (OsDl *)u;
  if (!d->w->write(b, n)) { d->fail = true; return false; }
  d->got += n;
  if (d->total) {
    int pct = (int)(d->got * 100 / d->total);
    if (pct != d->lastPct && pct % 4 == 0) { d->lastPct = pct; progressCb((float)d->got / d->total); }
  }
  return true;
}
void runInstall(const InstallReq &q) {
  const String &id = q.id;
  if (q.app.elfUrl.isEmpty()) { setResult(false, tx::kResInstallFailed, "M5OS 用（ELF）の配信がありません"); pendingBoot = -1; go(Screen::Result); return; }
  appstore::Where w = board::kHasSd && sdPresent ? appstore::Where::Sd : appstore::Where::Flash;   // CoreS3 は SD が主
  if (q.app.elfBad || q.app.elfSize == 0 || !osplan::validSha256(q.app.elfSha256.c_str())) { setResult(false, tx::kResInstallFailed, tx::kErrElfInfo); pendingBoot = -1; go(Screen::Result); return; }
  if (appstore::freeBytes(w) < q.app.elfSize + 65536) { setResult(false, tx::kResNoSpace, "置き場の空きが足りません"); pendingBoot = -1; go(Screen::Result); return; }
  if (!connectWifi()) return;
  progressCancelHint = true;
  showProgress(tx::kPgInstall, tx::kPgKeepPower, 0, tx::kPgDlCancel);
  waitCancelled();   // 直前の押しを捨てる
  appstore::Writer wr;
  String err;
  // 全体の締め切り（30 秒 + 1MB あたり 20 秒）と、ボタン・タッチでやめる操作。途中で切れたら（やめた・書き込みの失敗以外）1 回だけ最初からやり直す
  for (int attempt = 0; attempt < 2; attempt++) {
    err = wr.begin(w, id.c_str(), q.app.elfSize);
    bool retry = false;
    if (err.isEmpty()) {
      OsDl d{&wr, 0, q.app.elfSize, -1, false};
      ctl::GetResult g = ctl::urlGet(cfg, ctl::elfUrl(cfg, q.app), osDlSink, &d, 8000, osplan::deadlineMs(q.app.elfSize), waitCancelled);
      if (!g.complete) {
        err = d.fail ? String("書き込みに失敗しました") : (g.err.length() ? g.err : String("受信に失敗しました"));
        retry = !d.fail && !g.cancelled;
      }
    }
    if (err.isEmpty() || !retry || attempt == 1) break;
    Serial.printf("[os] install: %s。1 回だけやり直す\n", err.c_str());
    wr.abort();
  }
  if (err.isEmpty()) {
    String jt = appstore::mergeJson(wr.where, wr.id, q.name.c_str(), q.version.c_str(), q.app.elfSha256.c_str(), q.app.color.c_str(),
                                    q.app.stack, q.app.saveJson.c_str());   // 今の app.json の項目を引き継ぐ（目録に無い save・stack を消さない）
    err = wr.finish(q.app.elfSha256, jt);
  } else {
    wr.abort();
  }
  progressCancelHint = false;
  sendDiag();
  ctl::wifiOff();
  if (!err.isEmpty()) {
    lastInstallMsg = "install failed " + id + ": " + err;
    logErr(lastInstallMsg);
    setResult(false, tx::kResInstallFailed, err);
    pendingBoot = -1;
    go(Screen::Result);
    return;
  }
  lastInstallMsg = String("installed ") + id + " " + q.version + (w == appstore::Where::Sd ? " (sd)" : " (flash)");
  rescanSd();
  scanSlots();
  buildRows();
  if (q.bootAfter) osLaunch(id, w);
  setResult(true, tx::kResInstalled, q.name + " " + q.version);
  pendingBoot = (int)osKey(id);
  pendingBootId = id;
  pendingBootWhere = w;   // 入れた置き場（Flash / SD）で起動する。区画の台帳（slotByOff）は SD のアプリを知らない
  go(Screen::Result);
}
#else
void runInstall(const InstallReq &q) {
  const String &id = q.id;
  String why = batteryRefusal();
  if (why.length()) { setNotice(why, true); return; }
  ptable::Layout cur;
  if (!readLayout(cur)) { setNotice(tx::kNtTableRead, true); return; }
  int act = actSlot(id);
  int64_t oldOff = act >= 0 ? (int64_t)slots[act].off : -1;
  // 場所を決める（instplan.h）: 中身の無い面は空きとして数える → 足りなければ、SD に元がある別のアプリを古い順に空ける
  // （SD から戻せる。元が無いアプリは動かさない）。場所が決まらなければ、何も書かない
  instplan::Decision dec = instplan::decide(cur, planSlots(id), oldOff, q.size, board::kHasSd);
  ptable::Plan &plan = dec.plan;
  const std::vector<uint32_t> &victims = dec.victims;
  String evicted;
  for (uint32_t v : victims) {
    int k = slotByOff(v);
    evicted += (evicted.length() ? "、" : "") + (k >= 0 ? nameOfId(slots[k].id) : String("?"));
  }
  if (!victims.empty()) Serial.printf("[lru] make room: %u apps (%s)\n", (unsigned)victims.size(), evicted.c_str());
  if (!dec.reclaimed.empty()) Serial.printf("[plan] empty partitions counted as free: %u\n", (unsigned)dec.reclaimed.size());
  if (plan.kind == ptable::Kind::Failed) {
    setResult(false, tx::kResNoSpace, noSpaceText(plan, q.name));
    pendingBoot = -1;
    lastInstallMsg = "no space for " + id + " (need=" + String(plan.need) + " free total=" + String(plan.freeTotal) + " largest=" + String(plan.freeLargest) + ")";
    go(Screen::Result);
    return;
  }
  std::string unsafe;
  if (!instplan::safe(cur, dec, unsafe)) {   // 書く範囲が、残す面や固定の区画に重なるなら書かない（起きないはずの最後の関門）
    lastInstallMsg = "install refused " + id + ": " + unsafe.c_str();
    logErr(lastInstallMsg);
    setResult(false, tx::kResInstallFailed, unsafe.c_str());
    pendingBoot = -1;
    go(Screen::Result);
    return;
  }
  if (!dec.moves.empty()) {   // 合計は足りるが細切れ: 先に詰め直す（何も消さない）。終わったら再起動して、もう一度行ってもらう
    Serial.printf("[plan] %s needs compaction: %u moves\n", id.c_str(), (unsigned)dec.moves.size());
    runCompaction(cur, dec.reclaimed, dec.moves, tx::kThenInstall);
    return;
  }
  Serial.printf("[plan] %s write 0x%06X+0x%06X (%s)\n", id.c_str(), (unsigned)plan.off, (unsigned)plan.size, plan.kind == ptable::Kind::InPlace ? "in place" : "new partition");
  if (!q.fromSd() && !connectWifi()) return;
  ledger::put(ledger::partKey(plan.off).c_str(), "");   // 書き始めたら、前の名乗りは無効
  ledger::remove(ledger::shaKey(plan.off).c_str());
  ledger::remove(confirmKey(plan.off).c_str());          // 中身が変わるので「戻れない」の確認も取り消す
  showProgress(tx::kPgInstall, tx::kPgKeepPower, 0);
  String err;
  if (q.fromSd()) {   // SD は画面と同じバス。ここはもう SD を使わない（PSRAM から書く）ので進み具合を出せる
    installer::Writer w;
    err = w.begin(plan.off, plan.size, q.size);
    if (err.isEmpty()) {
      int lastPct = -1;
      for (size_t p = 0; p < q.size && w.ok(); p += 4096) {
        w.feed(q.data + p, min((size_t)4096, q.size - p));
        int pct = (int)(w.frac() * 100);
        if (pct != lastPct && pct % 4 == 0) { lastPct = pct; progressCb(w.frac()); }
      }
      err = w.finish(q.sha);
    }
  } else {
    err = installer::install(ctl::binUrl(cfg, q.app), cfg.key, plan.off, plan.size, q.size, q.sha, progressCb);
  }
  if (!err.isEmpty()) {
    lastInstallMsg = "install failed " + id + ": " + err;
    logErr(lastInstallMsg);
    pendingBoot = -1;
    setResult(false, tx::kResInstallFailed, err);
    if (!q.fromSd()) { sendDiag(); ctl::wifiOff(); }
    scanSlots();
    go(Screen::Result);
    return;
  }
  lastInstallMsg = String("installed ") + id + " " + q.version + (q.fromSd() ? " (sd) -> " : " -> ") + hex6(plan.off) + (plan.kind == ptable::Kind::InPlace ? " (in place)" : " (new partition)");
  if (plan.kind == ptable::Kind::InPlace) {
    ledger::put(ledger::partKey(plan.off).c_str(), id + "|" + q.version);
    if (q.sha.length()) ledger::put(ledger::shaKey(plan.off).c_str(), q.sha);
    ledger::touch(plan.off);
    setAct(id, plan.off);   // 起動先はこの区画
    pendingBoot = (int)plan.off;
    String resText = tf(tx::kResInstalledFmt, q.name.c_str(), q.version.c_str(), hex6(plan.off).c_str());
    if (!q.fromSd()) { sendDiag(); ctl::wifiOff(); }
    scanSlots();
    if (!q.fromSd() && wsdId == id && board::kHasSd) {   // 目録から入れた直後: SD の写しも新しくする（入れるのに失敗したら SD は触らない）
      wsdId = "";
      String e = writeSdCopy(id);
      resText += e.isEmpty() ? String(tx::kResSdCopyAlso) : tf(tx::kResSdCopyFailNoteFmt, e.c_str());
    }
    setResult(true, tx::kResInstalled, resText);
    if (q.bootAfter) {
      int k = slotByOff(plan.off);
      if (k >= 0) launchSlot(k);   // shim の無いアプリは確認の画面へ（noreturn のときは戻らない）
      if (screen == Screen::ConfirmBoot) return;
    }
    go(Screen::Result);
    return;
  }
  // 新しい区画: 先に書いた bin が表に載る前に、表（新しい区画を足し、古い区画があれば外す）を書く。再起動後に台帳へ載せる印を残す
  if (!q.fromSd()) { sendDiag(); ctl::wifiOff(); }
  if (q.sha.length()) ledger::put(ledger::shaKey(plan.off).c_str(), q.sha);
  ledger::touch(plan.off);
  forgetSlots(victims);         // 空けた区画の台帳を片づける（表から外れる）
  forgetSlots(dec.reclaimed);   // 空きへ戻した、中身の無い面の台帳も片づける
  ledger::put("pend", id + "|" + q.version + "|" + String((uint32_t)plan.off) + "|" + String(plan.removesOld ? (uint32_t)plan.oldOff : 0u) + "|");
  ledger::put("res", String("1|") + tx::kResInstalled + "|" + tf(tx::kResInstalledFmt, q.name.c_str(), q.version.c_str(), hex6(plan.off).c_str()) + (evicted.length() ? tf(tx::kResEvictedFmt, evicted.c_str()) : String("")) + "|" + String((uint32_t)plan.off));
  if (q.bootAfter) ledger::put("bga", id);   // 再起動したら、そのまま起動する
  if (!q.fromSd() && wsdId == id) { ledger::put("wsd", id); wsdId = ""; }   // 再起動の後、SD の写しも新しくする
  if (!applyTable(cur, plan.next, true)) {
    ledger::remove("pend");
    ledger::remove("res");
    ledger::remove("bga");
    setResult(false, tx::kResInstallFailed, tx::kResTableFailed);
    pendingBoot = -1;
    go(Screen::Result);
  }
}
#endif

// ------------------------------------------------------------ 素材の更新（SD・CoreS3。design.md 20 章）
// 方針（2026-12-08 利用者の決定）: StopWatch は SD が無いので、アプリが HTTP で少しずつ読む。CoreS3 は ControlDeck の素材を SD へ全部取り込む。
// 入口は 3 つ: 手で「素材を更新」（詳細）・目録からインストール／アップデートするとき（続けて取り込む）・起動の前（更新ありのとき確認）。
InstallReq syInstall;   // Install のとき、取り込みの後に入れるアプリ
#if defined(BOARD_CORES3)
uint32_t syncT0 = 0, syncDraw = 0, syncSer = 0, syncArm = 0;   // syncArm: 1 回目のタッチの時刻（0 = なし）
bool syncTouchPrev = false;
void syncBegin() { syncT0 = millis(); syncDraw = 0; syncSer = 0; syncArm = 0; syncTouchPrev = false; cpuFast(); cpuHold = true; }
void syncEnd() { cpuHold = false; }
// 進み具合の画面（0.5 秒ごと）と、USB シリアルの PROGRESS 行（2 秒ごと）。画面にタッチすると中止
bool syncCb(const sdsyncrun::Progress &p, void *) {
  M5.update();
  uint32_t now = millis();
  // 中止は 3 秒以内に 2 回タッチ（1 回の触れで 10 分の照合が最初からになった。2026-12-09 実機）。押したまま始まった操作は数えない
  bool touching = M5.Touch.getCount() > 0;
  if (syncArm && now - syncArm > 3000) { syncArm = 0; syncDraw = 0; }
  if (touching && !syncTouchPrev && now - syncT0 > 1500) {
    if (syncArm) return false;
    syncArm = now;
    syncDraw = 0;   // すぐ「もう一度で中止」を出す
  }
  syncTouchPrev = touching;
  if (now - syncDraw >= 500) {
    syncDraw = now;
    const char *title = tx::kPgSyncFetch;
    String line, hint = tx::kPgSyncTouch;
    float frac = -1;
    switch (p.phase) {
      case 0: title = tx::kPgSyncIndex; line = tf(tx::kPgSyncRowsFmt, (int)p.fileDone); break;
      case 1: title = tx::kPgSyncCheck; line = tf(tx::kPgSyncCountFmt, (int)p.fileDone, (int)p.files); frac = p.files ? (float)p.fileDone / p.files : -1; break;
      case 3: title = tx::kPgSyncDelete; line = tf(tx::kPgSyncRowsFmt, (int)p.fileDone); break;
      case 4: title = tx::kPgSyncWait; line = tf(tx::kPgSyncWaitFmt, (int)p.waitSec); break;
      default: {
        frac = p.bytes ? (float)((double)p.bytesDone / (double)p.bytes) : (p.files ? (float)p.fileDone / p.files : -1);
        String rate = p.bps >= 1048576 ? String(p.bps / 1048576.0, 1) + "MB" : String(p.bps / 1024) + "KB";
        line = tf(tx::kPgSyncCountFmt, (int)p.fileDone, (int)p.files);
        if (p.failed) line += tf(tx::kPgSyncFailedFmt, (int)p.failed);
        line += tf(tx::kPgSyncEtaFmt, fmtDur(p.etaSec).c_str());
        hint = tf(tx::kPgSyncHintRateFmt, rate.c_str());
      }
    }
    if (syncArm) hint = tx::kPgSyncConfirm;
    showProgress(title, line, frac, hint);
  }
  if (now - syncSer >= 2000) {
    syncSer = now;
    Serial.printf("PROGRESS phase=%d files=%u/%u bytes=%llu/%llu failed=%u bps=%u eta=%u\n", p.phase, (unsigned)p.fileDone, (unsigned)p.files, (unsigned long long)p.bytesDone,
                  (unsigned long long)p.bytes, (unsigned)p.failed, (unsigned)p.bps, (unsigned)p.etaSec);
  }
  return true;
}

enum class SyncPlan { Fail, Latest, Ready };
// 目録を受け取って差分を決める。Ready のとき sy.w に作業が入る（取る大きさ・件数）。Fail は知らせ（notice）か結果の画面を出してある
SyncPlan syncPlan(const String &id, bool keepWifi) {
  if (!sdstore::begin()) { setNotice(tx::kNtSdNotFound, true); return SyncPlan::Fail; }
  if (!connectWifi()) return SyncPlan::Fail;
  syncBegin();
  showProgress(tx::kPgSyncIndex, "", -1, tx::kPgSyncTouch);
  sdsyncrun::PlanResult pr = sdsyncrun::plan(cfg, id, sdsyncrun::knownRev(id), syncCb, nullptr);
  syncEnd();
  if (!keepWifi || pr.st != sdsyncrun::PlanState::Work) ctl::wifiOff();
  switch (pr.st) {
    case sdsyncrun::PlanState::NoIndex: syncAvailSet(id, 0); setNotice(tx::kNtSyncNone); return SyncPlan::Fail;
    case sdsyncrun::PlanState::Unchanged:
      if (pr.w.rev.length()) sdsyncrun::setKnownRev(id, pr.w.rev.c_str());   // 差分が無かった（SD はもう同じ）: 記録だけ更新した
      syncAvailSet(id, 0);
      setNotice(tx::kNtSyncLatest);
      return SyncPlan::Latest;
    case sdsyncrun::PlanState::Cancelled: setNotice(tx::kNtSyncCancelled); return SyncPlan::Fail;
    case sdsyncrun::PlanState::Error:
      logErr("sync plan: " + pr.err);
      setNotice(tf(tx::kNtSyncFailFmt, pr.err.c_str()), true);
      return SyncPlan::Fail;
    case sdsyncrun::PlanState::Work: {
      uint64_t fr = 0;
      if (!sdsyncrun::hasSpace(pr.w, fr)) {
        ctl::wifiOff();
        uint64_t need = pr.w.bytes + sdsync::kSpaceMargin;
        setResult(false, tx::kResSyncNoSpace, tf(tx::kResSyncNoSpaceFmt, fmtSize(need > fr + pr.w.delBytes ? need - fr - pr.w.delBytes : 0).c_str()));
        pendingBoot = -1;
        go(Screen::Result);
        return SyncPlan::Fail;
      }
      sy.w = pr.w;
      return SyncPlan::Ready;
    }
  }
  return SyncPlan::Fail;
}

// 計画した作業を行う。取り込みが済んだら true。止まった・失敗したときは結果の画面を出して false。showDone = 済んだときも結果の画面を出す
bool syncExecute(const String &id, bool showDone) {
  if (!connectWifi()) {
    setResult(false, tx::kResSyncFail, noticeErr.length() ? noticeErr : String(tx::kNtWifiFail));
    pendingBoot = -1;
    go(Screen::Result);
    return false;
  }
  syncBegin();
  showProgress(tx::kPgSyncFetch, "", -1, tx::kPgSyncTouch);
  uint32_t t0 = millis();
  sdsyncrun::RunResult rr = sdsyncrun::execute(cfg, id, sy.w, syncCb, nullptr);
  syncEnd();
  ctl::wifiOff();
  const char *stName[] = {"done", "cancelled", "interrupted", "partial", "error"};
  String sum = id + "|" + stName[(int)rr.st] + "|" + (unsigned)rr.done + "|" + (unsigned)rr.failed + "|" + (unsigned long)rr.bytes + "|" + (unsigned)((millis() - t0) / 1000);
  ledger::put("sylast", sum);
  Serial.printf("[sync] %s\n", sum.c_str());
  pendingBoot = -1;
  switch (rr.st) {
    case sdsyncrun::RunState::Done:
      sdsyncrun::setKnownRev(id, sy.w.rev.c_str());
      syncAvailSet(id, 0);
      if (showDone) { setResult(true, tx::kResSyncOk, tf(tx::kResSyncOkFmt, (int)rr.done, fmtSize(rr.bytes).c_str())); go(Screen::Result); }
      return true;
    case sdsyncrun::RunState::Cancelled: setResult(false, tx::kResSyncCancel, tx::kResSyncResume); break;
    case sdsyncrun::RunState::Interrupted: setResult(false, tx::kResSyncWifi, tx::kResSyncResume); break;
    case sdsyncrun::RunState::Partial: setResult(false, tx::kResSyncPartial, tf(tx::kResSyncPartialFmt, (int)rr.failed)); break;
    default: setResult(false, tx::kResSyncFail, rr.err); break;
  }
  go(Screen::Result);
  return false;
}

void syncManual(const String &id) {
  Row *r = findRow(id);
  sy = SyncCtx();
  sy.mode = SyncMode::Manual;
  sy.id = id;
  sy.name = r ? r->name : id;
  if (syncPlan(id, false) == SyncPlan::Ready) go(Screen::ConfirmSync);
  else if (screen != Screen::Result) redraw();
}
// 確認の画面の「更新する」。Install: 取り込んでからアプリを入れる（アプリの導入は区画表を書いて再起動することがあるので、素材を先に）
void syncGo() {
  String id = sy.id;
  if (sy.mode == SyncMode::Manual) { syncExecute(id, true); return; }
  SyncPlan p = syncPlan(id, true);
  if (p == SyncPlan::Ready) {
    if (!syncExecute(id, false)) return;
    p = SyncPlan::Latest;
  } else if (p == SyncPlan::Fail && screen == Screen::Result) {
    return;
  }
  if (sy.mode == SyncMode::Install) {
    if (p == SyncPlan::Fail) { ctl::wifiOff(); setNotice(noticeErr.length() ? noticeErr : notice, noticeErr.length() > 0); }   // 目録が取れなくても、アプリは入れる
    InstallReq q = syInstall;
    runInstall(q);
  } else {   // Launch: 取れない・無いときも、そのまま起動する
    ctl::wifiOff();
    if (sy.slot < 0) sdBoot(sy.id);
    else launchSlot(sy.slot, false);
  }
}
// 起動の前: 更新ありの印があるときだけ確認する（Wi-Fi は使わない）。出したら true
bool syncLaunchPrompt(int slot) {
  if (!board::kHasSd || !cfg.ready() || slot < 0 || slot >= (int)slots.size() || !slots[slot].valid) return false;
  uint64_t b = syncAvailOf(slots[slot].id);
  if (b == 0) return false;
  sy = SyncCtx();
  sy.mode = SyncMode::Launch;
  sy.id = slots[slot].id;
  sy.name = nameOfId(sy.id);
  sy.dataBytes = b;
  sy.slot = slot;
  sy.files = 0;
  go(Screen::ConfirmSync);
  return true;
}
#if defined(M5OS)
// M5OS: SD のアプリを起動する前の確認（素材の更新ありのとき）。出したら true
bool syncLaunchPromptId(const String &id, appstore::Where) {
  if (!cfg.ready()) return false;
  uint64_t b = syncAvailOf(id);
  if (b == 0) return false;
  sy = SyncCtx();
  sy.mode = SyncMode::Launch;
  sy.id = id;
  sy.name = nameOfId(id);
  sy.dataBytes = b;
  sy.slot = -1;
  go(Screen::ConfirmSync);
  return true;
}
#endif
// Wi-Fi がつながっているとき: 各アプリの目録の rev を見て、更新ありの印を付け直す（目録が取れないアプリは今の印のまま）
void syncCheckIds(const std::vector<String> &ids) {
  if (!cfg.ready() || !sdstore::begin()) return;
  for (auto &id : ids) {
    if (!sdsync::validId(id.c_str())) continue;
    sdsyncrun::CheckResult ck = sdsyncrun::checkIndex(cfg, id, sdsyncrun::knownRev(id));
    if (ck.st == sdsyncrun::CheckState::Changed) syncAvailSet(id, ck.hdr.bytes ? ck.hdr.bytes : 1);
    else if (ck.st == sdsyncrun::CheckState::Same || ck.st == sdsyncrun::CheckState::None) syncAvailSet(id, 0);
  }
}
// 目録からのインストール・アップデートの前。素材（data-index）があれば、確認の画面（アプリ + 素材の大きさ・見込みの時間）を出す。出したら true
bool syncInstallPrompt(const InstallReq &q) {
  if (!cfg.ready() || !sdstore::begin() || !sdsync::validId(q.id.c_str())) return false;
  if (!connectWifi()) return false;   // 取れないときは、いつもどおりアプリだけ入れる（入れる処理が自分でつなぎ直す）
  sdsyncrun::CheckResult ck = sdsyncrun::checkIndex(cfg, q.id, sdsyncrun::knownRev(q.id));
  ctl::wifiOff();
  if (ck.st != sdsyncrun::CheckState::Changed) { if (ck.st == sdsyncrun::CheckState::Same) syncAvailSet(q.id, 0); return false; }
  sy = SyncCtx();
  sy.mode = SyncMode::Install;
  sy.id = q.id;
  sy.name = q.name;
  sy.dataBytes = ck.hdr.bytes;
  sy.files = ck.hdr.count;
  sy.appSize = (uint32_t)q.size;
  syInstall = q;
  go(Screen::ConfirmSync);
  return true;
}
#else
void syncManual(const String &) {}
void syncGo() {}
bool syncLaunchPrompt(int) { return false; }
#if defined(M5OS)
bool syncLaunchPromptId(const String &, appstore::Where) { return false; }
#endif
bool syncInstallPrompt(const InstallReq &) { return false; }
void syncCheckIds(const std::vector<String> &) {}
#endif

void installApp(const String &id) {
  const ctl::App *a = findCat(id);
  if (!a) { setNotice(tx::kNtNoCatalog, true); return; }
  InstallReq q;
  q.app = *a;   // 取り直しで目録が入れ替わっても使えるよう写す
  q.id = id; q.name = a->name; q.version = a->version; q.sha = a->sha256; q.size = a->size;
  if (a->minLauncher.length() && ctl::cmpVer(a->minLauncher, LAUNCHER_VERSION) > 0) {
    setNotice(tx::kNtBlocked, true);
    return;
  }
  if (syncInstallPrompt(q)) return;   // CoreS3: 素材があれば、先に確認の画面（アプリ + 素材）
  runInstall(q);
}

// SD から入れて起動。本体に同じ id の像が無い・中身（sha256）が違うときだけ写す。同じなら写さずに起動
#if defined(M5OS)
void sdBoot(const String &id, bool bootAfter) {
  if (bootAfter) osLaunch(id, appstore::Where::Sd);   // SD の ELF をそのまま起動する（本体へ写さない）
  lastInstallMsg = "installed (sd) " + id;
}
#elif !defined(BOARD_CORES3)
void sdBoot(const String &, bool) {}
#else
// bootAfter=false: 入れるだけ（USB シリアルの install）。成功は lastInstallMsg が "installed" で始まる
void sdBoot(const String &id, bool bootAfter) {
  Row *r = findRow(id);
  if (!r || !r->sd) { setNotice(tx::kNtSdMissing, true); return; }
  sdcat::App a = *r->sd;
  String name = a.name.c_str();
  showProgress(tx::kPgSdRead, name);   // この後 SD を読み終わるまで画面は更新しない（同じバス）
  uint8_t *buf = nullptr;
  String sha;
  String err = sdstore::load(a, buf, sha);
  if (!err.isEmpty()) {
    lastInstallMsg = "sd load failed " + id + ": " + err;
    logErr(lastInstallMsg);
    setResult(false, tx::kResSdFailed, err);
    pendingBoot = -1;
    go(Screen::Result);
    return;
  }
  int act = actSlot(id);
  std::string instSha;
  if (act >= 0 && slots[act].size >= a.size) {
    showProgress(tx::kPgVerify, name);
    instSha = installer::flashSha(slots[act].off, a.size).c_str();
  }
  if (sdcat::decide(act >= 0, instSha, sha.c_str()) == sdcat::Step::BootInstalled) {
    free(buf);
    lastInstallMsg = "installed (same) " + id;
    ledger::put(ledger::shaKey(slots[act].off).c_str(), sha);   // 照合できたので、次からは台帳だけで比べられる
    if (bootAfter) launchSlot(act);   // 写さずに起動
    return;
  }
  InstallReq q;
  q.id = id; q.name = name; q.version = a.version.c_str(); q.sha = sha; q.size = a.size;
  q.data = buf;
  q.bootAfter = bootAfter;
  runInstall(q);
  free(buf);
}
#endif

// ------------------------------------------------------------ アップデート（1 つのボタン・古い物だけを新しくする。updplan.h）
// 区画が古い → 目録から入れる（続けて素材の同期を尋ねる）か SD から写す。SD の写しが古い・無い → 区画の像で書き直す（CoreS3）。
#if !defined(BOARD_CORES3) || defined(M5OS)
String writeSdCopy(const String &) { return ""; }   // M5OS: 目録からは SD へ直に置く（写しは作らない）
#else
// 区画の像を /apps/<id>/app.bin へ書き、app.json（name・version・sha256。description・icon・color は残す）を書き直す。
// 一時名（.part）へ書く → 読み戻して sha256 を照合 → 改名。失敗したら元の SD の中身は変えない。成功なら空、失敗は理由
String writeSdCopy(const String &id) {
  buildRows();
  int act = actSlot(id);
  if (act < 0 || !sdstore::begin()) return act < 0 ? "本体にありません" : "SD カードを読めません";
  const Slot s = slots[act];
  uint32_t len = s.imgLen;
  if (len < sdcat::kMinImage || len > s.size) return "アプリの大きさが読めません";
  const std::string bin = sdcat::binPath(id.c_str()), js = sdcat::jsonPath(id.c_str());
  const std::string binPart = bin + ".part", jsPart = js + ".part";
  String name = nameOfId(id);
  if (Row *r = findRow(id)) name = r->name;
  // 空きの確認（元の app.bin は改名まで残る）
  {
    sdlock::Guard g;
    uint64_t freeB = SD.totalBytes() - SD.usedBytes();
    if (freeB < (uint64_t)len + 262144) return "SD の空きが足りません";
  }
  showProgress(tx::kPgSdCopy, name, 0);
  String err;
  String sha;
  File f;
  { sdlock::Guard g; sdfile::mkdirs(SD, bin); SD.remove(binPart.c_str()); f = SD.open(binPart.c_str(), FILE_WRITE); }
  if (!f) return "SD に書けません";
  uint8_t *buf = (uint8_t *)malloc(16384);
  if (!buf) { sdlock::Guard g; f.close(); SD.remove(binPart.c_str()); return "メモリが足りません"; }
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  uint32_t lastDraw = millis();
  for (uint32_t p = 0; p < len && err.isEmpty(); p += 16384) {
    size_t n = min((uint32_t)16384, len - p);
    if (!ptflash::rawRead(s.off + p, buf, n)) { err = "本体の読み出しに失敗しました"; break; }
    mbedtls_sha256_update(&c, buf, n);
    { sdlock::Guard g; if (f.write(buf, n) != n) err = "SD に書けません"; }
    if (millis() - lastDraw >= 500) { lastDraw = millis(); showProgress(tx::kPgSdCopy, name, (float)p / len * 0.8f); }   // 描くときは SD を使っていない（ロックの外）
  }
  uint8_t d[32];
  mbedtls_sha256_finish(&c, d);
  mbedtls_sha256_free(&c);
  free(buf);
  { sdlock::Guard g; f.close(); }
  if (err.isEmpty()) sha = installer::hex(d);
  if (err.isEmpty()) {   // 書いた物を読み戻して照合する（SD の書き損じを拾う）
    showProgress(tx::kPgSdVerify, name, 0.8f);
    uint32_t sz = 0;
    String back = sdfile::sha256(binPart, sz);
    if (sz != len || back != sha) err = "SD の写しが照合できません";
  }
  if (err.isEmpty()) {   // app.json を一時名へ（既存の項目は残す）
    JsonDocument doc;
    { sdlock::Guard g; File jf = SD.open(js.c_str()); if (jf) { deserializeJson(doc, jf); jf.close(); } }
    if (!doc["name"].is<const char *>() || String(doc["name"].as<const char *>()).isEmpty()) doc["name"] = name.c_str();
    doc["version"] = s.ver.c_str();
    doc["sha256"] = sha.c_str();
    sdlock::Guard g;
    SD.remove(jsPart.c_str());
    File jf = SD.open(jsPart.c_str(), FILE_WRITE);
    if (!jf) err = "SD に書けません";
    else {
      if (serializeJson(doc, jf) == 0) err = "SD に書けません";
      jf.close();
    }
  }
  if (err.isEmpty()) {   // 改名（app.bin → app.json の順。間で切れても、版の古い app.json は「区画のほうが新しい」と読まれ、SD の写しで上書きしない）
    sdlock::Guard g;
    SD.remove(bin.c_str());
    if (!SD.rename(binPart.c_str(), bin.c_str())) err = "SD の写しを置けません";
    else {
      SD.remove(js.c_str());
      if (!SD.rename(jsPart.c_str(), js.c_str())) err = "SD の写しを置けません";
    }
  }
  if (!err.isEmpty()) { sdlock::Guard g; SD.remove(binPart.c_str()); SD.remove(jsPart.c_str()); }
  else ledger::put(ledger::shaKey(s.off).c_str(), sha);   // 区画と SD の写しは同じ像。台帳の sha256 もそろえる（次から「SD が新しい」と見ない）
  rescanSd();
  lastInstallMsg = err.isEmpty() ? String("sdcopy ") + id + " " + s.ver : "sdcopy failed " + id + ": " + err;
  if (!err.isEmpty()) logErr(lastInstallMsg);
  return err;
}
#endif

void updateApp(const String &id) {
  buildRows();
  Row *r = findRow(id);
  if (!r) return;
  updplan::Plan pl = r->upd;
  wsdId = "";
  if (pl.part == updplan::PartSrc::Catalog) {
    if (pl.writeSd) wsdId = id;   // 入れ終わったら、続けて SD の写しも新しくする（runInstall の中）
    installApp(id);
  } else if (pl.part == updplan::PartSrc::Sd) {
    sdBoot(id, false);   // SD から本体へ写すだけ（起動しない）
  } else if (pl.writeSd) {
    String err = writeSdCopy(id);
    if (err.isEmpty()) setResult(true, tx::kResSdCopyTitle, tf(tx::kResSdCopiedFmt, nameOfId(id).c_str(), slots[actSlot(id)].ver.c_str()));
    else setResult(false, tx::kResSdCopyFailed, err);
    pendingBoot = -1;
    go(Screen::Result);
  } else {
    syncManual(id);   // 素材だけ古い
  }
}

#if defined(M5OS)
void removeApp(const String &id) {
  std::vector<appstore::App> v;
  bool sdOk;
  appstore::scanAll(v, sdOk);
  int n = 0;
  for (auto &a : v)
    if (a.id == id.c_str() && appstore::remove(a)) n++;   // 素材（data/）は残す
  ledger::remove(ledger::offKey(id).c_str());
  lastInstallMsg = "removed " + id;
  rescanSd();
  scanSlots();
  if (n) setResult(true, tx::kResDeleted, tf(tx::kResDeletedFmt, nameOfId(id).c_str()));
  else setResult(false, tx::kResDeleted, "消せませんでした");
  pendingBoot = -1;
  go(Screen::Result);
}
#else
void removeApp(const String &id) {
  String why = batteryRefusal();
  if (why.length()) { setNotice(why, true); go(Screen::Detail); return; }
  ptable::Layout cur;
  if (!readLayout(cur)) { setNotice(tx::kNtTableRead, true); go(Screen::Detail); return; }
  ptable::Layout next = cur;
  std::vector<uint32_t> offs;
  for (auto &s : slots)
    if (s.valid && s.id == id) offs.push_back(s.off);
  for (uint32_t o : offs) {
    ptable::Plan p = ptable::planRemove(next, o);
    if (p.kind != ptable::Kind::Failed) next = p.next;
  }
  for (uint32_t o : offs) { ledger::put(ledger::partKey(o).c_str(), ""); ledger::remove(confirmKey(o).c_str()); }
  ledger::remove(ledger::offKey(id).c_str());
  ledger::remove(ledger::actKey(id).c_str());
  String nm = nameOfId(id);
  ledger::put("res", String("1|") + tx::kResDeleted + "|" + tf(tx::kResDeletedFmt, nm.c_str()) + "|-1");
  lastInstallMsg = "removed " + id;
  if (!applyTable(cur, next, true)) {
    ledger::remove("res");
    for (auto &s : slots) if (s.valid && s.id == id) installer::invalidate(s.off);
    scanSlots();
    setNotice(tx::kNtTableWriteFail, true);
    go(Screen::Home);
  }
}
#endif

// ------------------------------------------------------------ ランチャー自身のアップデート（自己更新・design.md 19 章）
// 純粋な判断は selfupd.h（host 試験）。ここは flash・otadata・NVS を触る側。記録は cdlaunch の "su"、試験の止める段は "sus"。
#if defined(M5OS)
bool selfRecLoad(selfupd::Rec &r) { r = selfupd::Rec(); return false; }
#else
bool selfRecLoad(selfupd::Rec &r) {
  std::string v = ledger::get("su").c_str();
  if (v.empty()) { r = selfupd::Rec(); return false; }
  if (!selfupd::decode(v, r)) { logErr("self: 読めない記録を捨てます"); ledger::remove("su"); return false; }
  return true;
}
#endif
void selfRecSave(const selfupd::Rec &r) {
  if (r.ph == selfupd::Phase::Idle) ledger::remove("su");
  else ledger::put("su", String(selfupd::encode(r).c_str()));
  Serial.printf("[self] rec %s\n", selfupd::phaseName(r.ph));
}
selfupd::Stop selfStop() { return selfupd::parseStop(ledger::get("sus").c_str()); }
// 試験の「ここで止める」: 電源が切れたのと同じく、後始末をせずに再起動する（1 回だけ）
void selfMaybeStop(selfupd::Stop at) {
  if (selfStop() != at) return;
  ledger::remove("sus");
  Serial.printf("[self] stop-after %s: restarting now (simulated power cut)\n", selfupd::stopName(at));
  Serial.flush();
  delay(50);
  esp_restart();
}
const esp_partition_t *factoryPart() { return esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, nullptr); }
selfupd::Running selfRunning(const selfupd::Rec &r) {
  const esp_partition_t *run = esp_ota_get_running_partition();
  if (!run) return selfupd::Running::Other;
  if (run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY) return selfupd::Running::Factory;
  if (r.ph != selfupd::Phase::Idle && run->address == r.off) return selfupd::Running::Staging;
  return selfupd::Running::Other;
}
const esp_partition_t *stagingPart(const selfupd::Rec &r) {   // 写しの面（今の区画表に ota として載っているもの）
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  const esp_partition_t *hit = nullptr;
  for (; it; it = esp_partition_next(it)) {
    const esp_partition_t *p = esp_partition_get(it);
    if (p->address == r.off && p->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN && p->subtype <= ESP_PARTITION_SUBTYPE_APP_OTA_MAX && p->size >= r.size) hit = p;
  }
  esp_partition_iterator_release(it);
  return hit;
}
// flash の [off, off+size) の像を調べる（sha256・見出し・印）
selfupd::ImageInfo selfImageAt(uint32_t off, uint32_t size) {
  selfupd::ImageInfo im;
  im.size = size;
  im.sha = installer::flashSha(off, size).c_str();
  uint8_t h[24];
  if (ptflash::rawRead(off, h, sizeof(h))) selfupd::readHeader(h, im.chip, im.hashAppended);
  auto rd = [&](uint32_t o, uint8_t *b, size_t n) { return ptflash::rawRead(off + o, b, n); };
  im.imgLen = image::length(rd, size);
  im.markFound = selfupd::findMark(rd, size, im.mark);
  return im;
}
selfupd::Offer offerOf(const selfupd::Rec &r) {
  selfupd::Offer o;
  o.version = r.ver;
  o.sha256 = r.sha;
  o.size = r.size;
  return o;
}
String rejectText(selfupd::Reject j) {
  using selfupd::Reject;
  switch (j) {
    case Reject::Ok: return "";
    case Reject::BadOffer: return tx::kRjBadOffer;
    case Reject::TooLarge: return tx::kRjTooLarge;
    case Reject::TooSmall: return tx::kRjTooSmall;
    case Reject::NotNewer: return tx::kRjNotNewer;
    case Reject::ShaMismatch: return tx::kRjSha;
    case Reject::NotImage:
    case Reject::NoHash:
    case Reject::WrongChip: return tx::kRjNotImage;
    case Reject::NoMark: return tx::kRjNoMark;
    case Reject::WrongBoard: return tx::kRjBoard;
    case Reject::WrongVersion: return tx::kRjVersion;
  }
  return tx::kRjNotImage;
}
// 失敗の結果の画面。USB シリアルの selfupdate run は lastInstallMsg（画面の文＋detail）を ERR の後に出す
void selfFailTitled(const String &title, const String &text, const String &detail = "") {
  lastInstallMsg = "selfupdate failed: " + text + (detail.length() ? " (" + detail + ")" : String(""));
  logErr(lastInstallMsg);
  setResult(false, title, text);
  pendingBoot = -1;
  go(Screen::Result);
}
void selfFail(const String &why, const String &detail = "") { selfFailTitled(tx::kResSelfFailed, tf(tx::kResSelfFailFmt, LAUNCHER_VERSION, why.c_str()), detail); }
void selfProgressCb(float f) {
  static int lastPct = -1;
  int pct = (int)(f * 100);
  if (pct == lastPct || (pct % 2)) return;
  lastPct = pct;
  showProgress(tx::kPgSelfDownload, tx::kPgKeepPower, f);
}

// 利用者が選んだ（factory で動く）。写しの面へ取り寄せて照合し、表に載せて（または空の面を借りて）再起動する。
// 続き（写しへの切り替え・factory への書き込み・片づけ）は起動のたびの selfUpdateOnBoot が行う。
#if defined(M5OS)
struct OsSelf {
  esp_ota_handle_t h;
  const esp_partition_t *part;
  mbedtls_sha256_context sha;
  size_t got, total;
  int lastPct;
  bool fail;
};
bool osSelfSink(const uint8_t *b, size_t n, void *u) {
  OsSelf *d = (OsSelf *)u;
  if (d->got + n > d->part->size || esp_ota_write(d->h, b, n) != ESP_OK) { d->fail = true; return false; }
  mbedtls_sha256_update(&d->sha, b, n);
  d->got += n;
  int pct = d->total ? (int)(d->got * 100 / d->total) : 0;
  if (pct != d->lastPct && pct % 4 == 0) { d->lastPct = pct; selfProgressCb((float)d->got / max((size_t)1, d->total)); }
  return true;
}
bool osFindMark(const esp_partition_t *p, uint32_t len, const char *mark) {
  PSBUF(buf, 4096 + 64);
  const size_t m = strlen(mark);
  size_t carry = 0;
  for (uint32_t o = 0; o < len; o += 4096) {
    size_t n = min((uint32_t)4096, len - o);
    if (esp_partition_read(p, o, buf + carry, n) != ESP_OK) return false;
    size_t total = carry + n;
    if (total >= m && memmem(buf, total, mark, m)) return true;
    carry = min(m - 1, total);
    memmove(buf, buf + total - carry, carry);
  }
  return false;
}
void selfUpdateRun(bool force, selfupd::Stop) {
  if (selfKnown != 1) { selfFail(tx::kNtSelfNone); return; }
  if (!force && !selfNewer()) { selfFail(tx::kNtSelfLatest); return; }
  String why = batteryRefusal();
  if (why.length()) { selfFail(why); return; }
  const esp_partition_t *part = esp_ota_get_next_update_partition(nullptr);
  if (!part || selfOffer.size == 0 || selfOffer.size > part->size) { selfFail(tx::kRjNotImage); return; }
  if (!connectWifi()) return;
  showProgress(tx::kPgSelfDownload, tx::kPgKeepPower, 0);
  OsSelf d{};
  d.part = part;
  d.total = selfOffer.size;
  d.lastPct = -1;
  String err;
  if (esp_ota_begin(part, selfOffer.size, &d.h) != ESP_OK) err = "書き込みを始められません";
  if (err.isEmpty()) {
    mbedtls_sha256_init(&d.sha);
    mbedtls_sha256_starts(&d.sha, 0);
    ctl::GetResult g = ctl::urlGet(cfg, ctl::launcherBinUrl(cfg, selfOffer), osSelfSink, &d, 20000);
    uint8_t dg[32];
    mbedtls_sha256_finish(&d.sha, dg);
    mbedtls_sha256_free(&d.sha);
    if (!g.complete) err = d.fail ? String("書き込みに失敗しました") : (g.err.length() ? g.err : String("受信に失敗しました"));
    else if (d.got != selfOffer.size) err = "大きさが違います";
    else if (appstore::hex(dg) != selfOffer.sha256) err = "sha256 が一致しません";
    if (err.isEmpty() && esp_ota_end(d.h) != ESP_OK) err = "像が正しくありません";
    else if (!err.isEmpty()) esp_ota_abort(d.h);
  }
  ctl::wifiOff();
  if (err.isEmpty() && !osFindMark(part, selfOffer.size, OS_MARK_PREFIX)) err = "この機種の M5OS の像ではありません";
  if (err.isEmpty() && esp_ota_set_boot_partition(part) != ESP_OK) err = "起動先を変えられません";
  if (!err.isEmpty()) { lastInstallMsg = "selfupdate failed: " + err; logErr(lastInstallMsg); selfFail(err); return; }
  Serial.printf("[os] self update %s -> 0x%06X, restarting\n", selfOffer.version.c_str(), (unsigned)part->address);
  delay(200);
  esp_restart();
}
#else
void selfUpdateRun(bool force, selfupd::Stop stop) {
  selfupd::Rec cur;
  if (selfRecLoad(cur) || selfRunning(cur) != selfupd::Running::Factory) { selfFail(tx::kSelfNotFactory); return; }
  const esp_partition_t *fac = factoryPart();
  if (!fac) { selfFail(tx::kRjNotImage); return; }
  selfupd::Offer o;
  o.version = selfOffer.version.c_str();
  o.sha256 = selfOffer.sha256.c_str();
  o.board = selfOffer.board.c_str();
  o.size = selfOffer.size;
  if (selfKnown != 1) { selfFail(tx::kNtSelfNone); return; }
  selfupd::Reject rj = selfupd::checkOffer(o, LAUNCHER_BOARD, LAUNCHER_VERSION, fac->size, force);
  if (rj != selfupd::Reject::Ok) { selfFail(rejectText(rj)); return; }
  String why = batteryRefusal();
  if (why.length()) { selfFail(why); return; }
  ptable::Layout lay;
  if (!readLayout(lay)) { selfFail(tx::kNtTableRead); return; }
  // 写しの面の場所は、アプリの導入と同じ部品で決める（instplan.h）: 中身の無い面は空きとして数える → 足りなければ（SD のある機種）
  // SD に元があるアプリを古い順に空ける → それでも入らなければ「次のどれかを削除すると入ります」。写しはどのアプリでもない（id は空・今の面なし）
  instplan::Decision dec = instplan::decide(lay, planSlots(""), -1, o.size, board::kHasSd, 0);   // 写しは一時の物: 余裕 0%（64KB へ切り上げるだけ）
  ptable::Plan &plan = dec.plan;
  String evicted;
  for (uint32_t v : dec.victims) {
    int k = slotByOff(v);
    evicted += (evicted.length() ? "、" : "") + (k >= 0 ? nameOfId(slots[k].id) : String("?"));
  }
  String space = String("need=") + plan.need + " free=" + plan.freeTotal + " largest=" + plan.freeLargest;
  if (plan.kind != ptable::Kind::NewPart) {
    selfFailTitled(tx::kResNoSpace, noSpaceText(plan, tx::kSelfName), space);
    return;
  }
  std::string unsafe;
  if (!instplan::safe(lay, dec, unsafe)) { selfFail(unsafe.c_str()); return; }
  if (!dec.moves.empty()) {   // 写しを置く連続の空きが無い: 先にアプリを詰め直す。終わったら再起動して、もう一度行ってもらう
    Serial.printf("[self] needs compaction: %u moves\n", (unsigned)dec.moves.size());
    if (!runCompaction(lay, dec.reclaimed, dec.moves, tx::kThenSelf)) return;
  }
  if (!dec.victims.empty()) Serial.printf("[lru] make room for launcher: %u apps (%s)\n", (unsigned)dec.victims.size(), evicted.c_str());
  if (!dec.reclaimed.empty()) Serial.printf("[plan] empty partitions counted as free: %u\n", (unsigned)dec.reclaimed.size());
  selfupd::Rec r;
  r.ph = selfupd::Phase::Staged;
  r.size = o.size;
  r.sha = o.sha256;
  r.ver = o.version;
  r.from = LAUNCHER_VERSION;
  r.off = plan.off;
  r.part = plan.size;
  r.tmp = true;   // 写しは必ず新しい区画（終わったら表から外す）
  if (!connectWifi()) { selfFail(noticeErr.length() ? noticeErr : String(tx::kNtWifiFail)); return; }
  if (stop != selfupd::Stop::None) ledger::put("sus", selfupd::stopName(stop));
  else ledger::remove("sus");
  Serial.printf("[self] staging off=0x%06X part=0x%06X size=%u ver=%s %s\n", (unsigned)r.off, (unsigned)r.part, (unsigned)r.size, r.ver.c_str(), space.c_str());
  selfRecSave(r);   // 書く前に記録（途中で切れたら、次の起動で取りやめる）
  if (evicted.length()) ledger::put("sue", evicted); else ledger::remove("sue");   // 結果の画面に出す「外したアプリ」
  ledger::put(ledger::partKey(r.off).c_str(), "");
  ledger::remove(ledger::shaKey(r.off).c_str());
  ledger::remove(confirmKey(r.off).c_str());
  showProgress(tx::kPgSelfDownload, tx::kPgKeepPower, 0);
  String err = installer::install(ctl::launcherBinUrl(cfg, selfOffer), cfg.key, r.off, r.part, r.size, selfOffer.sha256, selfProgressCb);
  sendDiag();
  ctl::wifiOff();
  if (err.isEmpty()) {
    showProgress(tx::kPgSelfVerify, tx::kPgKeepPower);
    rj = selfupd::checkImage(o, selfImageAt(r.off, r.size), LAUNCHER_BOARD);
    if (rj != selfupd::Reject::Ok) {
      installer::invalidate(r.off);
      err = rejectText(rj);
      Serial.printf("[self] image rejected: %s\n", selfupd::rejectName(rj));
    }
  }
  if (!err.isEmpty()) {
    selfRecSave(selfupd::Rec());
    ledger::remove("sus");
    ledger::remove("sue");
    selfFail(err);
    return;
  }
  selfMaybeStop(selfupd::Stop::Download);
  // 空けた面・空きへ戻した中身の無い面の台帳を片づけ、写しの区画を表に載せて再起動（戻らない）。続きは selfUpdateOnBoot
  forgetSlots(dec.victims);
  forgetSlots(dec.reclaimed);
  if (!applyTable(lay, plan.next, false)) {
    installer::invalidate(r.off);
    selfRecSave(selfupd::Rec());
    ledger::remove("sus");
    selfFail(tx::kResTableFailed);
  }
}
#endif

// setup の最初（画面・電源の部品の前）。写しで動いているときだけ、起動の回数を数えて、落ち続けるなら factory へ戻す
#if defined(M5OS)
void selfUpdateEarly() {}
#else
void selfUpdateEarly() {
  selfupd::Rec r;
  if (!selfRecLoad(r)) return;
  selfupd::Step e = selfupd::early(r, selfRunning(r));
  if (e.next.ph != r.ph || e.next.boots != r.boots) selfRecSave(e.next);
  if (e.act == selfupd::Act::BootFactory) {
    ptflash::eraseOtadata();
    esp_restart();
  }
  if (selfRunning(r) == selfupd::Running::Staging && r.ph == selfupd::Phase::Trial) selfMaybeStop(selfupd::Stop::Trial);
}
#endif

// 写しで動く: factory へ写して照合する。成功なら true
bool selfCopyToFactory(const selfupd::Rec &r) {
  const esp_partition_t *fac = factoryPart();
  if (!fac || r.size > fac->size) return false;
  installer::Writer w;
  String e = w.begin(fac->address, fac->size, r.size);
  if (!e.isEmpty()) { logErr("self copy: " + e); return false; }
  static uint8_t buf[4096];
  int lastPct = -1;
  bool half = false;
  for (uint32_t p = 0; p < r.size && w.ok(); p += sizeof(buf)) {
    size_t n = min((uint32_t)sizeof(buf), r.size - p);
    if (!ptflash::rawRead(r.off + p, buf, n)) { w.abort("read"); return false; }
    w.feed(buf, n);
    int pct = (int)(w.frac() * 100);
    if (pct != lastPct && pct % 4 == 0) { lastPct = pct; showProgress(tx::kPgSelfCopy, tx::kPgKeepPower, w.frac()); }
    if (!half && p >= r.size / 2) { half = true; selfMaybeStop(selfupd::Stop::Half); }
  }
  e = w.finish(String(r.sha.c_str()));
  if (!e.isEmpty()) { logErr("self copy: " + e); return false; }
  return true;
}

// 起動のたび（画面を用意した後・区画を読む前）。記録があれば続きを行う。多くの場合は再起動して戻らない
#if defined(M5OS)
void selfUpdateOnBoot() {}
#else
void selfUpdateOnBoot() {
  selfupd::Rec r;
  if (!selfRecLoad(r)) return;
  Serial.printf("[self] resume phase=%s off=0x%06X ver=%s tries=%u boots=%u\n", selfupd::phaseName(r.ph), (unsigned)r.off, r.ver.c_str(), r.tries, r.boots);
  for (;;) {
    selfupd::Facts f;
    f.running = selfRunning(r);
    const esp_partition_t *stg = stagingPart(r);
    f.inTable = stg != nullptr;
    f.powerOk = batteryRefusal().isEmpty();
    if (f.running == selfupd::Running::Factory) {
      showProgress(tx::kPgSelfVerify, tx::kPgKeepPower);
      cpuFast();
      if (f.inTable) f.stagingOk = selfupd::checkImage(offerOf(r), selfImageAt(r.off, r.size), LAUNCHER_BOARD) == selfupd::Reject::Ok;
      const esp_partition_t *fac = factoryPart();
      f.factoryNew = fac && r.size <= fac->size && installer::flashSha(fac->address, r.size) == String(r.sha.c_str());
      cpuSlow();
    }
    selfupd::Step s = selfupd::decide(r, f);
    Serial.printf("[self] running=%d inTable=%d stagingOk=%d factoryNew=%d power=%d -> %s\n", (int)f.running, f.inTable, f.stagingOk, f.factoryNew, f.powerOk, selfupd::actName(s.act));
    switch (s.act) {
      case selfupd::Act::None: return;
      case selfupd::Act::Forget: {
        selfRecSave(selfupd::Rec());
        ledger::remove("sus");
        String ev = ledger::get("sue");   // 空けたアプリは、写しを書き始めた時点で消えている（SD から入れ直せる）
        ledger::remove("sue");
        ledger::put("res", String("0|") + tx::kResSelfFailed + "|" + tf(tx::kResSelfFailFmt, LAUNCHER_VERSION, tx::kSelfInterrupted) +
                               (ev.length() ? tf(tx::kResEvictedFmt, ev.c_str()) : String("")) + "|-1");
        return;
      }
      case selfupd::Act::Finish: {
        if (f.inTable && !r.tmp) installer::invalidate(r.off);   // 借りた面は空へ戻す（表には残す）
        selfRecSave(selfupd::Rec());
        ledger::remove("sus");
        String body = s.ok ? tf(tx::kResSelfOkFmt, LAUNCHER_VERSION) : tf(tx::kResSelfFailFmt, LAUNCHER_VERSION, tx::kSelfAborted);
        String ev = ledger::get("sue");
        if (ev.length()) body += tf(tx::kResEvictedFmt, ev.c_str());
        ledger::remove("sue");
        ledger::put("res", String(s.ok ? "1|" : "0|") + (s.ok ? tx::kResSelfOk : tx::kResSelfFailed) + "|" + body + "|-1");
        lastInstallMsg = s.ok ? String("selfupdate ok ") + LAUNCHER_VERSION : String("selfupdate aborted");
        return;
      }
      case selfupd::Act::SwitchToStaging: {
        selfRecSave(s.next);
        esp_err_t er = stg ? esp_ota_set_boot_partition(stg) : ESP_ERR_NOT_FOUND;
        if (er != ESP_OK) {
          logErr(String("self: set boot failed ") + er);
          r = s.next;
          r.ph = selfupd::Phase::Abort;
          r.fail = true;
          selfRecSave(r);
          continue;   // 片づけへ
        }
        Serial.println("[self] boot -> staging copy");
        delay(100);
        esp_restart();
      }
      case selfupd::Act::Cleanup: {
        selfRecSave(s.next);
        installer::invalidate(r.off);
        ptable::Layout lay;
        if (readLayout(lay)) applyTable(lay, ptable::withoutApp(lay, r.off), false);   // 成功すると再起動（戻らない）
        logErr("self: 写しの区画を外せませんでした（次の起動でやり直します）");
        return;
      }
      case selfupd::Act::WaitPower: {
        // 写しで動いている。factory は書きかけかもしれないので、充電されるまでここで待つ（アプリは起動しない）
        int pct = batteryPct();
        showProgress(tx::kPgSelfWait, tf(tx::kPgSelfWaitFmt, pct));
        delay(2000);
        continue;
      }
      case selfupd::Act::CopyToFactory:
        selfRecSave(s.next);
        esp_ota_mark_app_valid_cancel_rollback();   // 新しい版はここまで動いた。bootloader に「戻さない」と知らせてから factory を消す
        for (;;) {
          if (selfCopyToFactory(s.next)) break;
          logErr("self: factory への書き込みをやり直します");
          delay(1000);
        }
        selfMaybeStop(selfupd::Stop::Copied);
        r = s.next;
        r.ph = selfupd::Phase::Clean;
        selfRecSave(r);
        selfMaybeStop(selfupd::Stop::Clean);
        ptflash::eraseOtadata();
        Serial.println("[self] factory written: boot -> factory");
        delay(100);
        esp_restart();
      case selfupd::Act::BootFactory:
        selfRecSave(s.next);
        ptflash::eraseOtadata();
        esp_restart();
    }
    return;
  }
}
#endif

// 初回（旧版の 3 面の表）の移し替え: 入っているアプリの中身は動かさず、区画を「中身＋余裕」へ縮め、空の区画は表から外す。
// 電池 50% 以上か充電中のときだけ。冪等（途中で電源が切れても、次の起動で同じ表になる）。
#if defined(M5OS)
void maybeMigrate() {}
#else
void maybeMigrate() {
  if (!board::kMigrateV1) return;
  if (ledger::getU("ptv") >= 2) return;
  ptable::Layout cur;
  if (!readLayout(cur)) return;
  std::map<uint32_t, uint32_t> len;
  // 画像として読めない（見出しが特殊）けれど記述は読めるものは、縮めず残す。外すのは画像ではない（先頭が 0xE9 でない）区画だけ
  for (auto &s : slots) len[s.off] = s.valid ? (s.imgLen ? s.imgLen : s.size) : 0;
  ptable::Layout next = ptable::planMigrate(cur, len);
  if (ptable::sameApps(cur, next) && !cur.droppedStorage) { ledger::putU("ptv", 2); return; }
  if (batteryRefusal().length()) { Serial.println("[pt] migrate postponed: battery"); setNotice(tx::kNtMigrateLater); return; }
  Serial.println("[pt] migrating partition table (v1 -> v2)");
  ledger::putU("ptv", 2);   // 失敗しても再試行しない（表が変わらなければ以後は元のまま動く）。書けたら再起動
  if (!applyTable(cur, next, false)) {
    ledger::remove("ptv");
    logErr("migrate failed");
  }
}
#endif

void serialPoll();

// マイクロ SD の /apps を読み直す（CoreS3。SD が無ければ空 = SD の行は出ない）。アプリの一覧を開くたびに呼ぶ
#if defined(M5OS)
void rescanSd() {
#if defined(BOARD_CORES3)
  std::vector<appstore::App> v;
  sdPresent = appstore::scanOne(appstore::Where::Sd, v);
  sdApps.clear();
  for (auto &a : v) sdApps.push_back(a);
  Serial.printf("[sd] card=%d apps=%u\n", sdPresent, (unsigned)sdApps.size());
#endif
}
#else
void rescanSd() {
#if defined(BOARD_CORES3)
  sdPresent = sdstore::scan(sdApps);
  Serial.printf("[sd] card=%d apps=%u\n", sdPresent, (unsigned)sdApps.size());
#endif
}
#endif

// ------------------------------------------------------------ 入力の処理
// ---- タッチの補正（design.md 22 章）。5 つの目標を 1 つずつ出し、叩いた生の座標を集める（補正はかけない）。
// 画面の他の処理は止めて、ここで M5.update() を回す。やめる: StopWatch は黄・青のどちらかのボタン、CoreS3 は画面の下の「やめる」・60 秒触らないとき。
bool touchCalCollect() {
  touchcal::Pt tg[touchcal::kN], raw[touchcal::kN];
  touchcal::targets(B.round, B.w, B.h, tg);
  const bool cancelBox = !board::kHasButtons;
  const std::string cancel = board::kHasButtons ? tx::kTcCancelKeys : tx::kTcCancelTouch;
  cpuFast();
  M5.update();
  for (uint32_t t0 = millis(); M5.Touch.getCount() > 0 && millis() - t0 < 3000;) { M5.update(); delay(10); }   // メニューを押した指が離れるのを待つ
  bool ok = true;
  for (int i = 0; i < touchcal::kN && ok; i++) {
    std::string step = S(tf(tx::kTcStepFmt, i + 1, touchcal::kN));
    auto fn = [&](bool) { return draw::touchTarget(cv, B, (int)tg[i].x, (int)tg[i].y, step, tx::kTcPrompt, cancel, cancelBox); };
    if (strip) paint(0, 0, B.w, B.h, [&] { fn(false); });
    else pushDirty(fn(false));
    bool pressed = false;
    float lx = 0, ly = 0;
    uint32_t tStart = millis();
    for (;;) {
      M5.update();
      if (board::kHasButtons && (M5.BtnA.wasPressed() || M5.BtnB.wasPressed())) { ok = false; break; }
      if (millis() - tStart > 60000) { ok = false; break; }
      auto t = M5.Touch.getDetail();
      if (t.wasPressed()) pressed = true;
      if (pressed && t.isPressed()) { lx = t.x; ly = t.y; }
      if (pressed && t.wasReleased()) {
        ui::Rect c = draw::touchCancelRect(B);
        if (cancelBox && lx >= c.x && lx < c.x + c.w && ly >= c.y && ly < c.y + c.h) { ok = false; break; }
        raw[i] = {lx, ly};
        break;
      }
      delay(5);
    }
    delay(120);   // 次の目標へ。続けて叩いた指の跳ね返りを拾わない
  }
  lastAct = millis();
  cpuSlow();
  if (ok) tcRes = touchcal::solve(tg, raw, touchcal::kN);
  return ok;
}
void touchCalStart() {
  if (touchCalCollect()) go(Screen::TouchCalResult);
  else { setNotice(tx::kNtTcQuit); go(Screen::TouchCal); }
}

void doBack() {
  setNotice("");
  switch (screen) {
    case Screen::Clock: break;
    case Screen::Home: if (board::kHasClockFace) go(Screen::Clock); break;
    case Screen::Detail: go(Screen::Home); break;
    case Screen::Menu: go(Screen::Home); break;
    case Screen::Diag: go(Screen::Menu); break;
    case Screen::Confirm: go(Screen::Detail); break;
    case Screen::ConfirmBoot: bootTarget = -1; go(Screen::Detail); break;
    case Screen::ConfirmSelf: go(Screen::Menu); break;
    case Screen::ConfirmSync: ctl::wifiOff(); go(Screen::Detail); break;
    case Screen::Result: pendingBoot = -1; go(Screen::Home); break;
    case Screen::Setup: go(Screen::Menu); break;
    case Screen::TouchCal: go(Screen::Menu); break;
    case Screen::TouchCalResult: go(Screen::TouchCal); break;
  }
}

void dispatch(int id) {
  if (id >= B_ROW0) {
    int i = id - B_ROW0;
    if (i < (int)rows.size()) { detailId = rows[i].id; setNotice(""); go(Screen::Detail); }
    return;
  }
  Row *r = (screen == Screen::Detail) ? findRow(detailId) : nullptr;
  switch (id) {
    case B_BACK: doBack(); break;
    case B_TO_APPS: if (sdPresent) rescanSd(); go(Screen::Home); break;   // カードが入っていたときだけ読み直す（無いときは画面のちらつきを避ける。入れたら メニュー > SD カードを再読み込み）
    case M_OPEN: setNotice(""); go(Screen::Menu); break;
    case B_BOOT:
      // 起動は 1 つ: 手元の最新で（SD の方が新しいときだけ SD から本体へ写す。それ以外は本体のまま・SD は書かない）
      if (r) {
        if (r->boot == updplan::Boot::FromSd && board::kHasSd) {
#if defined(M5OS)
          if (!syncLaunchPromptId(r->id, appstore::Where::Sd))
#endif
          sdBoot(r->id);
        }
        else if (r->act >= 0) launchSlot(r->act);
      }
      break;
#if defined(M5OS)
    case B_NETBOOT:
      if (r && r->cat) {
        String ne;
        if (!osLaunchNet(*r->cat, -1, ne)) { setNotice(ne, true); redraw(); }   // 成功したら再起動して戻らない
      }
      break;
    case M_NETCACHE: ledger::putU("netcache", ledger::getU("netcache", 1) ? 0 : 1); redraw(); break;
#endif
    case B_SYNC: syncManual(detailId); break;
    case C_SYNCGO: syncGo(); break;
    case C_SYNCSKIP: ctl::wifiOff(); if (sy.slot < 0) sdBoot(sy.id); else launchSlot(sy.slot, false); break;
    case C_BOOTGO:
      if (bootTarget >= 0 && bootTarget < (int)slots.size()) {
        ledger::put(confirmKey(slots[bootTarget].off).c_str(), "1");   // この区画では、もう聞かない
        bootSlot(bootTarget);
      }
      break;
    case B_INSTALL: if (r) { String i2 = r->id; updateApp(i2); if (screen == Screen::Detail) redraw(); } break;
    case B_DEL: go(Screen::Confirm); break;   // 削除は確認の画面を挟む（既定のフォーカスは「キャンセル」）
    case C_DELDO: removeApp(detailId); break;
    case M_SETUP: go(Screen::Setup); break;
    case M_REFRESH: refreshCatalog(); go(Screen::Home); break;
    case M_TIME: {
      String how;
      bool ok = connectWifi() && syncTime(how);
      if (ok) setNotice(tf(tx::kNtTimeOkFmt, how.c_str()));
      else if (noticeErr.isEmpty()) setNotice(tx::kNtTimeFail, true);
      ctl::wifiOff();
      redraw();
      break;
    }
    case M_TOUCH: setNotice(""); go(Screen::TouchCal); break;
    case C_TCSTART: touchCalStart(); break;
    case C_TCSAVE:
      if (tcRes.why == touchcal::Why::Ok && touchstore::save(tcRes.cal)) setNotice(tx::kNtTcSaved);
      else setNotice(tx::kNtTcSaveFail, true);
      go(Screen::TouchCal);
      break;
    case C_TCRESET:
      if (touchstore::clear()) setNotice(tx::kNtTcCleared);
      else setNotice(tx::kNtTcSaveFail, true);
      redraw();
      break;
    case M_AUTO: cfg.autoStart = !cfg.autoStart; store::setAuto(cfg.autoStart); redraw(); break;
    case M_SDSCAN:
      showProgress(tx::kPgSdRead, "");
      rescanSd();
      setNotice(!sdPresent ? String(tx::kNtSdNotFound) : tf(tx::kNtSdCountFmt, (int)sdApps.size()), !sdPresent);
      redraw();
      break;
    case M_DIAG: setNotice(""); refreshFree(); go(Screen::Diag); break;
    case M_SELF:
      if (selfNewer()) { setNotice(""); go(Screen::ConfirmSelf); break; }
      if (connectWifi()) { checkLauncher(); ctl::wifiOff(); }
      if (selfNewer()) go(Screen::ConfirmSelf);
      else redraw();
      break;
    case C_SELFGO: selfUpdateRun(false, selfupd::Stop::None); break;
    case M_SENDDIAG: {
      bool ok = connectWifi() && sendDiag();
      if (ok) setNotice(tx::kNtDiagSent);
      else if (noticeErr.isEmpty()) setNotice(tx::kNtDiagFail, true);
      ctl::wifiOff();
      redraw();
      break;
    }
#if defined(M5OS)
    case R_BOOT: if (pendingBoot >= 0 && pendingBootId.length()) osLaunch(pendingBootId, pendingBootWhere); break;
#else
    case R_BOOT: if (pendingBoot >= 0) { int k = slotByOff(pendingBoot); if (k >= 0) launchSlot(k); } break;
#endif
    default: break;
  }
}

void activateItem(int idx) {
  const Item *it = idx < (int)view.items.size() ? &view.items[idx] : (view.pinned && idx == (int)view.items.size() ? &view.pin : nullptr);
  if (!it || !it->en || it->info) return;
  hapticTick();
  dispatch(it->id);
}

// ---- ホーム（アイコン）
constexpr uint32_t kSlideMs = 170;   // カルーセルが 1 つ滑る時間
void homeOpen(int i) {   // アイコンを開く: アプリは詳細へ、歯車はメニューへ
  if (i < 0 || i >= (int)view.tiles.size()) return;
  hapticTick();
  if (view.tiles[i].menu) dispatch(M_OPEN);
  else dispatch(B_ROW0 + i);
}
void homeMove(int dir) {   // カルーセルの選択を動かす（滑る動きを始める。動きの途中なら続きから）
  int n = (int)view.tiles.size();
  if (n <= 1 || dir == 0) return;
  float sh = 0;
  home.focus = ui::carouselMove(n, home.focus, dir, sh);
  animFrom = sh == 0 ? 0 : sh + home.shift;
  if (animFrom > 2) animFrom = 2;
  if (animFrom < -2) animFrom = -2;
  home.shift = animFrom;
  animT0 = millis();
  animating = animFrom != 0;
  renderHome(draw::kIcons | draw::kLabel);   // 名前と状態は先に切り替える。この後のコマはアイコンの帯だけ
}
void homePage(int dir) {
  int pages = ui::gridPages((int)view.tiles.size());
  int p = min(max(home.page + dir, 0), pages - 1);
  if (p == home.page) return;
  home.page = p;
  render();
}
void homeInput(const ui::Input &in) {
  using ui::Action;
  if (B.round) {   // StopWatch: カルーセル
    switch (in.a) {
      case Action::Next: homeMove(+1); break;
      case Action::Prev: homeMove(-1); break;
      case Action::Select: homeOpen(home.focus); break;
      case Action::Back: doBack(); break;
      case Action::Scroll: homeMove(in.cols ? in.cols : in.rows); break;
      case Action::Tap: {
        if (in.y < draw::kHomeTopTapY) { doBack(); break; }   // 上の時刻をタップ → 時計へ
        int k = ui::carouselHit(B, homeIcons, in.x, in.y);
        if (k >= 0 && homeIcons[k].rel == 0) homeOpen(home.focus);
        else if (k >= 0) homeMove(homeIcons[k].item - home.focus);
        else if (in.y >= 262 && in.y <= 336) homeOpen(home.focus);   // 名前のあたりも「開く」
        break;
      }
      default: break;
    }
    return;
  }
  switch (in.a) {   // CoreS3: 格子
    case Action::Next: homePage(+1); break;
    case Action::Prev: homePage(-1); break;
    case Action::Scroll: homePage(in.cols ? in.cols : in.rows); break;
    case Action::Tap: {
      int k = ui::gridHit(homeCells, in.x, in.y);
      if (k >= 0) {
        home.pressed = homeCells[k].item;   // 押した手応えを 1 コマ見せてから開く
        renderHome(0, home.pressed);
        delay(60);
        home.pressed = -1;
        homeOpen(homeCells[k].item);
      } else {
        homePage(ui::gridStripHit(B, ui::gridPages((int)view.tiles.size()), in.x, in.y));
      }
      break;
    }
    default: break;
  }
}

void handleInput(const ui::Input &in) {
  using ui::Action;
  if (in.a == Action::None) return;
  if (in.a != Action::Scroll && (notice.length() || noticeErr.length())) { setNotice(""); fullNext = true; }
  if (view.kind == draw::Kind::Home) { homeInput(in); return; }
  switch (in.a) {
    case Action::Next: { int f = nav.focus, t = nav.top; nav.move(+1, enabledVec()); renderMove(f, t); break; }
    case Action::Prev: { int f = nav.focus, t = nav.top; nav.move(-1, enabledVec()); renderMove(f, t); break; }
    case Action::Select: activateItem(nav.focus); break;
    case Action::Back: doBack(); break;
    case Action::Scroll: if (in.rows) { nav.scroll(in.rows); render(); } break;
    case Action::Tap: {
      int h = ui::hitTest(B, curCells, in.x, in.y);
      if (h >= 0) {
        nav.focus = curCells[h].item;
        activateItem(nav.focus);   // タップした行は、その場で決定
      } else if (screen == Screen::Clock) {
        dispatch(B_TO_APPS);   // 時計の面のどこを押してもホームへ
      }
      break;
    }
    default: break;
  }
}

// ------------------------------------------------------------ USB のシリアル（最小のコマンド）
void serialHelp() {
#if defined(M5OS)
  Serial.println("M5OS " LAUNCHER_VERSION " (" LAUNCHER_BOARD ")");
  Serial.println("os: apps | rescan | save list|sync|export <id>|import <id> | launch <id> [sd|flash] | files: ls/put/get/sha/rm/mkdir（/ffat/... は本体の FAT。StopWatch は全部が本体）");
#else
  Serial.println("ControlDeck launcher " LAUNCHER_VERSION);
#endif
  Serial.println("commands: ver | slots | pt | ledger | wifi | sd | diag | perf | erase <ota_N の N> | prov {json} | prov test | help");
  Serial.println("touchcal | touchcal clear   (タッチの補正の今の値を出す・消す)");
  Serial.println("compact plan | compact run   (アプリを先頭側へ詰め直す。plan は計画だけ・run は今の空きを全部まとめる)");
  Serial.println("selfupdate status | check | set <url> <size> <sha256> <version> | run [--force] [--stop-after download|trial|half|copied|clean]");
#if defined(BOARD_CORES3)
  Serial.println("sdsync <id> [--dry] | sdsync status   (素材の差分更新。--dry は差分の件数と大きさだけ)");
  Serial.println("sd files: caps | ls [-r] <dir> | put <path> <size> <crc32> | get <path> | sha <path> | rm <path> | mkdir <path> | install <id> | boot <id>");
#endif
}
void serialCommand(String line) {
  line.trim();
  if (line.isEmpty()) return;
  if (line == "ver") {
    Serial.printf("launcher %s reset=%s heap=%u psram=%u\n", LAUNCHER_VERSION, resetName(esp_reset_reason()), ESP.getFreeHeap(), ESP.getFreePsram());
#if defined(M5OS)
    Serial.printf("os run_err=%s req_seen=%d last=%s save=%s\n", osRunErr.c_str(), (int)osReqSeen, ledger::get("osl").c_str(), ledger::get("ossy").c_str());
#endif
  } else if (line == "slots") {
    for (size_t i = 0; i < slots.size(); i++)
      Serial.printf("ota_%d off=0x%06X size=0x%06X valid=%d img=%u id=%s ver=%s\n", (int)i, slots[i].off, slots[i].size, slots[i].valid, slots[i].imgLen, slots[i].id.c_str(), slots[i].ver.c_str());
  } else if (line == "pt") {
    ptable::Layout l;
    if (readLayout(l, false)) {
      Serial.print(ptable::dump(l, "partition table (flash)").c_str());
      // gaps = 区画の間のすき間だけ。free = 中身の無い面（valid=0）も空きとして数えた値（入れるときはこちらで決める）
      std::vector<uint32_t> empty;
      ptable::Layout e = instplan::reclaimEmpty(l, planSlotsBare(), -1, &empty);
      Serial.printf("free total=%u largest=%u (gaps total=%u largest=%u empty_parts=%u)\n", ptable::totalFree(e), ptable::largestFree(e), ptable::totalFree(l),
                    ptable::largestFree(l), (unsigned)empty.size());
    }
  } else if (line == "compact plan" || line == "compact run" || line == "compact") {
    bool run = line == "compact run";
    ptable::Layout l;
    if (!readLayout(l)) { Serial.println("ERR table"); return; }
    std::vector<uint32_t> empty;
    ptable::Layout base = instplan::reclaimEmpty(l, planSlotsBare(), -1, &empty);
    uint32_t total = ptable::totalFree(base);
    compact::CompactPlan cp = compact::planCompact(base, total);
    Serial.printf("[compact] free total=%u largest=%u empty_parts=%u -> %s moves=%u bytes=%u\n", total, ptable::largestFree(base), (unsigned)empty.size(),
                  cp.ok ? "ok" : "cannot merge all", (unsigned)cp.moves.size(), cp.bytes());
    for (auto &m : cp.moves) Serial.printf("[compact] move 0x%06X -> 0x%06X size 0x%X (%s)\n", m.from, m.to, m.size, compactNameAt(m.from).c_str());
    if (cp.ok) Serial.print(ptable::dump(cp.next, "after compaction (planned)").c_str());
    if (run) {
      if (!cp.ok || cp.moves.empty()) Serial.println("[compact] nothing to do");
      else runCompaction(l, empty, cp.moves, tx::kThenAgain);
    }
    Serial.println("END");
  } else if (line == "touchcal" || line == "touchcal clear") {
    if (line == "touchcal clear") Serial.println(touchstore::clear() ? "[touchcal] cleared" : "[touchcal] ERR clear");
    const touchcal::Cal &c = touchstore::current();
    Serial.printf("touchcal set=%d ax=%.5f bx=%.3f ay=%.5f by=%.3f\n", c.set, c.ax, c.bx, c.ay, c.by);
    if (screen == Screen::Menu || screen == Screen::TouchCal) redraw();
  } else if (line == "ledger") {
    Serial.printf("try=%u ok=%u lastoff=0x%X auto=%d failed=%d ptv=%u\n", ledger::getU("try"), ledger::getU("ok"), ledger::lastOff(), cfg.autoStart, failedBoot, ledger::getU("ptv"));
    for (auto &s : slots) Serial.printf("%s=%s\n", ledger::partKey(s.off).c_str(), ledger::get(ledger::partKey(s.off).c_str()).c_str());
  } else if (line.startsWith("prov ") && line != "prov test") {
    // USB からの設定の書き込み（ControlDeck が PC につながった機器へ送る）。
    // prov {"ssid":..,"pass":..,"url":..,"key":..,"name":..} 。無い項目は今の値のまま。返事は 1 行の JSON（パスワード・鍵は返さない）。
    JsonDocument d;
    if (deserializeJson(d, line.substring(5))) { Serial.println("{\"ok\":0,\"error\":\"bad json\"}"); return; }
    Cfg next = cfg;
    if (d["ssid"].is<const char *>()) next.ssid = d["ssid"].as<String>();
    if (d["pass"].is<const char *>()) next.pass = d["pass"].as<String>();
    // 予備: キーが無ければ今のまま。"ssid2":"" で予備ごと消す（pass2 も）。ssid2 があって pass2 が無ければ pass2 は空にする（古い接続先の鍵を新しい接続先へ残さない）
    if (d["ssid2"].is<const char *>()) {
      next.ssid2 = d["ssid2"].as<String>();
      next.pass2 = "";
    }
    if (d["pass2"].is<const char *>()) next.pass2 = d["pass2"].as<String>();
    if (d["url"].is<const char *>()) { String u = d["url"].as<String>(); while (u.endsWith("/")) u.remove(u.length() - 1); next.url = u; }
    if (d["key"].is<const char *>()) next.key = d["key"].as<String>();
    if (d["name"].is<const char *>() && d["name"].as<String>().length()) next.name = d["name"].as<String>().substring(0, 32);
    if (next.url.length() && !next.url.startsWith("http://") && !next.url.startsWith("https://")) { Serial.println("{\"ok\":0,\"error\":\"bad url\"}"); return; }
    cfg = next;
    store::save(cfg);
    catalogLoaded = false;
    Serial.printf("{\"ok\":1,\"ssid\":\"%s\",\"ssid2\":\"%s\",\"url\":\"%s\",\"key\":%d,\"name\":\"%s\"}\n", cfg.ssid.c_str(), cfg.ssid2.c_str(), cfg.url.c_str(), cfg.key.length() ? 1 : 0, cfg.name.c_str());
    if (screen == Screen::Menu || screen == Screen::Clock || screen == Screen::Home || screen == Screen::Setup) redraw();
  } else if (line == "prov test") {
    // 保存した Wi-Fi に実際につなぎ、ControlDeck の目録まで取れるかを確かめる（つながらない理由を返す）
    if (!cfg.wifiSet()) { Serial.println("{\"ok\":0,\"stage\":\"wifi\",\"error\":\"no ssid\"}"); return; }
    // 切断の理由（wifi_err_reason_t）を拾う: 15/204 = 鍵の交換の時間切れ（パスワード違いに多い）、202 = 認証失敗、201 = 見つからない
    static volatile int lastReason = 0;
    lastReason = 0;
    wifi_event_id_t ev = WiFi.onEvent([](arduino_event_id_t, arduino_event_info_t info) { lastReason = info.wifi_sta_disconnected.reason; },
                                      ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
    bool up = ctl::wifiConnect(cfg, 20000);
    int st = (int)WiFi.status();
    WiFi.removeEvent(ev);
    if (!up) {
      // 同じ名前の AP の数・最も強い電波・チャンネル・認証方式（パスワード違いと電波・AP の選び違いを見分ける）
      WiFi.disconnect(false);
      int n = WiFi.scanNetworks(false, false);
      int same = 0, best = -127, ch = 0, auth = -1;
      for (int i = 0; i < n; i++) if (WiFi.SSID(i) == cfg.ssid) { same++; if (WiFi.RSSI(i) > best) { best = WiFi.RSSI(i); ch = WiFi.channel(i); auth = (int)WiFi.encryptionType(i); } }
      WiFi.scanDelete();
      ctl::wifiOff();
      Serial.printf("{\"ok\":0,\"stage\":\"wifi\",\"status\":%d,\"reason\":%d,\"aps\":%d,\"rssi\":%d,\"channel\":%d,\"auth\":%d}\n", st, (int)lastReason, same, same ? best : 0, ch, auth);
      return;
    }
    String ip = WiFi.localIP().toString();
    int rssi = WiFi.RSSI();
    String err;
    int n = cfg.ready() ? ctl::fetchApps(cfg, catalog, err) : -1;
    if (n >= 0) catalogLoaded = true;
    ctl::wifiOff();
    if (n < 0) Serial.printf("{\"ok\":0,\"stage\":\"controldeck\",\"ip\":\"%s\",\"rssi\":%d,\"error\":\"%s\"}\n", ip.c_str(), rssi, cfg.ready() ? err.c_str() : "no key");
    else Serial.printf("{\"ok\":1,\"ip\":\"%s\",\"rssi\":%d,\"apps\":%d}\n", ip.c_str(), rssi, n);
  } else if (line == "wifi") {   // パスワードと鍵は出さない
    Serial.printf("ssid=%s url=%s key=%s name=%s tz=%d\n", cfg.ssid.c_str(), cfg.url.c_str(), cfg.key.length() ? "set" : "none", cfg.name.c_str(), cfg.tzMin);
  } else if (line == "sd") {
    rescanSd();
    for (auto &a : sdApps) Serial.printf("sd: id=%s name=%s ver=%s size=%u sha=%s\n", a.id.c_str(), a.name.c_str(), a.version.c_str(), a.size, a.sha256.c_str());
    Serial.printf("sd apps=%u\n", (unsigned)sdApps.size());
  } else if (line == "diag") {
    Serial.println(buildDiag());
  } else if (line == "perf") {
    // 今の画面を描く時間を出す（画面の変更の前後を比べる）。描くときと同じく CPU を 240MHz に上げて測る。
    //   screen: 全部描き直すコマ。compose = 描くだけ・push = 送るだけ・frame = 実際の 1 コマ（render）
    //   cpu: 80⇔240MHz の切り替えの時間と、80MHz のままで描いたときの compose
    //   parts: 内訳。work: 仕事の量。slide / press / minute / move / progress: 部分だけ描き直すコマ（操作の途中の 1 コマ）
    auto avg = [](uint32_t a, uint32_t b, int n) { return (unsigned)((b - a) / n); };
    cpuSlow();
    uint32_t u0 = micros();
    cpuFast();
    uint32_t u1 = micros();
    cpuSlow();
    uint32_t u2 = micros();
    compose();   // 作り置き（font・アイコン）を温める
    uint32_t u3 = micros();
    for (int i = 0; i < 3; i++) compose();
    uint32_t u4 = micros();
    cpuFast();
    fastfont::Stats f0 = fastfont::stats();
    draw::TileStats ts0 = draw::tileStats();
    uint32_t t0 = micros();
    for (int i = 0; i < 10; i++) compose();
    uint32_t t1 = micros();
    fastfont::Stats f1 = fastfont::stats();
    draw::TileStats ts1 = draw::tileStats();
    for (int i = 0; i < 10; i++) {
      if (!strip) { pushScreen(); continue; }
      for (int ys = 0; ys < B.h; ys += kStripRows) { bindStrip(ys, min(kStripRows, B.h - ys)); pushRect(0, ys, B.w, min(kStripRows, B.h - ys)); }
    }
    uint32_t t2 = micros();
    for (int i = 0; i < 10; i++) render();
    uint32_t t3 = micros();
    Serial.printf("perf screen=%d compose_us=%u push_us=%u frame_us=%u cpu_mhz=%u strip=%d\n", (int)screen, avg(t0, t1, 10), avg(t1, t2, 10), avg(t2, t3, 10),
                  (unsigned)getCpuFrequencyMhz(), strip ? kStripRows : 0);
    Serial.printf("perf cpu up_us=%u down_us=%u compose_80mhz_us=%u\n", (unsigned)(u1 - u0), (unsigned)(u2 - u1), avg(u3, u4, 3));
    // 内訳: 塗りつぶしだけ／アイコンを作り置きから写すだけ／アイコンを毎回描く／文字 1 行（帯ごとの方式では、帯 1 本＝80 行の中で測る）
    if (strip) bindStrip(0, kStripRows);
    const int py = strip ? kStripRows / 2 : B.h / 2;
    uint32_t a0 = micros();
    for (int i = 0; i < 10; i++) cv.fillScreen(draw::kBg);
    uint32_t a1 = micros();
    unsigned cached = 0, direct = 0;
    int nt = min((int)view.tiles.size(), 6), sz = B.round ? 128 : 56;
    if (nt > 0) {
      for (int i = 0; i < nt; i++) draw::tileFast(cv, B.w / 2, py, sz, view.tiles[i], B.round, sz, 0);
      uint32_t b0 = micros();
      for (int i = 0; i < nt; i++) draw::tileFast(cv, B.w / 2, py, sz, view.tiles[i], B.round, sz, 0);
      uint32_t b1 = micros();
      for (int i = 0; i < nt; i++) draw::tile(cv, B.w / 2, py, sz, view.tiles[i], B.round);
      uint32_t b2 = micros();
      cached = avg(b0, b1, nt);
      direct = avg(b1, b2, nt);
    }
    const char *sample = tx::kPgKeepPower;
    draw::text(cv, draw::f16(), draw::kFg, sample, 4, 4, lgfx::top_left);
    uint32_t c0 = micros();
    for (int i = 0; i < 10; i++) draw::text(cv, draw::f16(), draw::kFg, sample, 4, 4, lgfx::top_left);
    uint32_t c1 = micros();
    for (int i = 0; i < 10; i++) draw::text(cv, &fonts::lgfxJapanGothicP_16, draw::kFg, sample, 4, 4, lgfx::top_left);
    uint32_t c2 = micros();
    cv.setFont(draw::f16());
    uint32_t c3 = micros();
    for (int i = 0; i < 10; i++) cv.textWidth(sample);
    uint32_t c4 = micros();
    Serial.printf("perf parts fill_us=%u icon_cached_us=%u icon_direct_us=%u text_ram_us=%u text_flash_us=%u text_width_us=%u\n", avg(a0, a1, 10), cached, direct,
                  avg(c0, c1, 10), avg(c1, c2, 10), avg(c3, c4, 10));
    Serial.printf("perf work chars=%u font_walks=%u icon_renders=%u font_glyphs=%u font_ram=%u font_fallbacks=%u icons_cached=%u heap_internal=%u\n",
                  (unsigned)(f1.lookups - f0.lookups) / 10, (unsigned)(f1.walks - f0.walks), (unsigned)(ts1.renders - ts0.renders), (unsigned)f1.glyphs, (unsigned)f1.ramBytes,
                  (unsigned)f1.fallbacks, (unsigned)draw::tileCache().size(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    render();
    // 部分だけ描き直すコマ（実際の描画の関数をそのまま呼ぶ）
    if (view.kind == draw::Kind::Home) {
      if (B.round) {
        float keep = home.shift;
        while (draw::warmCarousel(view.tiles, home.focus)) {}
        uint32_t s0 = micros();
        for (int i = 0; i < 10; i++) { home.shift = (i & 1) ? 0.35f : 0.6f; renderHome(draw::kIcons); }
        uint32_t s1 = micros();
        home.shift = keep;
        Serial.printf("perf slide frame_us=%u\n", avg(s0, s1, 10));
      } else if (!view.tiles.empty() && !homeCells.empty()) {
        int item = homeCells[0].item;
        uint32_t s0 = micros();
        for (int i = 0; i < 10; i++) { home.pressed = (i & 1) ? -1 : item; renderHome(0, item); }
        uint32_t s1 = micros();
        home.pressed = -1;
        Serial.printf("perf press frame_us=%u\n", avg(s0, s1, 10));
      }
      uint32_t m0 = micros();
      for (int i = 0; i < 10; i++) renderHome(draw::kTop);
      uint32_t m1 = micros();
      Serial.printf("perf minute frame_us=%u\n", avg(m0, m1, 10));
    } else if (curCells.size() >= 2) {   // 一覧・時計: 選択が動いたコマ（2 行だけ）
      int keep = nav.focus, fa = curCells[0].item, fb = curCells[1].item;
      nav.focus = fa;
      render();
      uint32_t s0 = micros();
      for (int i = 0; i < 10; i++) { int old = nav.focus; nav.focus = old == fa ? fb : fa; renderMove(old, nav.top); }
      uint32_t s1 = micros();
      nav.focus = keep;
      Serial.printf("perf move frame_us=%u\n", avg(s0, s1, 10));
    }
    {   // 進み具合（インストール中の 1 回の更新。CPU の上げ下げを含む）
      showProgress(tx::kPgInstall, tx::kPgKeepPower, 0);
      uint32_t s0 = micros();
      for (int i = 1; i <= 10; i++) showProgress(tx::kPgInstall, tx::kPgKeepPower, i * 0.02f);
      uint32_t s1 = micros();
      Serial.printf("perf progress frame_us=%u\n", avg(s0, s1, 10));
    }
    render();   // 元の画面へ戻す
  } else if (line == "selfupdate status") {
    selfupd::Rec r;
    bool act = selfRecLoad(r);
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *fac = factoryPart();
    Serial.printf("launcher %s board=%s mark=%s\n", LAUNCHER_VERSION, LAUNCHER_BOARD, kSelfMark);
    Serial.printf("running off=0x%06X sub=0x%02X (%s)  factory off=0x%06X size=0x%06X\n", run ? (unsigned)run->address : 0, run ? run->subtype : 0,
                  act ? (selfRunning(r) == selfupd::Running::Staging ? "staging" : (selfRunning(r) == selfupd::Running::Factory ? "factory" : "other"))
                      : (run && run->subtype == ESP_PARTITION_SUBTYPE_APP_FACTORY ? "factory" : "other"),
                  fac ? (unsigned)fac->address : 0, fac ? (unsigned)fac->size : 0);
    if (act) Serial.printf("record phase=%s off=0x%06X part=0x%06X size=%u tmp=%d tries=%u boots=%u fail=%d ver=%s from=%s sha=%s\n", selfupd::phaseName(r.ph), (unsigned)r.off,
                           (unsigned)r.part, (unsigned)r.size, r.tmp, r.tries, r.boots, r.fail, r.ver.c_str(), r.from.c_str(), r.sha.c_str());
    else Serial.println("record none");
    Serial.printf("offer known=%d version=%s size=%u sha=%s url=%s newer=%d stop-after=%s\n", selfKnown, selfOffer.version.c_str(), (unsigned)selfOffer.size,
                  selfOffer.sha256.c_str(), selfOffer.url.c_str(), selfNewer(), ledger::get("sus").c_str());
  } else if (line == "selfupdate check") {
    if (!cfg.ready()) { Serial.println("ERR not provisioned"); return; }
    bool ok = connectWifi() && checkLauncher();
    ctl::wifiOff();
    if (!ok) Serial.println("ERR " + noticeErr);
    else if (selfKnown == 0) Serial.println("OK none");
    else Serial.printf("OK version=%s size=%u sha=%s url=%s newer=%d\n", selfOffer.version.c_str(), (unsigned)selfOffer.size, selfOffer.sha256.c_str(),
                       ctl::launcherBinUrl(cfg, selfOffer).c_str(), selfNewer());
    redraw();
  } else if (line.startsWith("selfupdate set ")) {   // 試験用: ControlDeck の口の代わりに、配信を手で与える（url は http の絶対の住所）
    String a = line.substring(15);
    a.trim();
    int s1 = a.indexOf(' '), s2 = a.indexOf(' ', s1 + 1), s3 = a.indexOf(' ', s2 + 1);
    if (s1 <= 0 || s2 <= s1 || s3 <= s2) { Serial.println("ERR usage: selfupdate set <url> <size> <sha256> <version>"); return; }
    ctl::LauncherOffer o;
    o.url = a.substring(0, s1);
    o.size = a.substring(s1 + 1, s2).toInt();
    o.sha256 = a.substring(s2 + 1, s3);
    o.sha256.toLowerCase();
    o.version = a.substring(s3 + 1);
    o.version.trim();
    if (o.size == 0 || o.sha256.length() != 64 || o.version.isEmpty()) { Serial.println("ERR bad offer"); return; }
    selfOffer = o;
    selfKnown = 1;
    Serial.printf("OK offer version=%s newer=%d\n", o.version.c_str(), selfNewer());
  } else if (line == "selfupdate run" || line.startsWith("selfupdate run ")) {
    bool force = line.indexOf("--force") >= 0;
    selfupd::Stop stop = selfupd::Stop::None;
    int k = line.indexOf("--stop-after ");
    if (k >= 0) {
      String st = line.substring(k + 13);
      int sp = st.indexOf(' ');
      if (sp > 0) st = st.substring(0, sp);
      stop = selfupd::parseStop(st.c_str());
      if (stop == selfupd::Stop::None) { Serial.println("ERR stage: download|trial|half|copied|clean"); return; }
    }
    Serial.println("RUNNING");
    Serial.flush();
    selfUpdateRun(force, stop);   // 成功すると再起動して戻らない
    Serial.println("ERR " + (lastInstallMsg.startsWith("selfupdate failed") ? lastInstallMsg : (noticeErr.length() ? noticeErr : String("unknown"))));
#if defined(M5OS)
  } else if (line == "apps") {   // 置き場の ELF アプリ（where id version size sha256）
    std::vector<appstore::App> v;
    bool sdOk;
    appstore::scanAll(v, sdOk);
    for (auto &a : v) Serial.printf("%s %s %s %u %s\n", a.where == appstore::Where::Sd ? "sd" : "flash", a.id.c_str(), a.version.c_str(), (unsigned)a.size, a.sha256.c_str());
    Serial.printf("END sd=%d free_flash=%llu free_sd=%llu\n", sdOk, (unsigned long long)appstore::freeBytes(appstore::Where::Flash),
                  (unsigned long long)(sdOk ? appstore::freeBytes(appstore::Where::Sd) : 0));
  } else if (savesyncrun::handleSerial(line, cfg)) {   // save list | sync | export <id> | import <id> [prev]
  } else if (line == "rescan") {
    scanSlots();
    rescanSd();
    refreshFree();
    if (screen == Screen::Home || screen == Screen::Detail) redraw();
    Serial.println("OK");
  } else if (line == "netopt" || line.startsWith("netopt ")) {   // netopt [keep=0|1] [cache=0|1]: その場起動の設定（Wi-Fi をつないだまま渡す・置き場への写し）
    int k = line.indexOf("keep=");
    if (k >= 0) ledger::putU("netkeep", line.substring(k + 5).toInt() ? 1 : 0);
    k = line.indexOf("cache=");
    if (k >= 0) ledger::putU("netcache", line.substring(k + 6).toInt() ? 1 : 0);
    Serial.printf("OK netopt keep=%u cache=%u\n", (unsigned)ledger::getU("netkeep", kNetKeepDefault), (unsigned)ledger::getU("netcache", 1));
  } else if (line.startsWith("launch ")) {   // launch <id> [sd|flash|net [keep|cut]]（既定は SD にあれば SD）
    String a = line.substring(7);
    a.trim();
    int sp = a.indexOf(' ');
    String id = sp > 0 ? a.substring(0, sp) : a;
    String wh = sp > 0 ? a.substring(sp + 1) : String("");
    if (wh == "net" || wh.startsWith("net ")) {   // launch <id> net [keep|cut]: 目録をその場で取り、置き場に書かずに ELF を取って起動する（実機の試し用）
      int keep = wh.endsWith(" keep") ? 1 : (wh.endsWith(" cut") ? 0 : -1);
      String ne;
      std::vector<ctl::App> cat;
      ctl::CatalogInfo ci;
      bool ok = cfg.ready() && connectWifi();
      int n = ok ? ctl::fetchApps(cfg, cat, ne, &ci) : -1;
      if (!ok || n < 0) { ctl::wifiOff(); Serial.println(String("ERR catalog ") + (ne.length() ? ne : noticeErr)); return; }
      const ctl::App *ca = nullptr;
      for (auto &x : cat) if (x.id == id) ca = &x;
      if (!ca) { ctl::wifiOff(); Serial.println("ERR not in catalog"); return; }
      ctl::wifiOff();   // 起動した先の OS が前回の AP（cdwfast）で速くつなぐ
      if (!osLaunchNet(*ca, keep, ne)) { Serial.println(String("ERR ") + ne); return; }
      return;
    }
    std::vector<appstore::App> v;
    bool sdOk;
    appstore::scanAll(v, sdOk);
    const appstore::App *hit = nullptr;
    for (auto &x : v)
      if (x.id == id.c_str() && (wh.isEmpty() || (wh == "sd") == (x.where == appstore::Where::Sd)) && !hit) hit = &x;
    if (!hit) { Serial.println("ERR not found"); return; }
    sdPresent = sdOk;
    Serial.println("OK launching");
    osLaunch(id, hit->where);
#if !defined(BOARD_CORES3)
  } else if (sdremote::handle(line)) {   // 本体の FAT のファイル（tools/sdctl.py と同じ命令。パスは /apps/... ）
#endif
#endif
  } else if (line.startsWith("erase ")) {
    int i = line.substring(6).toInt();
    if (i < 0 || i >= (int)slots.size()) { Serial.println("bad slot"); return; }
    installer::invalidate(slots[i].off);
    ledger::put(ledger::partKey(slots[i].off).c_str(), "");
    scanSlots();
    Serial.printf("erased ota_%d (image invalidated; its space counts as free and is reused by the next install)\n", i);
#if defined(BOARD_CORES3)
  } else if (line == "sdsync status" || line == "sdsync") {
    Serial.printf("sdsync last=%s\n", ledger::get("sylast").c_str());
    buildRows();
    for (auto &r : rows) {
      uint64_t av = syncAvailOf(r.id);
      Serial.printf("sdsync app=%s rev=%s avail=%llu\n", r.id.c_str(), sdsyncrun::knownRev(r.id).c_str(), (unsigned long long)av);
    }
    Serial.println("END");
  } else if (line.startsWith("sdsync ")) {
    String arg = line.substring(7);
    bool dry = arg.indexOf("--dry") >= 0;
    arg.replace("--dry", "");
    arg.trim();
    if (!sdsync::validId(arg.c_str())) { Serial.println("ERR id"); return; }
    if (!cfg.ready()) { Serial.println("ERR not paired"); return; }
    sy = SyncCtx();
    sy.mode = SyncMode::Manual;
    sy.id = arg;
    sy.name = arg;
    Serial.println("RUNNING");
    Serial.flush();
    SyncPlan p = syncPlan(arg, !dry);
    if (p == SyncPlan::Latest) { Serial.println("OK latest"); redraw(); return; }
    if (p != SyncPlan::Ready) {
      Serial.println("ERR " + (noticeErr.length() ? noticeErr : (notice.length() ? notice : resultLine)));
      if (screen == Screen::Result) go(Screen::Home);
      redraw();
      return;
    }
    Serial.printf("PLAN files=%u bytes=%llu body=%u dels=%u delbytes=%llu eta=%u\n", (unsigned)sy.w.files, (unsigned long long)sy.w.bytes, (unsigned)sy.w.body, (unsigned)sy.w.dels,
                  (unsigned long long)sy.w.delBytes, (unsigned)sdsync::estimateSec(sy.w.files, sy.w.bytes));
    if (dry) { Serial.println("OK dry"); redraw(); return; }
    bool ok = syncExecute(arg, false);
    String last = ledger::get("sylast");
    Serial.println((ok ? "OK " : "ERR ") + last);
    go(Screen::Home);
  } else if (line.startsWith("install ") || line.startsWith("boot ")) {
    bool inst = line.startsWith("install ");
    String id = line.substring(inst ? 8 : 5);
    id.trim();
    if (inst) rescanSd();
    buildRows();
    Row *r = findRow(id);
    if (!r) { Serial.println("ERR unknown id"); return; }
    if (inst) {
      if (!r->sd) { Serial.println("ERR not on sd"); return; }
      Serial.println("INSTALLING");
      Serial.flush();
      sdBoot(id, false);
      if (lastInstallMsg.startsWith("installed")) Serial.println("OK " + lastInstallMsg);
      else Serial.println("ERR " + lastInstallMsg);
    } else {
      if (r->act < 0) { Serial.println("ERR not installed"); return; }
      Serial.println("OK booting");
      Serial.flush();
      delay(50);
      bootSlot(r->act);
    }
  } else if (sdremote::handle(line)) {
    // 応答は sdremote が出した
#endif
  } else {
    serialHelp();
  }
}
void serialPoll() {
  static String buf;
  while (Serial.available()) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
#if defined(M5OS) && defined(M5OS_FLEET_USB_ENABLE)
      if (fleet::serial(std::string_view(buf.c_str(), buf.length()))) {
        // Fleet commands can contain a binary key encoded as hex. Do not make
        // the by-value serialCommand copy, and clear the reusable receive buffer.
        for (unsigned i=0; i<buf.length(); ++i) buf.setCharAt(i, '\0');
      } else
#endif
      { serialCommand(buf); }
      buf = "";
    }
    else if (buf.length() < 1024) buf += c;   // prov の JSON（Wi-Fi・住所・鍵）が入る長さ
  }
}

// ------------------------------------------------------------ 起動
// 自動起動してよいか。最後に起動した区画が有効で、前回確認できていて、異常終了で戻ったのではなく、アプリが自分で戻ったのでもないとき
bool wantAuto(int &slot, bool stayFlag) {
  esp_reset_reason_t r = esp_reset_reason();
  if (ledger::lastBootFailed()) {
    failedBoot = true;
    failedReason = tx::kFailedUnconfirmed;
  } else if (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT) {
    failedBoot = true;
    failedReason = tf(tx::kFailedCrashFmt, resetName(r));
  }
  if (failedBoot || stayFlag || !cfg.autoStart) return false;
  int ls = slotByOff(ledger::lastOff());
  if (ls < 0 || !slots[ls].valid) return false;
  // 戻る仕組み（shim）の無いアプリは自動では起動しない: 起動すると USB でしかランチャーへ戻れず、毎回そのアプリに閉じ込められる
  // （2026-12-06 CoreS3: 古い台帳の last がコンパニオンを指していて、最初の起動でそのまま入った）
  if (board::kWarnNoShim && !hasShim(ls)) return false;
  slot = ls;
  return true;
}

// 1.5 秒の画面。タッチ・A・B のどれかでランチャーに留まる。true なら留まる
bool splashStayTile(const String &id, bool known) {
  draw::Tile t;   // 起動するアプリのアイコン（目録・SD はまだ読んでいないので、色と頭文字）
  t.id = S(id);
  t.name = known ? S(nameOfId(id)) : std::string(tx::kSplashApp);
  uint32_t t0 = millis();
  // PC が USB から再起動させたとき（ControlDeck の USB 設定・sdctl）は、命令が届くのを長めに待つ。
  // USB から 1 行でも届いたらランチャーに留まる（読むのは後の serialPoll。ここでは消さない）
  const uint32_t waitMs = esp_reset_reason() == ESP_RST_USB ? AUTO_SPLASH_USB_MS : AUTO_SPLASH_MS;
  M5.update();
  draw::shown() = draw::kShownNone;
  cpuFast();   // 最初のコマ（全部描く）だけ速く
  while (millis() - t0 < waitMs) {
    M5.update();
    if ((board::kHasButtons && (M5.BtnA.wasPressed() || M5.BtnB.wasPressed())) || M5.Touch.getDetail().wasPressed()) return true;
    if (Serial.available()) return true;
    // 最初のコマだけ全部描いて送る。後は輪（棒）が伸びた分だけ描き、輪の帯を送る
    float f = (float)(millis() - t0) / waitMs;
    if (strip) {
      bool first = draw::shown() != draw::kShownSplash;
      auto fn = [&] { draw::splash(cv, B, t, f, board::kHasButtons); };
      if (first || B.round) paint(0, 0, B.w, B.h, fn);
      else paint(40, 172, B.w - 80, 8, fn);
    } else {
      pushDirty(draw::splash(cv, B, t, f, board::kHasButtons));
    }
    cpuSlow();
    delay(20);
  }
  return false;
}
bool splashStay(int slot) { return splashStayTile(slots[slot].id, slots[slot].known); }

void setBright(uint8_t v) { M5.Display.setBrightness(v); }

#if defined(M5OS)
// 最後に使ったアプリを自動で起動するか（wantAuto と同じ判断。SD だけにあるアプリも対象）
bool osWantAuto(String &id, appstore::Where &w, bool stayFlag) {
  int dummy;
  bool ok = wantAuto(dummy, stayFlag);   // 失敗の判断（failedBoot）もここで決まる
  if (!ok && (failedBoot || stayFlag || !cfg.autoStart)) return false;
  id = ledger::get("lastid");
  w = (appstore::Where)ledger::getU("lastwh", 0);
  if (id.isEmpty()) return false;
  if (w == appstore::Where::Flash) return slotByOff(osKey(id)) >= 0;
  rescanSd();
  for (auto &a : sdApps)
    if (a.id == id.c_str()) return true;
  return false;
}
// 本体の FAT と SD を閉じる（開いていれば）。その作業領域の内蔵 RAM をアプリへ返す・SD のバスを手放す（アプリが自分で SPI と SD を開く。画面と同じバス）
void osCloseStores() {
  if (appstore::g_flash) {
    FFat.end();
    appstore::g_flash = false;
  }
#if defined(BOARD_CORES3)
  if (sdstore::g_tried) {
    SD.end();
    SPI.end();
    sdstore::g_open = false;
    sdstore::g_tried = false;
  }
#endif
}

// ---- 目録からその場で起動（Net）。取る→照合→写し→Wi-Fi の扱い。docs/streaming.md 4.2
struct NetRecv {
  uint8_t *buf;
  size_t cap, n;
  mbedtls_sha256_context sha;
  bool over;
};
bool netSink(const uint8_t *d, size_t n, void *u) {
  NetRecv *r = (NetRecv *)u;
  if (r->n + n > r->cap) { r->over = true; return false; }   // 宣言の大きさを超える分は受けない
  memcpy(r->buf + r->n, d, n);
  mbedtls_sha256_update(&r->sha, d, n);
  r->n += n;
  return true;
}
// 成功で空。buf（PSRAM・4 バイト境界・size ちょうど）に照合済みの ELF が入る。失敗では buf は nullptr
String osNetFetch(const osplan::NetReq &q, uint8_t *&buf, uint32_t &wifiMs, uint32_t &getMs, String &cacheNote) {
  buf = nullptr;
  wifiMs = getMs = 0;
  cacheNote = "off";
  store::load(cfg);   // Wi-Fi・ControlDeck の住所・鍵（setup() の後半より前に読む。NVS だけで足りる）
  if (!cfg.wifiSet()) return tx::kErrNetCfg;
  uint32_t t = millis();
  bool wok = ctl::wifiConnect(cfg, 20000);   // 前回の AP（cdwfast）があれば速く、駄目なら通常の探し方。つながると次のために cdwfast を書く
  wifiMs = millis() - t;
  if (!wok) { ctl::wifiOff(); return tx::kErrNetWifi; }
  uint8_t *b = (uint8_t *)heap_caps_aligned_alloc(4, q.size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!b) { ctl::wifiOff(); return tx::kErrNetMem; }
  String err;
  uint8_t dg[32] = {};
  t = millis();
  for (int attempt = 0; attempt < 2; attempt++) {   // 締め切りは大きさから決める。途中で切れたら 1 回だけ最初からやり直す
    NetRecv r{b, q.size, 0, {}, false};
    mbedtls_sha256_init(&r.sha);
    mbedtls_sha256_starts(&r.sha, 0);
    ctl::GetResult g = ctl::urlGet(cfg, q.url.c_str(), netSink, &r, 8000, osplan::deadlineMs(q.size), nullptr);
    mbedtls_sha256_finish(&r.sha, dg);
    mbedtls_sha256_free(&r.sha);
    if (g.complete && r.n == q.size) { err = ""; break; }
    err = g.err.length() ? g.err : (r.over || r.n != q.size ? String(tx::kErrBadSize) : String("受信に失敗しました"));
    Serial.printf("[os] net get 失敗（%s） bytes=%u%s\n", err.c_str(), (unsigned)r.n, attempt == 0 ? "。1 回だけやり直す" : "");
  }
  getMs = millis() - t;
  if (err.isEmpty() && appstore::hex(dg) != q.sha.c_str()) err = tx::kErrNetSha;
  if (!err.isEmpty()) { heap_caps_free(b); ctl::wifiOff(); return err; }
  buf = b;
  return "";
}
// 置き場へ写しを書く（次回から置き場から起動できる）。CoreS3 は SD があれば SD、無ければ本体の FAT。空きが ELF + 256KB 無ければ書かない。書けなくても起動は続ける
String osNetStore(const osplan::NetReq &q, const uint8_t *buf, uint32_t &storeMs) {
  storeMs = 0;
  uint32_t t = millis();
  appstore::Where w = appstore::Where::Flash;
#if defined(BOARD_CORES3)
  sdstore::g_fast = true;   // 画面を使う前なので速い時計（開けなければ 20MHz に戻る。sdstore.h）
  if (appstore::usable(appstore::Where::Sd)) w = appstore::Where::Sd;
#endif
  if (!appstore::usable(w)) return "fail:open";
  // 同じ sha の写しがもうあれば書かない（2026-12-19 StopWatch: 毎回 1.2MB を 9.5 秒かけて書き直していた。起動が遅れ、フラッシュも減る）
  {
    appstore::App cur;
    if (appstore::findOne(w, q.id, cur) && cur.sha256 == osplan::lowerSha(q.sha.c_str())) {
      storeMs = millis() - t;
      return w == appstore::Where::Sd ? "same(sd)" : "same(flash)";
    }
  }
  if (!osplan::canCache(appstore::freeBytes(w), q.size)) return "nospace";
  appstore::Writer wr;
  String e = wr.begin(w, q.id.c_str(), q.size);
  if (e.isEmpty()) {
    constexpr size_t kChunk = 16384;   // SD の DMA は PSRAM へ直接読み書きできない。内蔵 RAM の受け皿を通す（appstore::load と同じ）
    uint8_t *bounce = (uint8_t *)heap_caps_malloc(kChunk, MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    for (size_t o = 0; o < q.size && e.isEmpty();) {
      size_t n = min(kChunk, (size_t)q.size - o);
      const uint8_t *src = buf + o;
      if (bounce) { memcpy(bounce, buf + o, n); src = bounce; }
      if (!wr.write(src, n)) e = "write";
      o += n;
    }
    if (bounce) heap_caps_free(bounce);
  }
  if (e.isEmpty()) {
    String jt = appstore::mergeJson(w, q.id, q.name.c_str(), q.version.c_str(), q.sha.c_str(), q.color.c_str(), q.stack, "");
    e = wr.finish(String(q.sha.c_str()), jt);
  } else {
    wr.abort();
  }
  storeMs = millis() - t;
  if (!e.isEmpty()) return String("fail:") + e;
  return w == appstore::Where::Sd ? "stored(sd)" : "stored(flash)";
}

void osRunEarly(const elfrun::Req &rq) {
  uint32_t tStart = millis();   // OS の app が始まってからの時間（ブートローダーの分は入らない）
  Serial.begin(115200);
  WiFi.persistent(false);   // アプリも OS の WiFi を使う: Wi-Fi の部品が NVS へ設定を書かないようにする（nvstidy.h）
  ffatopen::g_allowFormat = false;   // 起動の経路では置き場を作り直さない（空でも。一覧の画面の最初の走査で作る）
  appstore::Where w = (appstore::Where)rq.where;
  const bool net = rq.where == osplan::kNet;
#if defined(BOARD_CORES3)
  if (w == appstore::Where::Sd) sdstore::g_fast = true;   // 画面を使う前なので SD を速い時計で開く（sdstore.h）
#endif
  appstore::App one;
  uint8_t *buf = nullptr;
  size_t len = 0;
  uint32_t tScan = millis(), loadMs = 0;
  const appstore::App *a = nullptr;
  if (net) {
    uint32_t wifiMs = 0, getMs = 0, storeMs = 0;
    String cacheNote;
    String err = osNetFetch(rq.net, buf, wifiMs, getMs, cacheNote);
    if (!err.isEmpty()) {
      Serial.printf("%s\n", osplan::netLine(wifiMs, getMs, 0, false, std::string("err:") + err.c_str()).c_str());
      osRunErr = err;
      return;
    }
    len = rq.net.size;
    // スタック: 目録に無ければ（0）、置き場の app.json の stack を使う（2026-12-19: 目録が stack を配らず、ChaosDiving が 32KB でなく
    // loop の 16KB で動いていた）。目録にも置き場にも無ければ 16KB のまま
    uint32_t netStack = rq.net.stack;
    if (!netStack) {
      appstore::App cur;
#if defined(BOARD_CORES3)
      if (appstore::findOne(appstore::Where::Sd, rq.id, cur) && cur.stack) netStack = cur.stack;
#endif
      if (!netStack && appstore::findOne(appstore::Where::Flash, rq.id, cur) && cur.stack) netStack = cur.stack;
    }
    cacheNote = ledger::getU("netcache", 1) ? osNetStore(rq.net, buf, storeMs) : String("off");
    // 設定が切なら osNetStore を呼ばない（cacheNote=off）。手元の置き場は閉じてからアプリへ渡す
    osCloseStores();
    int keep = rq.net.keep >= 0 ? rq.net.keep : (int)ledger::getU("netkeep", kNetKeepDefault);
    if (!keep) ctl::wifiOff();   // 切って渡す（アプリの内蔵 RAM を増やす。つながないアプリ向け）
    Serial.printf("%s store=%ums wifi_kept=%d\n", osplan::netLine(wifiMs, getMs, (uint32_t)len, true, cacheNote.c_str()).c_str(), (unsigned)storeMs, keep ? 1 : 0);
    one.id = rq.id;
    one.version = rq.net.version;
    one.stack = netStack;
    Serial.printf("[os] net stack=%u（目録 %u）\n", (unsigned)netStack, (unsigned)rq.net.stack);
    a = &one;
    loadMs = wifiMs + getMs + storeMs;
    tScan = millis();
  } else {
    bool found = appstore::findOne(w, rq.id, one);
    tScan = millis();
    a = found ? &one : nullptr;
    if (!a) { osRunErr = String(rq.id) + " が置き場にありません"; return; }
    uint32_t t0 = millis();
    String err = appstore::load(*a, buf, len);
#if defined(BOARD_CORES3)
    if (!err.isEmpty() && sdstore::g_fast) {   // 速い時計で読めなかった（sha256 の不一致など）: 20MHz で読み直す
      Serial.printf("[os] SD 40MHz で失敗（%s）。20MHz で読み直す\n", err.c_str());
      SD.end();
      sdstore::g_fast = false;
      sdstore::g_open = false;
      err = appstore::load(*a, buf, len);
    }
#endif
    if (!err.isEmpty()) { osRunErr = err; return; }
    loadMs = millis() - t0;
    osCloseStores();
  }
  esp_ota_mark_app_valid_cancel_rollback();   // アプリを読み込めた OS は正常
  Serial.printf("[os] run %s %s (%u bytes, load %ums) heap=%u internal=%u psram=%u\n", rq.id, a->version.c_str(), (unsigned)len, (unsigned)loadMs,
                ESP.getFreeHeap(), heap_caps_get_free_size(MALLOC_CAP_INTERNAL), ESP.getFreePsram());
  Serial.flush();   // USB の送りの箱が小さく、続けて書くと落ちる
  uint64_t rtcReq = 0;
  { Preferences pr; if (pr.begin("cdlaunch", true)) { rtcReq = pr.getULong64("osrt", 0); pr.end(); } }
  uint64_t rtcNow = esp_rtc_get_time_us();
  uint32_t sinceReq = rtcReq && rtcNow > rtcReq ? (uint32_t)((rtcNow - rtcReq) / 1000) : 0;
  // boot = 再起動の要求から OS の app が始まるまで（ROM・ブートローダーが像を検査して読み込む時間）
  Serial.printf("[os] time: boot=%ums start=%ums scan=%ums load=%ums run_at=%ums (since request %ums)\n", (unsigned)(sinceReq ? sinceReq - millis() : 0),
                (unsigned)tStart, (unsigned)(tScan - tStart), (unsigned)loadMs, (unsigned)millis(), (unsigned)sinceReq);
  Serial.flush();
  ledger::put("osl", String("run ") + rq.id + " boot=" + (sinceReq ? sinceReq - millis() : 0) + "ms start=" + tStart + "ms scan=" + (tScan - tStart) +
                        "ms run_at=" + millis() + "ms load=" + loadMs + "ms internal=" + heap_caps_get_free_size(MALLOC_CAP_INTERNAL) + " largest=" +
                        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));   // 次の OS が ver で出す（アプリが再起動で終わっても残る）
  elfrun::Result r = elfrun::run(buf, len, rq.id, LAUNCHER_BOARD, a->stack > 16 * 1024 ? a->stack : 0);   // loop のタスク（16KB・SET_LOOP_TASK_STACK_SIZE）で動かす。ChaosHead の実測で 4.7KB
  // buf は elfrun::run が再配置の後に返した（os/elfrun.h）
  ledger::put("osl", String("ret ") + rq.id + " rc=" + r.rc + " err=" + r.err + " reloc=" + r.relocMs + "ms run=" + r.runMs + "ms");
  if (!r.err.isEmpty()) { osRunErr = r.err; return; }   // 再配置に失敗した（アプリは動いていない）: そのまま一覧へ
  Serial.printf("[os] app returned rc=%d after %ums\n", r.rc, (unsigned)r.runMs);
  ledger::put("stay", "");   // 自分で終わった: 一覧に留まる
  { Preferences pr; if (pr.begin("cdlaunch", false)) { pr.putUChar("stay", 1); pr.end(); } }
  elfrun::fastRestart();
}
#endif
}  // namespace

void setup() {
#if defined(M5OS)
  {
    elfrun::Req rq;
    if (elfrun::take(rq)) { osReqSeen = true; osRunEarly(rq); ffatopen::g_allowFormat = true; }   // アプリを実行したら戻らない（終われば再起動）。失敗したら一覧へ
  }
#endif
#if defined(M5OS)
  WiFi.persistent(false);
  { int n = nvstidy::run(); if (n) Serial.printf("[os] nvs: 古い記録を %d 項目消した\n", n); }
#endif
  selfUpdateEarly();   // 自己更新の写しで動くときの起動の回数（画面の部品より前。新しい版が初期化で落ちても factory へ戻れる）
  auto c = M5.config();
  c.output_power = false;
  M5.begin(c);
#if !defined(BOARD_CORES3)
  M5.Power.M5pm1.setLedEnLevel(false);   // 電源の横の緑のライトを消す（コンパニオン・ChaosWatch と同じ。2026-12-05）
#endif
  setCpuFrequencyMhz(80);   // 待ち受けが主。Wi-Fi は 80MHz でも使える
#if defined(BOARD_CORES3) || defined(M5OS)
  Serial.setRxBufferSize(sdremote::kRxBuffer);   // sdremote の put が応答を待たずに先送りする分（Serial.begin の前に）
#endif
  Serial.begin(115200);
  sdlock::handle();   // 画面と SD の直列化のロックを先に作る
  setBright(120);
  cv.setColorDepth(16);
  // CoreS3: 内蔵 RAM の帯 1 本に描く（PSRAM のスプライトは書くだけで遅い）。確保できなければ従来どおり PSRAM の全画面
  if (board::kStripRender) strip = (uint8_t *)heap_caps_malloc((size_t)B.w * kStripRows * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (strip) {
    bindStrip(0, kStripRows);
  } else {
    cv.setPsram(true);
    cv.createSprite(M5.Display.width(), M5.Display.height());
  }
  store::load(cfg);
  touchstore::current() = touchstore::load();   // 補正は入力を読む前に
  Serial.printf("[self] %s\n", kSelfMark);
  compactResumeOnBoot();   // 電源が切れた詰め直しの続き（区画を読む前・自己更新の続きより先）
  selfUpdateOnBoot();   // 自己更新の続き（多くは再起動して戻らない）。区画を読む前に
  scanSlots();
  restoreClockFromRtc();
  maybeMigrate();   // 旧版の表なら、ここで区画表を書き換えて再起動する（戻らない）
  String wsdNote;   // 目録から入れて再起動した後の、SD の写し（区画表を書き直す入れ方のとき）
  {
    String wsd = ledger::get("wsd");
    if (wsd.length()) {
      ledger::remove("wsd");
      if (board::kHasSd && actSlot(wsd) >= 0) {
        String e = writeSdCopy(wsd);
        wsdNote = e.isEmpty() ? String(tx::kResSdCopyAlso) : tf(tx::kResSdCopyFailNoteFmt, e.c_str());
      }
    }
  }
  String bga = ledger::get("bga");   // 区画表を書き換えて再起動した後、入れたアプリをそのまま起動する印（SD の「入れて起動」）
  if (bga.length()) {
    ledger::remove("bga");
    int k = actSlot(bga);
    if (k >= 0 && slots[k].valid && !failedBoot && !ledger::lastBootFailed()) { launchSlot(k); if (screen == Screen::ConfirmBoot) return; }
  }
  bool stayFlag = ledger::takeFlag("stay");
  bool reqFlag = ledger::takeFlag("req");
  String res = ledger::get("res");   // 区画表を書き換えて再起動したときの結果
  if (res.length()) {
    ledger::remove("res");
    stayFlag = true;
  }
#if defined(M5OS)
  if (osRunErr.length()) {
    stayFlag = true;
    failedBoot = true;
    failedReason = osRunErr;
  }
  {
    String aid;
    appstore::Where aw;
    if (osWantAuto(aid, aw, stayFlag) && !splashStayTile(aid, true)) osLaunch(aid, aw);
  }
  esp_ota_mark_app_valid_cancel_rollback();   // 一覧まで来た OS は正常（自己更新の新しい面を確定する）
  int autoSlot = -1;
  if (false) {
#else
  int autoSlot = -1;
  if (wantAuto(autoSlot, stayFlag) && !splashStay(autoSlot)) {
#endif
    if (board::kHasSd) {   // SD に新しい版があれば、起動のとき入れ替える（SD が正本）
      rescanSd();
      buildRows();
      Row *r = findRow(slots[autoSlot].id);
      if (r && r->boot == updplan::Boot::FromSd) {
        sdBoot(r->id);
        if (screen == Screen::Result || screen == Screen::ConfirmBoot) return;   // 入れ替えに失敗した・戻れないアプリの確認
      }
    }
    bootSlot(autoSlot);
  }
  lastAct = millis();
  rescanSd();
  refreshFree();
#if defined(M5OS)
  if (osRunErr.length()) {
    setResult(false, "起動できませんでした", osRunErr);
    pendingBoot = -1;
    go(Screen::Result);
    return;
  }
#endif
  if (res.length()) {   // 形: ok|題|本文|起動できる区画の開始位置（-1 = なし）
    int a = res.indexOf('|'), b2 = res.indexOf('|', a + 1), c2 = res.indexOf('|', b2 + 1);
    if (a >= 0 && b2 > a && c2 > b2) {
      pendingBoot = res.substring(c2 + 1).toInt();
      if (slotByOff(pendingBoot) < 0) pendingBoot = -1;
      setResult(res.substring(0, a) == "1", res.substring(a + 1, b2), res.substring(b2 + 1, c2) + wsdNote);
      go(Screen::Result);
      return;
    }
  }
  if (reqFlag && cfg.ready()) {   // アプリから「更新を頼む」で戻った
    refreshCatalog();
    go(Screen::Home);
    return;
  }
  // 留まるときの時刻合わせ（1 日 1 回まで。Wi-Fi は終わったらすぐ切る）
  uint32_t sn = ledger::getU("sn");
  if (cfg.wifiSet() && (!clockKnown() || time(nullptr) - (time_t)sn > 86400) && !failedBoot) {
    String how;
    if (connectWifi()) {
      syncTime(how);
      if (board::kHasSd) {   // 素材の更新ありの印も、同じ接続で（目録が取れなければ何もしない）
        std::vector<String> ids;
        for (auto &sl : slots) if (sl.valid && sl.known) ids.push_back(sl.id);
        syncCheckIds(ids);
      }
      ctl::wifiOff();
    }
    notice = "";
    noticeErr = "";
  }
  go(Screen::Clock);
}

void loop() {
#if defined(M5OS)
  {   // OS のホームが出た後、裏のタスクでセーブを同期する（画面を止めない。app.json に save.sync のアプリが無ければ何もしない）
    static bool saveSyncStarted = false;
    if (!saveSyncStarted && millis() > 2500) {
      saveSyncStarted = true;
      if (!osRunErr.length()) savesyncrun::start(cfg);
    }
  }
#endif
  if (!animating) cpuSlow();   // 描き終わった。止まっている間は 80MHz
  M5.update();
  serialPoll();
  bool held = false;
  ui::Input in = reader.poll(millis(), awake, held);
  if (held) {
    lastAct = millis();
    if (!awake) {   // 消灯からの復帰は、その入力で操作しない（暗い画面で何を押したか見えないため。リーダーが離すまで握りつぶす）
      awake = true;
      dimmed = false;
      setBright(120);
      if (board::kHasSd && sdPresent && screen == Screen::Home) rescanSd();   // 起こしたとき、SD の中身が変わっていれば拾う（ホームが最初の画面の機種）
      redraw();
      delay(150);
      return;
    }
    if (dimmed) {   // 減光は明るくするだけで、その入力もそのまま操作に使う（暗いだけで画面は見えている）
      dimmed = false;
      setBright(120);
    }
  }
  if (awake) {
    uint32_t idle = millis() - lastAct;
    if (idle > 45000) { awake = false; setBright(0); }
    else if (idle > 12000 && !dimmed) { dimmed = true; setBright(25); }
  }
#if defined(BOARD_CORES3)
  static int shownPressed = -1;
  if (awake && reader.pressedBtn != shownPressed) {   // 帯のボタンを押している間は色を変える
    shownPressed = reader.pressedBtn;
    if (in.a == ui::Action::None || (in.a != ui::Action::Next && in.a != ui::Action::Prev)) {
      renderBar();
    }
  }
#endif
  if (awake) {
    handleInput(in);
    if (animating) {   // カルーセルが滑っている間は、待たずに次のコマを描く
      float t = (float)(millis() - animT0) / kSlideMs;
      home.shift = animFrom * (1 - ui::easeOut(t));
      if (t >= 1) { home.shift = 0; animating = false; }
      renderHome(draw::kIcons);
      delay(1);
      return;
    }
    if (B.round && view.kind == draw::Kind::Home) draw::warmCarousel(view.tiles, home.focus);   // 手の空いたコマで、アイコンの作り置きを 1 つ作る
    if (screen == Screen::Clock || screen == Screen::Home) {   // 分が変わったら描き直す（時計・ホームの時刻）
      struct tm tm;
      localTm(tm);
      if (tm.tm_min != lastMinute) {
        bool first = lastMinute < 0;
        lastMinute = tm.tm_min;
        if (!first) { if (screen == Screen::Home) renderHome(draw::kTop); else render(); }
      }
    }
  }
  delay(15);
}
