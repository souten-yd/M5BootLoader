// ControlDeck ランチャー（最小の BIOS）v2。設計: docs/design.md
// 役目: 待ち受け（時刻・日付・電池）／アプリの一覧（入っている・更新あり・未導入）／入れる・更新する／起動（自動・選んで・前の版で）／
//       Wi-Fi・組み付け（ポータル）／診断（画面・ControlDeck・USB シリアル）／アプリの領域の管理（区画表を時計の中で書き換える）。
// 操作は全画面「大きいボタンを縦に並べたリスト」。フォーカスの行が 1 つ見え、スイッチ（黄・青）でもタッチでも同じ操作ができる（input_m5.h・ui.h）。
#include <M5Unified.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <sys/time.h>
#include <string>
#include <vector>
#include "applru.h"
#include "board.h"
#include "ctl.h"
#include "image.h"
#if defined(BOARD_CORES3)
#include "input_cores3.h"
#include "sdfile.h"
#include "sdremote.h"
#include "sdstore.h"
#include "sdweb.h"
#include "usbmsc.h"
#else
#include "input_m5.h"
#endif
#include "installer.h"
#include "portal.h"
#include "ptable.h"
#include "sdcat.h"
#include "sdlock.h"
#include "ptflash.h"
#include "store.h"
#include "ui.h"

namespace {
constexpr uint16_t C_BG = 0x0000, C_FG = 0xFFFF, C_DIM = 0x7BEF, C_ACCENT = 0x07FF, C_WARN = 0xFD20, C_ERR = 0xF800, C_OK = 0x07E0;
constexpr uint16_t C_CARD = 0x0841, C_BTN = 0x2945, C_FOCUS = 0xFFE0, C_GO = 0x0320;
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
};
std::vector<Slot> slots;
std::vector<sdcat::App> sdApps;   // マイクロ SD の /apps にあるアプリ（SD が無ければ空）。CoreS3 だけ
Cfg cfg;
std::vector<ctl::App> catalog;
bool catalogLoaded = false;
String notice, noticeErr;    // 操作の早見の 1 行目に出す 1 行（noticeErr が空でなければ赤）
String lastInstallMsg = "-"; // 診断の ota 欄
struct Err { uint32_t t; String m; } errRing[20];
int errCount = 0;

M5Canvas cv(&M5.Display);
enum class Screen { Clock, Apps, Detail, Menu, Diag, Portal, Result, Confirm, ConfirmBoot, ConfirmUsb, Xfer } screen = Screen::Clock;
enum Bid { B_NONE, B_BOOT, B_INSTALL, B_PREV, B_DEL, B_BACK, B_TO_APPS, M_OPEN, M_WIFI, M_REFRESH, M_TIME, M_AUTO, M_DIAG, M_SENDDIAG, M_SDSCAN, M_XFER, M_USB, C_USBGO, R_BOOT, C_DELDO, C_BOOTGO, B_SDBOOT, C_INFO, B_ROW0 = 100 };

struct Item { String l1, l2; int id = C_INFO; uint16_t col = C_BTN, l2col = C_DIM; bool en = true; bool iconSlot = false; const uint16_t *icon = nullptr; };   // iconSlot = 左にアイコンの枠（一覧）。icon が無ければ頭文字
struct View {
  String title;
  uint16_t titleCol = C_ACCENT;
  String info[2];
  uint16_t infoCol[2] = {C_DIM, C_DIM};
  std::vector<String> body;   // firstSlot >= 1 の画面の本文（折り返しは描くときに）
  uint16_t bodyCol = C_FG;
  int firstSlot = 0;
  std::vector<Item> items;
  bool pinned = true;
  Item pin;
  int initFocus = 0;           // -1 = 固定の行
  bool clock = false;
} view;
ui::ListNav nav;
std::vector<ui::Cell> curCells;
bool navReset = true;
InputReader reader;

String detailId;
bool xferUsb = false;   // Screen::Xfer の中身: false = Wi-Fi 転送・true = USB ストレージ
int bootTarget = -1;    // 「戻れないアプリです」の確認の対象（slots の番号）
int pendingBoot = -1;   // 入れた直後に「この版で起動」できる区画の開始位置（-1 = なし）
String resultTitle, resultLine;
bool resultOk = true;
std::vector<String> resultBody;
bool failedBoot = false;      // 前の起動が確認できなかった・異常終了した
String failedReason;
uint32_t lastAct = 0;
bool awake = true, dimmed = false;
int lastMinute = -1;
bool tapTouchStay = false;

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
String hex6(uint32_t v) { char b[16]; snprintf(b, sizeof(b), "0x%06X", (unsigned)v); return b; }
int batteryPct() { return M5.Power.getBatteryLevel(); }
bool charging() { return M5.Power.isCharging(); }
String batteryRefusal() {
  if (charging() || batteryPct() >= 50) return "";
  return String("電池が ") + batteryPct() + "% です。充電するか 50% 以上にしてください";
}

// ------------------------------------------------------------ 区画表（flash の今の表）
bool readLayout(ptable::Layout &l, bool dropStorage = true) {
  static uint8_t raw[ptable::kTableSize];
  std::string err;
  if (!ptflash::readTable(raw) || !ptable::parse(raw, sizeof(raw), board::kArea, dropStorage, l, err)) {
    logErr(String("区画表を読めません: ") + err.c_str());
    return false;
  }
  return true;
}

// 区画表を書き換えて、次の起動をランチャーにして再起動する（成功すると戻らない）。失敗は false（表は元のまま、または書き直し中の最悪は USB で戻す）。
// 手順: RAM で検査 → 書く → 読み戻して一致 → otadata を消す → 再起動。区画表は起動時にしか読まれないため。
bool applyTable(const ptable::Layout &cur, const ptable::Layout &next, bool stay) {
  std::string err;
  if (!ptable::check(next, err)) { logErr(String("表の検査に失敗: ") + err.c_str()); return false; }
  if (!ptable::sameFixed(cur, next)) { logErr("固定の区画が変わる表は書きません"); return false; }
  std::vector<uint8_t> tbl = ptable::build(next);
  ptable::Layout chk;
  if (!ptable::parse(tbl.data(), tbl.size(), board::kArea, false, chk, err) || ptable::build(chk) != tbl) { logErr("組み立てた表が読み戻せません"); return false; }
  String why = batteryRefusal();
  if (why.length()) { logErr(why); return false; }
  Serial.print(ptable::dump(cur, "partition table BEFORE").c_str());
  Serial.print(ptable::dump(next, "partition table AFTER (planned)").c_str());
  if (!ptflash::writeTable(tbl)) { logErr("区画表の書き込みに失敗"); return false; }
  ptable::Layout back;
  static uint8_t raw[ptable::kTableSize];
  if (ptflash::readTable(raw) && ptable::parse(raw, sizeof(raw), board::kArea, false, back, err)) Serial.print(ptable::dump(back, "partition table AFTER (read back)").c_str());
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

void scanSlots() {
  slots.clear();
  std::vector<const esp_partition_t *> parts;
  esp_partition_iterator_t it = esp_partition_find(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, nullptr);
  for (; it; it = esp_partition_next(it)) {
    const esp_partition_t *p = esp_partition_get(it);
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

struct Row {
  String id, name;
  int act = -1, other = -1;   // 起動する区画・別の版の区画（slots の番号）
  String ver;                 // 入っている版（起動する区画）
  const ctl::App *cat = nullptr;
  const sdcat::App *sd = nullptr;   // マイクロ SD にあるもの（CoreS3）
  bool update = false, blocked = false;
  bool sdUpd = false;         // SD の版が、面に入っている版と違う（新しい）。起動のとき入れ替える
};
std::vector<Row> rows;

const ctl::App *findCat(const String &id) {
  for (auto &a : catalog)
    if (a.id == id) return &a;
  return nullptr;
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
    if (slots[i].valid) add(slots[i].id, slots[i].known ? slots[i].id : String("不明のアプリ（") + hex6(slots[i].off) + "）");
  for (auto &a : catalog) add(a.id, a.name);
  for (auto &a : sdApps) add(String(a.id.c_str()), String(a.name.c_str()));
  for (auto &a : sdApps)
    for (auto &r : rows)
      if (r.id == a.id.c_str()) {
        r.sd = &a;
        if (!r.cat) r.name = a.name.c_str();
        if (r.act >= 0)
          r.sdUpd = sdcat::needsUpdate(true, ledger::get(ledger::shaKey(slots[r.act].off).c_str()).c_str(), r.ver.c_str(), a.sha256, a.version);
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

[[noreturn]] void bootSlot(int i) {
  if (slots[i].valid) setAct(slots[i].id, slots[i].off);
  ledger::noteBoot(slots[i].off);
  ledger::touch(slots[i].off);
  esp_ota_set_boot_partition(slots[i].part);   // その時点の表から決める（番号に依らない）
  esp_restart();
  for (;;) {}
}

bool hasShim(int i) {
  if (slots[i].shim < 0) slots[i].shim = scanShim(slots[i].part, slots[i].imgLen ? slots[i].imgLen : slots[i].size);
  return slots[i].shim == 1;
}
String confirmKey(uint32_t off) { char b[12]; snprintf(b, sizeof(b), "w%x", (unsigned)off); return b; }

// 起動操作の入口。CoreS3 で shim を持たないアプリは、戻れないことを確認してから起動する（1 回確認したら、その区画では聞かない）
void go(Screen s);
void launchSlot(int i) {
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

// ------------------------------------------------------------ 描く部品
// 画面への転送は SD と同じ SPI バスを使う。Wi-Fi 転送の別タスクが SD を触っている間は待つ（sdlock.h）
void pushScreen() {
  sdlock::Guard g;
  cv.pushSprite(0, 0);
}
void popChar(String &t) {   // UTF-8 の 1 文字を末尾から消す
  while (t.length() && (t[t.length() - 1] & 0xC0) == 0x80) t.remove(t.length() - 1);
  if (t.length()) t.remove(t.length() - 1);
}
String fit(const String &s, int maxW) {   // 今の font で幅に収める（収まらなければ末尾を … にする）
  if (cv.textWidth(s) <= maxW) return s;
  String t = s;
  while (t.length() > 1 && cv.textWidth(t + "…") > maxW) popChar(t);
  return t + "…";
}
std::vector<String> wrap(const String &s, int firstY, int lineH, int fontH, int maxLines) {   // 丸の幅に合わせて折り返す
  std::vector<String> out;
  String cur;
  for (int i = 0; i < (int)s.length();) {
    int n = 1;
    unsigned char c = s[i];
    if (c >= 0xF0) n = 4; else if (c >= 0xE0) n = 3; else if (c >= 0xC0) n = 2;
    String ch = s.substring(i, i + n);
    int maxW = ui::textWidthAt(B, firstY + (int)out.size() * lineH, fontH);
    if (ch == "\n" || cv.textWidth(cur + ch) > maxW) {
      out.push_back(cur);
      cur = ch == "\n" ? "" : ch;
      if ((int)out.size() >= maxLines) return out;
    } else {
      cur += ch;
    }
    i += n;
  }
  if (cur.length() && (int)out.size() < maxLines) out.push_back(cur);
  return out;
}

void drawCell(const ui::Cell &c, const Item &it, bool focused) {
  const ui::Rect &r = c.r;
  uint16_t fill = it.en ? it.col : C_CARD;
  int rad = SMALL ? 8 : 12, bw = SMALL ? 3 : 4;
  cv.fillRoundRect(r.x, r.y, r.w, r.h, rad, fill);
  if (focused) {   // 太い枠。色だけに頼らない
    for (int k = 0; k < bw; k++) cv.drawRoundRect(r.x + k, r.y + k, r.w - 2 * k, r.h - 2 * k, rad - k, C_FOCUS);
  }
  cv.setTextDatum(middle_left);
  int tw = r.w - (SMALL ? 24 : 36);
  int px = SMALL ? 12 : 18;
  if (it.iconSlot) {   // 左の 32×32: SD の app.json の絵、無ければ頭文字
    int ix = r.x + 8, iy = r.y + (r.h - 32) / 2;
    if (it.icon) {
      cv.pushImage(ix, iy, 32, 32, it.icon);
    } else {
      cv.fillRoundRect(ix, iy, 32, 32, 6, C_BTN);
      String ch;
      for (int i = 0; i < (int)it.l1.length() && (i == 0 || (it.l1[i] & 0xC0) == 0x80); i++) ch += it.l1[i];
      if (it.l1.startsWith("! ") && it.l1.length() > 2) { ch = ""; for (int i = 2; i < (int)it.l1.length() && (i == 2 || (it.l1[i] & 0xC0) == 0x80); i++) ch += it.l1[i]; }
      cv.setFont(&fonts::lgfxJapanGothicP_20);
      cv.setTextColor(C_ACCENT);
      cv.setTextDatum(middle_center);
      cv.drawString(ch, ix + 16, iy + 16);
      cv.setTextDatum(middle_left);
    }
    px += 40;
    tw -= 40;
  }
  if (it.l2.isEmpty()) {
    cv.setFont(SMALL ? &fonts::lgfxJapanGothicP_20 : &fonts::lgfxJapanGothicP_24);
    cv.setTextColor(it.en ? C_FG : C_DIM);
    cv.setTextDatum(middle_center);
    cv.drawString(fit(it.l1, tw), r.x + r.w / 2, r.y + r.h / 2);
  } else {
    cv.setFont(SMALL ? &fonts::lgfxJapanGothicP_20 : &fonts::lgfxJapanGothicP_24);
    cv.setTextColor(it.en ? C_FG : C_DIM);
    cv.drawString(fit(it.l1, tw), r.x + px, r.y + (SMALL ? 14 : 22));
    cv.setFont(SMALL ? &fonts::lgfxJapanGothicP_16 : &fonts::lgfxJapanGothicP_20);
    cv.setTextColor(it.l2col);
    cv.drawString(fit(it.l2, tw), r.x + px, r.y + (SMALL ? 35 : 46));
  }
}

// 画面の下の帯（CoreS3）: 前・次・決定・戻る。押している間は色を変える（reader.pressedBtn）。高さは ui::kCoreS3.barH（44px）
void drawBar() {
#if defined(BOARD_CORES3)
  static const char *labels[ui::kBarButtons] = {"前", "次", "決定", "戻る"};
  auto rs = ui::barRects(B);
  cv.setFont(&fonts::lgfxJapanGothicP_20);
  cv.setTextDatum(middle_center);
  for (size_t i = 0; i < rs.size(); i++) {
    bool on = reader.pressedBtn == (int)i;
    uint16_t fill = on ? C_FOCUS : (i == 2 ? C_GO : C_BTN);
    cv.fillRoundRect(rs[i].x, rs[i].y, rs[i].w, rs[i].h, 8, fill);
    cv.setTextColor(on ? C_BG : C_FG);
    cv.drawString(labels[i], rs[i].x + rs[i].w / 2, rs[i].y + rs[i].h / 2);
  }
#endif
}

void drawClockFaceSmall() {   // 0〜90 の帯（その下に行が 2 つ）。上の 1 行は電池、異常で戻ったときはその理由
  struct tm t;
  localTm(t);
  bool known = clockKnown();
  cv.setTextDatum(middle_center);
  cv.setFont(&fonts::lgfxJapanGothicP_16);
  if (failedBoot) {
    cv.setTextColor(C_WARN);
    cv.drawString(fit(failedReason, ui::textWidthAt(B, 10, 16)), CX, 10);
  } else {
    char bat[40];
    snprintf(bat, sizeof(bat), "電池 %d%%%s", batteryPct(), charging() ? " 充電中" : "");
    cv.setTextColor(batteryPct() < 20 && !charging() ? C_ERR : C_DIM);
    cv.drawString(bat, CX, 10);
  }
  cv.setTextColor(known ? C_FG : C_DIM);
  cv.setFont(&fonts::Font7);
  cv.setTextSize(1);
  char b[16];
  if (known) snprintf(b, sizeof(b), "%02d:%02d", t.tm_hour, t.tm_min);
  else snprintf(b, sizeof(b), "--:--");
  cv.drawString(b, CX, 44);
  cv.setFont(&fonts::lgfxJapanGothicP_20);
  static const char *wd[] = {"日", "月", "火", "水", "木", "金", "土"};
  if (known) {
    char d[32];
    snprintf(d, sizeof(d), "%d月%d日（%s）", t.tm_mon + 1, t.tm_mday, wd[t.tm_wday % 7]);
    cv.setTextColor(C_ACCENT);
    cv.drawString(d, CX, 78);
  } else {
    cv.setTextColor(C_WARN);
    cv.drawString("時刻を合わせてください", CX, 78);
  }
}

void drawClockFace() {
  if (SMALL) { drawClockFaceSmall(); return; }
  struct tm t;
  localTm(t);
  bool known = clockKnown();
  cv.setTextDatum(middle_center);
  cv.setTextColor(known ? C_FG : C_DIM);
  cv.setFont(&fonts::Font7);
  cv.setTextSize(2);
  char b[16];
  if (known) snprintf(b, sizeof(b), "%02d:%02d", t.tm_hour, t.tm_min);
  else snprintf(b, sizeof(b), "--:--");
  cv.drawString(b, CX, 104);
  cv.setTextSize(1);
  cv.setFont(&fonts::lgfxJapanGothicP_28);
  static const char *wd[] = {"日", "月", "火", "水", "木", "金", "土"};
  if (known) {
    char d[32];
    snprintf(d, sizeof(d), "%d月%d日（%s）", t.tm_mon + 1, t.tm_mday, wd[t.tm_wday % 7]);
    cv.setTextColor(C_ACCENT);
    cv.drawString(d, CX, 168);
  } else {
    cv.setTextColor(C_WARN);
    cv.drawString("時刻を合わせてください", CX, 168);
  }
  cv.setFont(&fonts::lgfxJapanGothicP_24);
  char bat[40];
  snprintf(bat, sizeof(bat), "電池 %d%%%s", batteryPct(), charging() ? " 充電中" : "");
  cv.setTextColor(batteryPct() < 20 && !charging() ? C_ERR : C_FG);
  cv.drawString(bat, CX, 204);
  if (failedBoot) {
    cv.setFont(&fonts::lgfxJapanGothicP_16);
    cv.setTextColor(C_WARN);
    cv.drawString(fit(failedReason, ui::textWidthAt(B, 226, 16)), CX, 226);
  }
}

void render() {
  cv.fillScreen(C_BG);
  if (view.clock) {
    drawClockFace();
  } else {
    cv.setTextDatum(middle_center);
    cv.setFont(SMALL ? &fonts::lgfxJapanGothicP_20 : &fonts::lgfxJapanGothicP_24);
    cv.setTextColor(view.titleCol);
    cv.drawString(fit(view.title, ui::textWidthAt(B, B.titleY, SMALL ? 20 : 24)), CX, B.titleY);
    cv.setFont(&fonts::lgfxJapanGothicP_16);
    if (SMALL) {   // 見出しの下の 1 行（y=30）。info を並べて 1 行にする（通知があれば下で置き換える）
      String sub = view.info[0];
      if (view.info[1].length()) sub += (sub.length() ? "  " : "") + view.info[1];
      cv.setTextColor(view.info[0].length() ? view.infoCol[0] : view.infoCol[1]);
      if (sub.length()) cv.drawString(fit(sub, ui::textWidthAt(B, 30, 16)), CX, 30);
    } else {
      for (int i = 0; i < 2; i++) {
        if (view.info[i].isEmpty()) continue;
        int y = 72 + i * 22;
        cv.setTextColor(view.infoCol[i]);
        cv.drawString(fit(view.info[i], ui::textWidthAt(B, y, 16)), CX, y);
      }
    }
    if (!view.body.empty()) {
      cv.setFont(SMALL ? &fonts::lgfxJapanGothicP_16 : &fonts::lgfxJapanGothicP_20);
      cv.setTextColor(view.bodyCol);
      for (size_t i = 0; i < view.body.size(); i++) cv.drawString(view.body[i], CX, SMALL ? 36 + (int)i * 22 : 72 + (int)i * 24);
    }
  }
  int count = (int)view.items.size();
  curCells = ui::cells(B, count, view.pinned && board::kHasPinnedRow, nav.top, view.firstSlot);
  for (auto &c : curCells) drawCell(c, c.pinned ? view.pin : view.items[c.item], c.item == nav.focus);
  int vis = B.slots - view.firstSlot;
  if (count > vis) {   // 一覧の位置（細い棒）
    int y0 = ui::slotY(B, view.firstSlot), h = vis * B.rowH + (vis - 1) * B.gap;
    int x = SMALL ? W - 5 : (W + ui::rowMaxW(B)) / 2 + 6;
    cv.fillRoundRect(x, y0, SMALL ? 3 : 4, h, 2, C_CARD);
    int th = max(12, h * vis / count), ty = y0 + (h - th) * nav.top / max(1, count - vis);
    cv.fillRoundRect(x, ty, SMALL ? 3 : 4, th, 2, C_DIM);
  }
  if (SMALL) {   // 通知は見出しの下の 1 行を置き換える（時計の面は一番上の行）
    if (notice.length() || noticeErr.length()) {
      int ny = view.clock ? 10 : 30;
      cv.fillRect(0, ny - 9, W, 18, C_BG);
      cv.setFont(&fonts::lgfxJapanGothicP_16);
      cv.setTextDatum(middle_center);
      cv.setTextColor(noticeErr.length() ? C_ERR : C_WARN);
      cv.drawString(fit(noticeErr.length() ? noticeErr : notice, ui::textWidthAt(B, ny, 16)), CX, ny);
    }
    if (board::kHasBar) drawBar();
    pushScreen();
    return;
  }
  // 操作の早見（画面の下の端）。通知があるときは 1 行目を通知にする
  cv.setFont(&fonts::lgfxJapanGothicP_16);
  cv.setTextDatum(middle_center);
  int hw = ui::textWidthAt(B, B.hintY, 16);
  if (notice.length() || noticeErr.length()) {
    cv.setTextColor(noticeErr.length() ? C_ERR : C_WARN);
    cv.drawString(fit(noticeErr.length() ? noticeErr : notice, hw), CX, B.hintY);
  } else if (board::kHasButtons) {
    cv.setTextColor(C_DIM);
    cv.drawString("黄  短押し:次へ  長押し:前へ", CX, B.hintY);
  }
  if (board::kHasButtons) {
    cv.setTextColor(C_DIM);
    cv.drawString("青  短押し:決定  長押し:戻る", CX, B.hintY + B.hintDy);
  }
  pushScreen();
}

// 長い処理の途中経過（描画だけ。入力は受けない）
void showProgress(const String &title, const String &line, float frac = -1) {
  if (SMALL) {
    cv.fillScreen(C_BG);
    cv.setTextDatum(middle_center);
    cv.setFont(&fonts::lgfxJapanGothicP_24);
    cv.setTextColor(C_ACCENT);
    cv.drawString(fit(title, W - 20), CX, 64);
    cv.setTextColor(C_FG);
    cv.setFont(&fonts::lgfxJapanGothicP_20);
    cv.drawString(fit(line, W - 20), CX, 108);
    if (frac >= 0) {
      cv.drawRoundRect(20, 140, W - 40, 24, 8, C_DIM);
      cv.fillRoundRect(22, 142, (int)((W - 44) * constrain(frac, 0.f, 1.f)), 20, 6, C_ACCENT);
      cv.drawString(String((int)(frac * 100)) + "%", CX, 190);
    }
    pushScreen();
    return;
  }
  cv.fillScreen(C_BG);
  cv.setTextDatum(middle_center);
  cv.setFont(&fonts::lgfxJapanGothicP_24);
  cv.setTextColor(C_ACCENT);
  cv.drawString(title, CX, 90);
  cv.setTextColor(C_FG);
  cv.drawString(fit(line, 340), CX, 200);
  if (frac >= 0) {
    cv.drawRoundRect(83, 250, 300, 24, 8, C_DIM);
    cv.fillRoundRect(85, 252, (int)(296 * constrain(frac, 0.f, 1.f)), 20, 6, C_ACCENT);
    cv.setFont(&fonts::lgfxJapanGothicP_20);
    cv.drawString(String((int)(frac * 100)) + "%", CX, 300);
  }
  pushScreen();
}
void progressCb(float f) {
  static int lastPct = -1;
  int pct = (int)(f * 100);
  if (pct == lastPct || (pct % 2)) return;   // 2% ごとに描く
  lastPct = pct;
  showProgress("入れています", "電源を切らないでください", f);
}

// ------------------------------------------------------------ 画面（リストの中身）
String stateText(const Row &r, uint16_t &col) {
  if (r.blocked) { col = C_ERR; return "ランチャーの更新が必要（USB）"; }
  String sdTag = r.sd ? String("  SD v") + r.sd->version.c_str() : String("");   // 目録の更新あり表示に添える
  if (r.act < 0 && r.sd) { col = C_ACCENT; return String("SD だけ  v") + r.sd->version.c_str() + (r.cat ? "  目録 " + r.cat->version : String("")); }
  if (r.sdUpd) { col = C_WARN; return "v" + r.ver + " -> SD v" + r.sd->version.c_str() + "  更新あり"; }
  if (r.act < 0) { col = C_DIM; return "未導入  ->  " + (r.cat ? r.cat->version : String("-")); }
  if (r.update) { col = C_WARN; return "v" + r.ver + "  更新あり " + r.cat->version + sdTag; }
  col = C_OK;
  return "v" + r.ver + (r.sd ? "  面にある（SD にも）" : "  面にある");
}

Item mk(const String &l1, int id, uint16_t col = C_BTN, bool en = true, const String &l2 = "", uint16_t l2col = C_DIM) {
  Item i;
  i.l1 = l1; i.l2 = l2; i.id = id; i.col = col; i.en = en; i.l2col = l2col;
  return i;
}

uint32_t freeTotal = 0, freeLargest = 0;
void refreshFree() {
  ptable::Layout l;
  freeTotal = freeLargest = 0;
  if (readLayout(l)) { freeTotal = ptable::totalFree(l); freeLargest = ptable::largestFree(l); }
}

View buildView() {
  View v;
  switch (screen) {
    case Screen::Clock:
      v.clock = true;
      v.firstSlot = SMALL ? 1 : 2;
      v.items.push_back(mk("アプリの一覧", B_TO_APPS, C_GO));
      v.pin = mk("メニュー", M_OPEN);
      if (!board::kHasPinnedRow) v.items.push_back(v.pin);
      break;
    case Screen::Apps: {
      buildRows();
      v.title = "アプリ";
      for (size_t i = 0; i < rows.size(); i++) {
        const Row &r = rows[i];
        uint16_t col;
        String st = stateText(r, col);
        int ls = slotByOff(ledger::lastOff());
        bool failedHere = failedBoot && ls >= 0 && slots[ls].id == r.id;
        v.items.push_back(mk((failedHere ? "! " : "") + r.name, B_ROW0 + (int)i, C_CARD, true, st, col));
        if (board::kHasSd) {
          v.items.back().iconSlot = true;
          if (r.sd && !r.sd->icon.empty()) v.items.back().icon = r.sd->icon.data();
        }
      }
      v.items.push_back(mk("メニュー", M_OPEN));
      v.pin = mk("戻る", B_BACK);
      if (rows.empty()) v.info[0] = cfg.ready() ? "アプリがありません。メニューで目録を更新" : "先にメニューで Wi-Fi と組み付けを設定";
      break;
    }
    case Screen::Detail: {
      buildRows();
      Row *r = findRow(detailId);
      if (!r) { screen = Screen::Apps; return buildView(); }
      v.title = r->name;
      if (r->act >= 0) {
        const Slot &s = slots[r->act];
        v.info[0] = String("入っている v") + r->ver + "  " + fmtMB(s.imgLen) + " / " + fmtMB(s.size);
        v.infoCol[0] = C_FG;
      } else {
        v.info[0] = "入っていません";
      }
      String l2 = r->cat ? String("目録 v") + r->cat->version + "  " + fmtMB(r->cat->size) : String("目録にありません");
      if (r->other >= 0) l2 += String("  別の版 v") + slots[r->other].ver;
      v.info[1] = l2;
      v.infoCol[1] = r->update ? C_WARN : C_DIM;
      bool canInstall = r->cat && r->update && !r->blocked && cfg.ready();
      if (r->sd) {
        String l2 = String("v") + r->sd->version.c_str() + "  " + fmtMB(r->sd->size) + (r->sdUpd ? "  新しい版（入れ替え）" : "  本体と違えば写す");
        v.items.push_back(mk("SD から入れて起動", B_SDBOOT, C_GO, true, l2, r->sdUpd ? C_WARN : C_ACCENT));
      }
      String bootL2;
      uint16_t bootCol = C_DIM;
      if (board::kWarnNoShim && r->act >= 0) {
        bool sh = hasShim(r->act);
        bootL2 = sh ? "ランチャーへ戻れる" : "戻れない（USB で戻す）";
        bootCol = sh ? C_OK : C_WARN;
      }
      if (r->sd && r->sd->description.length() && bootL2.isEmpty()) { bootL2 = r->sd->description.c_str(); }
      if (r->sdUpd) { bootL2 = "SD の新しい版を入れて起動"; bootCol = C_WARN; }
      v.items.push_back(mk("起動", B_BOOT, r->sd ? C_BTN : C_GO, r->act >= 0, bootL2, bootCol));
      String why = !r->cat ? "目録にありません" : (r->blocked ? "ランチャーの更新が先" : (!cfg.ready() ? "先に組み付け" : (!r->update ? "最新です" : "")));
      v.items.push_back(mk(r->act >= 0 ? "更新する" : "入れる", B_INSTALL, C_BTN, canInstall, canInstall ? "" : why));
      if (r->other >= 0) v.items.push_back(mk(String("前の版で起動 v") + slots[r->other].ver, B_PREV, failedBoot ? 0x8200 : C_BTN));
      v.items.push_back(mk("削除", B_DEL, C_BTN, r->act >= 0 || r->other >= 0));
      v.pin = mk("戻る", B_BACK);
      break;
    }
    case Screen::Confirm: {
      Row *r = findRow(detailId);
      v.title = "削除しますか？";
      v.titleCol = C_ERR;
      v.firstSlot = 1;
      v.body = {r ? r->name : detailId, "区画を空きに戻します。", "もう一度入れ直せます。"};
      v.items.push_back(mk("削除する", C_DELDO, C_ERR));
      v.pin = mk("やめる", B_BACK);
      v.initFocus = -1;   // 危ない操作は「やめる」から始める
      if (!board::kHasPinnedRow) { v.items.insert(v.items.begin(), v.pin); v.initFocus = 0; }   // 戻る行が無いので「やめる」を先頭の行にする
      break;
    }
    case Screen::ConfirmBoot: {
      v.title = "戻れないアプリです";
      v.titleCol = C_WARN;
      v.firstSlot = 1;
      String nm = bootTarget >= 0 && bootTarget < (int)slots.size() ? nameOfId(slots[bootTarget].id) : String("");
      v.body = {nm, "ランチャーへ自動では戻れません。", "戻すには USB が必要です。"};
      v.items.push_back(mk("やめる", B_BACK));
      v.items.push_back(mk("それでも起動", C_BOOTGO, 0x8200));
      v.initFocus = 0;
      break;
    }
    case Screen::Menu:
      v.title = "メニュー";
      v.items.push_back(mk("Wi-Fi・組み付け", M_WIFI));
      v.items.push_back(mk("目録を更新", M_REFRESH, C_BTN, cfg.ready()));
      v.items.push_back(mk("時刻を合わせる", M_TIME, C_BTN, cfg.wifiSet()));
      v.items.push_back(mk(cfg.autoStart ? "自動起動: 入" : "自動起動: 切", M_AUTO));
      if (board::kHasSd) {
        v.items.push_back(mk("SD を読み直す", M_SDSCAN));
        v.items.push_back(mk("Wi-Fi 転送", M_XFER, C_BTN, cfg.wifiSet(), cfg.wifiSet() ? "ブラウザ・curl から SD へ" : "先に Wi-Fi を設定"));
        v.items.push_back(mk("USB ストレージ", M_USB, C_BTN, true, "SD を PC のドライブにする"));
      }
      v.items.push_back(mk("診断・空き容量", M_DIAG));
      v.pin = mk("戻る", B_BACK);
      break;
    case Screen::Diag: {
      v.title = "診断";
      uint32_t t = ledger::getU("try"), ok = ledger::getU("ok");
      v.items.push_back(mk("診断を送る", M_SENDDIAG, C_BTN, cfg.ready(), cfg.ready() ? "ControlDeck へ" : "先に組み付け"));
      v.items.push_back(mk(String("ランチャー ") + LAUNCHER_VERSION, C_INFO, C_CARD, true, String(resetName(esp_reset_reason())) + "  heap " + ESP.getFreeHeap() + " psram " + ESP.getFreePsram()));
      v.items.push_back(mk(String("電池 ") + batteryPct() + "%" + (charging() ? " 充電中" : ""), C_INFO, C_CARD, true, String(M5.Power.getBatteryVoltage()) + "mV"));
      v.items.push_back(mk("起動の確認", C_INFO, C_CARD, true, String("試行 ") + t + " / 確認 " + ok + (t != ok ? "  !" : ""), t != ok ? C_WARN : C_DIM));
      v.items.push_back(mk("接続", C_INFO, C_CARD, true, String("Wi-Fi ") + (cfg.wifiSet() ? cfg.ssid : String("未設定")) + "  " + (cfg.key.length() ? "組み付け済み" : "未組み付け")));
      if (board::kHasSd) v.items.push_back(mk("マイクロ SD", C_INFO, C_CARD, true, sdApps.empty() ? String("なし（または /apps が空）") : String(sdApps.size()) + " 件のアプリ"));
      v.items.push_back(mk("アプリの空き", C_INFO, C_CARD, true, String("合計 ") + fmtMB(freeTotal) + "  連続 最大 " + fmtMB(freeLargest)));
      for (size_t i = 0; i < slots.size(); i++)
        v.items.push_back(mk(String("ota_") + i + " " + (slots[i].valid ? slots[i].id + " " + slots[i].ver : String("（画像なし）")), C_INFO, C_CARD, true,
                             hex6(slots[i].off) + "  " + fmtMB(slots[i].imgLen) + " / " + fmtMB(slots[i].size)));
      v.pin = mk("戻る", B_BACK);
      break;
    }
    case Screen::ConfirmUsb:
      v.title = "USB ストレージ";
      v.titleCol = C_WARN;
      v.firstSlot = 1;
      v.body = {"SD を PC のドライブにします。", "この間 USB シリアルは切れます。", "終了: 取り外し（イジェクト）", "か 戻る。だめならリセット長押し"};
      v.items.push_back(mk("やめる", B_BACK));
      v.items.push_back(mk("開始する", C_USBGO, C_GO));
      v.initFocus = 0;
      break;
    case Screen::Xfer:
#if defined(BOARD_CORES3)
      if (xferUsb) {
        v.title = "USB ストレージ";
        v.items.push_back(mk("PC にドライブとして接続", C_INFO, C_CARD, true, "終了: 取り外し（イジェクト）か 戻る", C_ACCENT));
        v.items.push_back(mk("読み書き", C_INFO, C_CARD, true, String((unsigned)(usbmsc::ioBytes / 1024)) + " KB", C_FG));
      } else {
        const sdweb::Status &st = sdweb::status();
        v.title = "Wi-Fi 転送";
        v.items.push_back(mk("住所（ブラウザ）", C_INFO, C_CARD, true, String("http://") + WiFi.localIP().toString() + "/", C_ACCENT));
        v.items.push_back(mk("暗証番号", C_INFO, C_CARD, true, sdweb::pin(), C_FG));
        String cur = st.active ? String(st.current) + " " + (st.total ? (int)((uint64_t)st.bytes * 100 / st.total) : 0) + "%" : String("待機中");
        v.items.push_back(mk("状態", C_INFO, C_CARD, true, cur, st.active ? C_WARN : C_DIM));
        v.items.push_back(mk("受け取り", C_INFO, C_CARD, true, String((unsigned)st.files) + " 件  " + fmtMB(st.totalBytes) + (st.lastError[0] ? String("  ! ") + st.lastError : String("")), C_DIM));
      }
#endif
      v.pin = mk("終了", B_BACK);
      v.initFocus = -1;
      break;
    case Screen::Portal:
      v.title = "Wi-Fi・組み付け";
      v.items.push_back(mk("スマホの Wi-Fi でつなぐ先", C_INFO, C_CARD, true, portal::apName(), C_ACCENT));
      v.items.push_back(mk("パスワード", C_INFO, C_CARD, true, portal::apPassword(), C_FG));
      v.items.push_back(mk("設定ページ（開かなければ）", C_INFO, C_CARD, true, "http://192.168.4.1"));
      v.items.push_back(mk("状態", C_INFO, C_CARD, true, portal::lastMessage(), C_WARN));
      v.pin = mk("やめる", B_BACK);
      v.initFocus = -1;
      break;
    case Screen::Result:
      v.title = resultTitle;
      v.titleCol = resultOk ? C_OK : C_ERR;
      v.firstSlot = SMALL ? 2 : 1;
      v.body = resultBody;
      if (resultOk && pendingBoot >= 0) {
        v.items.push_back(mk("今すぐ起動", R_BOOT, C_GO));
        v.pin = mk("あとで", B_BACK);
      } else {
        v.pin = mk("戻る", B_BACK);
        v.initFocus = -1;
      }
      break;
  }
  if (!board::kHasPinnedRow) {   // 固定の「戻る」の行は無い（帯の戻る）。一覧が空なら戻る行を 1 つだけ置く
    if (v.items.empty() && !v.clock) v.items.push_back(v.pin);
    v.pinned = false;
  }
  return v;
}

std::vector<bool> enabledVec() {
  std::vector<bool> e;
  for (auto &i : view.items) e.push_back(i.en);
  return e;
}

void draw() {
  view = buildView();
  nav.setup((int)view.items.size(), view.pinned, B.slots - view.firstSlot);
  if (navReset) {
    navReset = false;
    nav.top = 0;
    nav.focus = view.initFocus < 0 ? (int)view.items.size() : view.initFocus;
    nav.clamp();
    if (nav.focus < (int)view.items.size() && !view.items[nav.focus].en) nav.move(+1, enabledVec());
  }
  render();
}
void go(Screen s) {
  screen = s;
  navReset = true;
  draw();
}

void setResult(bool ok, const String &title, const String &text) {
  resultOk = ok;
  resultTitle = title;
  resultLine = text;
  resultBody.clear();
  cv.setFont(&fonts::lgfxJapanGothicP_20);
  if (SMALL) {
    cv.setFont(&fonts::lgfxJapanGothicP_16);
    resultBody = wrap(text, 36, 22, 16, 5);
  } else {
    resultBody = wrap(text, 72, 24, 20, 4);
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
  if (!cfg.wifiSet()) { setNotice("Wi-Fi が未設定です", true); return false; }
  showProgress("つないでいます", cfg.ssid);
  if (!ctl::wifiConnect(cfg, 20000)) {
    ctl::wifiOff();
    setNotice("Wi-Fi につながりません", true);
    logErr("wifi connect failed");
    return false;
  }
  return true;
}

bool refreshCatalog() {
  if (!cfg.ready()) { setNotice("先に Wi-Fi と組み付けを設定してください", true); return false; }
  if (!connectWifi()) return false;
  showProgress("目録を取っています", cfg.url);
  String err;
  int n = ctl::fetchApps(cfg, catalog, err);
  if (n < 0) {
    setNotice("目録を取れません: " + err, true);
    logErr("catalog: " + err);
    sendDiag();
    ctl::wifiOff();
    return false;
  }
  catalogLoaded = true;
  String how;
  uint32_t sn = ledger::getU("sn");
  if (!clockKnown() || (clockKnown() && time(nullptr) - (time_t)sn > 86400)) syncTime(how);   // 時刻は 1 日 1 回まで
  sendDiag();   // 状態の更新のついで（同じ接続）
  ctl::wifiOff();
  setNotice(String(n) + " 件のアプリがあります");
  return true;
}

// 入らないときの説明: あと何 MB・何を消せば入るか
String noSpaceText(const ptable::Plan &p, const String &name) {
  String s = name + " は " + fmtMB(p.need) + " 要ります。";
  if (!p.msg.empty()) return String(p.msg.c_str()) + "。何かを削除してください。";
  if (p.fragmented) s += String("空きは合計 ") + fmtMB(p.freeTotal) + " ありますが細切れで、連続は " + fmtMB(p.freeLargest) + " です。";
  else s += String("連続した空きは ") + fmtMB(p.freeLargest) + "、あと " + fmtMB(p.shortBytes + 52429) + " 足りません。";
  if (p.hints.empty()) {
    s += "どれを削除しても入りません。";
  } else {
    s += "削除すると入る: ";
    for (size_t i = 0; i < p.hints.size(); i++) {
      int k = slotByOff(p.hints[i]);
      String nm = k >= 0 ? (slots[k].known ? nameOfId(slots[k].id) : String("不明のアプリ")) : String("?");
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

void runInstall(const InstallReq &q) {
  const String &id = q.id;
  String why = batteryRefusal();
  if (why.length()) { setNotice(why, true); return; }
  ptable::Layout cur;
  if (!readLayout(cur)) { setNotice("区画表を読めません", true); return; }
  int act = actSlot(id);
  ptable::Plan plan = ptable::planInstall(cur, act >= 0 ? (int64_t)slots[act].off : -1, q.size);
  // 面が足りない: SD に元がある別のアプリを、最後に使った順の古い方から空ける（SD から戻せる。元が無いアプリは動かさない）
  std::vector<uint32_t> victims;
  String evicted;
  if (plan.kind == ptable::Kind::Failed && board::kHasSd) {
    std::vector<applru::Cand> cands;
    for (auto &s : slots) {
      if (!s.valid || s.id == id) continue;
      bool backed = false;
      for (auto &a : sdApps) backed |= s.known && s.id == a.id.c_str();
      cands.push_back({s.off, ledger::getU(ledger::useKey(s.off).c_str(), 0), backed});
    }
    if (applru::chooseVictims(cur, act >= 0 ? (int64_t)slots[act].off : -1, q.size, cands, victims) && !victims.empty()) {
      ptable::Layout reduced = cur;
      for (uint32_t v : victims) reduced = ptable::withoutApp(reduced, v);
      plan = ptable::planInstall(reduced, act >= 0 ? (int64_t)slots[act].off : -1, q.size);
      for (uint32_t v : victims) {
        int k = slotByOff(v);
        evicted += (evicted.length() ? "、" : "") + (k >= 0 ? nameOfId(slots[k].id) : String("?"));
      }
      Serial.printf("[lru] make room: %u apps (%s)\n", (unsigned)victims.size(), evicted.c_str());
    }
  }
  if (plan.kind == ptable::Kind::Failed) {
    setResult(false, "入りません", noSpaceText(plan, q.name));
    pendingBoot = -1;
    lastInstallMsg = "no space for " + id;
    go(Screen::Result);
    return;
  }
  if (!q.fromSd() && !connectWifi()) return;
  ledger::put(ledger::partKey(plan.off).c_str(), "");   // 書き始めたら、前の名乗りは無効
  ledger::remove(ledger::shaKey(plan.off).c_str());
  ledger::remove(confirmKey(plan.off).c_str());          // 中身が変わるので「戻れない」の確認も取り消す
  showProgress("入れています", "電源を切らないでください", 0);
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
    setResult(false, "入りませんでした", err);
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
    setResult(true, "入れました", q.name + " v" + q.version + "（" + hex6(plan.off) + "）");
    if (!q.fromSd()) { sendDiag(); ctl::wifiOff(); }
    scanSlots();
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
  for (uint32_t v : victims) {   // 空けた区画の台帳を片づける（表から外れる）
    int k = slotByOff(v);
    if (k >= 0 && ledger::getU(ledger::offKey(slots[k].id).c_str(), ledger::kNone) == v) ledger::remove(ledger::offKey(slots[k].id).c_str());
    ledger::put(ledger::partKey(v).c_str(), "");
    ledger::remove(ledger::shaKey(v).c_str());
    ledger::remove(ledger::useKey(v).c_str());
    ledger::remove(confirmKey(v).c_str());
  }
  ledger::put("pend", id + "|" + q.version + "|" + String((uint32_t)plan.off) + "|" + String(plan.removesOld ? (uint32_t)plan.oldOff : 0u) + "|");
  ledger::put("res", String("1|入れました|") + q.name + " v" + q.version + "（" + hex6(plan.off) + "）" + (evicted.length() ? String(" 空けた: ") + evicted + "（SD から戻せます）" : String("")) + "|" + String((uint32_t)plan.off));
  if (q.bootAfter) ledger::put("bga", id);   // 再起動したら、そのまま起動する
  if (!applyTable(cur, plan.next, true)) {
    ledger::remove("pend");
    ledger::remove("res");
    ledger::remove("bga");
    setResult(false, "入りませんでした", "書いた後の区画表の更新に失敗しました。もう一度試してください");
    pendingBoot = -1;
    go(Screen::Result);
  }
}

void installApp(const String &id) {
  const ctl::App *a = findCat(id);
  if (!a) { setNotice("目録にありません", true); return; }
  InstallReq q;
  q.app = *a;   // 取り直しで目録が入れ替わっても使えるよう写す
  q.id = id; q.name = a->name; q.version = a->version; q.sha = a->sha256; q.size = a->size;
  if (a->minLauncher.length() && ctl::cmpVer(a->minLauncher, LAUNCHER_VERSION) > 0) {
    setNotice("ランチャーの更新（USB）が先に必要です", true);
    return;
  }
  runInstall(q);
}

// SD から入れて起動。本体に同じ id の像が無い・中身（sha256）が違うときだけ写す。同じなら写さずに起動
#if !defined(BOARD_CORES3)
void sdBoot(const String &, bool = true) {}
#else
// bootAfter=false: 入れるだけ（USB シリアルの install）。成功は lastInstallMsg が "installed" で始まる
void sdBoot(const String &id, bool bootAfter = true) {
  Row *r = findRow(id);
  if (!r || !r->sd) { setNotice("SD にありません", true); return; }
  sdcat::App a = *r->sd;
  String name = a.name.c_str();
  showProgress("SD を読んでいます", name);   // この後 SD を読み終わるまで画面は更新しない（同じバス）
  uint8_t *buf = nullptr;
  String sha;
  String err = sdstore::load(a, buf, sha);
  if (!err.isEmpty()) {
    lastInstallMsg = "sd load failed " + id + ": " + err;
    logErr(lastInstallMsg);
    setResult(false, "SD から入りませんでした", err);
    pendingBoot = -1;
    go(Screen::Result);
    return;
  }
  int act = actSlot(id);
  std::string instSha;
  if (act >= 0 && slots[act].size >= a.size) {
    showProgress("照合しています", name);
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

void removeApp(const String &id) {
  String why = batteryRefusal();
  if (why.length()) { setNotice(why, true); go(Screen::Detail); return; }
  ptable::Layout cur;
  if (!readLayout(cur)) { setNotice("区画表を読めません", true); go(Screen::Detail); return; }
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
  ledger::put("res", String("1|削除しました|") + nm + " を削除して、区画を空きに戻しました。|-1");
  lastInstallMsg = "removed " + id;
  if (!applyTable(cur, next, true)) {
    ledger::remove("res");
    for (auto &s : slots) if (s.valid && s.id == id) installer::invalidate(s.off);
    scanSlots();
    setNotice("区画表を更新できません。画像だけ無効にしました", true);
    go(Screen::Apps);
  }
}

// 初回（旧版の 3 面の表）の移し替え: 入っているアプリの中身は動かさず、区画を「中身＋余裕」へ縮め、空の区画は表から外す。
// 電池 50% 以上か充電中のときだけ。冪等（途中で電源が切れても、次の起動で同じ表になる）。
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
  if (batteryRefusal().length()) { Serial.println("[pt] migrate postponed: battery"); setNotice("区画の整理は充電中か電池 50% 以上のときに行います"); return; }
  Serial.println("[pt] migrating partition table (v1 -> v2)");
  ledger::putU("ptv", 2);   // 失敗しても再試行しない（表が変わらなければ以後は元のまま動く）。書けたら再起動
  if (!applyTable(cur, next, false)) {
    ledger::remove("ptv");
    logErr("migrate failed");
  }
}

void runPortal();
void runXfer();
void runUsb();
void serialPoll();

// マイクロ SD の /apps を読み直す（CoreS3。SD が無ければ空 = SD の行は出ない）。アプリの一覧を開くたびに呼ぶ
bool sdPresent = false;   // 直近の読み取りでカードが読めたか
void rescanSd() {
#if defined(BOARD_CORES3)
  sdPresent = sdstore::scan(sdApps);
  Serial.printf("[sd] card=%d apps=%u\n", sdPresent, (unsigned)sdApps.size());
#endif
}

// ------------------------------------------------------------ 入力の処理
void doBack() {
  setNotice("");
  switch (screen) {
    case Screen::Clock: break;
    case Screen::Apps: go(Screen::Clock); break;
    case Screen::Detail: go(Screen::Apps); break;
    case Screen::Menu: go(Screen::Apps); break;
    case Screen::Diag: go(Screen::Menu); break;
    case Screen::Confirm: go(Screen::Detail); break;
    case Screen::ConfirmBoot: bootTarget = -1; go(Screen::Detail); break;
    case Screen::Result: pendingBoot = -1; go(Screen::Apps); break;
    case Screen::ConfirmUsb: go(Screen::Menu); break;
    case Screen::Xfer: break;     // runXfer・runUsb の中で扱う
    case Screen::Portal: break;   // runPortal の中で扱う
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
    case B_TO_APPS: if (sdPresent) rescanSd(); go(Screen::Apps); break;   // カードが入っていたときだけ読み直す（無いときは画面のちらつきを避ける。入れたら メニュー > SD を読み直す）
    case M_OPEN: setNotice(""); go(Screen::Menu); break;
    case B_BOOT:
      if (r && r->act >= 0) {
        if (r->sdUpd && board::kHasSd) sdBoot(r->id);   // SD に新しい版がある: 起動のとき入れ替える
        else launchSlot(r->act);
      }
      break;
    case B_PREV: if (r && r->other >= 0) launchSlot(r->other); break;
    case B_SDBOOT: sdBoot(detailId); break;
    case C_BOOTGO:
      if (bootTarget >= 0 && bootTarget < (int)slots.size()) {
        ledger::put(confirmKey(slots[bootTarget].off).c_str(), "1");   // この区画では、もう聞かない
        bootSlot(bootTarget);
      }
      break;
    case B_INSTALL: if (r) { String i2 = r->id; installApp(i2); if (screen == Screen::Detail) draw(); } break;
    case B_DEL: go(Screen::Confirm); break;   // 削除は確認の画面を挟む（既定のフォーカスは「やめる」）
    case C_DELDO: removeApp(detailId); break;
    case M_WIFI: runPortal(); break;
    case M_XFER: runXfer(); break;
    case M_USB: go(Screen::ConfirmUsb); break;
    case C_USBGO: runUsb(); break;
    case M_REFRESH: refreshCatalog(); go(Screen::Apps); break;
    case M_TIME: {
      String how;
      bool ok = connectWifi() && syncTime(how);
      if (ok) setNotice("時刻を合わせました（" + how + "）");
      else if (noticeErr.isEmpty()) setNotice("時刻を合わせられません", true);
      ctl::wifiOff();
      draw();
      break;
    }
    case M_AUTO: cfg.autoStart = !cfg.autoStart; store::setAuto(cfg.autoStart); draw(); break;
    case M_SDSCAN:
      showProgress("SD を読んでいます", "");
      rescanSd();
      setNotice(!sdPresent ? "SD が見つかりません" : (String(sdApps.size()) + " 件のアプリが SD にあります"), !sdPresent);
      draw();
      break;
    case M_DIAG: setNotice(""); refreshFree(); go(Screen::Diag); break;
    case M_SENDDIAG: {
      bool ok = connectWifi() && sendDiag();
      if (ok) setNotice("ControlDeck へ送りました");
      else if (noticeErr.isEmpty()) setNotice("送れませんでした", true);
      ctl::wifiOff();
      draw();
      break;
    }
    case R_BOOT: if (pendingBoot >= 0) { int k = slotByOff(pendingBoot); if (k >= 0) launchSlot(k); } break;
    default: break;
  }
}

void activateItem(int idx) {
  const Item *it = idx < (int)view.items.size() ? &view.items[idx] : (view.pinned && idx == (int)view.items.size() ? &view.pin : nullptr);
  if (!it || !it->en) return;
  dispatch(it->id);
}

void handleInput(const ui::Input &in) {
  using ui::Action;
  if (in.a == Action::None) return;
  if (in.a != Action::Scroll && (notice.length() || noticeErr.length())) setNotice("");
  switch (in.a) {
    case Action::Next: nav.move(+1, enabledVec()); render(); break;
    case Action::Prev: nav.move(-1, enabledVec()); render(); break;
    case Action::Select: activateItem(nav.focus); break;
    case Action::Back: doBack(); break;
    case Action::Scroll: nav.scroll(in.rows); render(); break;
    case Action::Tap: {
      int h = ui::hitTest(B, curCells, in.x, in.y);
      if (h >= 0) {
        nav.focus = curCells[h].item;
        activateItem(nav.focus);   // タップした行は、その場で決定
      } else if (screen == Screen::Clock) {
        dispatch(B_TO_APPS);   // 時計の面のどこを押しても一覧へ
      }
      break;
    }
    default: break;
  }
}

void runPortal() {
  portal::begin(cfg);
  go(Screen::Portal);
  uint32_t lastDraw = 0;
  bool leave = false;
  while (!leave) {
    M5.update();
    portal::loop();
    bool held;
    ui::Input in = reader.poll(millis(), true, held);
    if (in.a == ui::Action::Back || in.a == ui::Action::Select || in.a == ui::Action::Next || in.a == ui::Action::Prev || in.a == ui::Action::Scroll) {
      if (in.a == ui::Action::Next) { nav.move(+1, enabledVec()); render(); }
      else if (in.a == ui::Action::Prev) { nav.move(-1, enabledVec()); render(); }
      else if (in.a == ui::Action::Scroll) { nav.scroll(in.rows); render(); }
      else if (in.a == ui::Action::Back || nav.focus >= (int)view.items.size()) leave = true;
    } else if (in.a == ui::Action::Tap) {
      int h = ui::hitTest(B, curCells, in.x, in.y);
      if (h >= 0 && curCells[h].pinned) leave = true;
    }
    if (portal::finished()) { setNotice("保存しました"); break; }
    if (millis() - lastDraw > 800) { lastDraw = millis(); draw(); }
    delay(5);
  }
  portal::end();
  store::load(cfg);
  go(Screen::Menu);
}

// 転送の画面の共通の入力処理。戻る（帯の戻る・固定の行）なら true
bool xferInput() {
  bool held;
  ui::Input in = reader.poll(millis(), true, held);
  if (in.a == ui::Action::Back) return true;
  if (in.a == ui::Action::Select && nav.focus >= (int)view.items.size()) return true;
  if (in.a == ui::Action::Tap) {
    int h = ui::hitTest(B, curCells, in.x, in.y);
    if (h >= 0 && curCells[h].pinned) return true;
  }
  return false;
}

#if defined(BOARD_CORES3)
// Wi-Fi 転送: HTTP サーバー（別タスク）を立てて、画面に住所と暗証番号を出す。この間も USB シリアルの命令は使える（併用）。
void runXfer() {
  if (!connectWifi()) return;
  if (!sdstore::begin()) { ctl::wifiOff(); setNotice("SD を読めません", true); return; }
  setCpuFrequencyMhz(240);
  if (!sdweb::begin()) { setCpuFrequencyMhz(80); ctl::wifiOff(); setNotice("サーバーを起動できません", true); return; }
  xferUsb = false;
  go(Screen::Xfer);
  uint32_t lastDraw = 0, lastRev = sdweb::status().appsRev;
  bool leave = false;
  while (!leave) {
    M5.update();
    serialPoll();
    leave = xferInput();
    if (millis() - lastDraw > 500) { lastDraw = millis(); draw(); }
    delay(5);
  }
  uint32_t files = sdweb::status().files;
  bool appsChanged = sdweb::status().appsRev != lastRev;
  sdweb::end();
  ctl::wifiOff();
  setCpuFrequencyMhz(80);
  rescanSd();
  scanSlots();
  setNotice(String(files) + " 件受け取りました" + (appsChanged ? "。SD のアプリを読み直しました" : ""));
  go(Screen::Menu);
}

// USB ストレージ: SD を PC のドライブにする。終わったら PHY を戻して再起動する（戻らない）
void runUsb() {
  showProgress("USB ストレージ", "準備しています");
  if (!usbmsc::begin()) { setNotice("SD を読めません", true); go(Screen::Menu); return; }
  xferUsb = true;
  go(Screen::Xfer);
  uint32_t lastDraw = 0;
  bool leave = false;
  while (!leave) {
    M5.update();
    leave = xferInput();
    if (usbmsc::ejected && millis() - usbmsc::lastIo > 1500) leave = true;   // PC が取り外した
    if (millis() - lastDraw > 1000) { lastDraw = millis(); draw(); }
    delay(5);
  }
  showProgress("USB ストレージ", "終了しています");
  ledger::put("res", "1|USB ストレージを終了|SD を読み直します。|-1");   // 再起動後に結果を出し、自動起動はしない
  usbmsc::finishAndRestart();
}
#else
void runXfer() {}
void runUsb() {}
#endif

// ------------------------------------------------------------ USB のシリアル（最小のコマンド）
// wifi scan: 保存した Wi-Fi と同じ名前の AP を調べて 1 行の JSON で返す（つながらない理由の切り分け用。パスワードは扱わない）。
// 他の AP は名前を出さず数だけ。BSSID は末尾 2 バイトだけ。例 {"ok":1,"same":2,"others":9,"aps":[{"rssi":-48,"ch":6,"auth":3,"bssid":"..:A1:B2"}]}
// auth は wifi_auth_mode_t（3=WPA2、4=WPA/WPA2、6=WPA3、7=WPA2/WPA3）。同名の AP が複数・電波が -80dBm より弱いと reason 15 になりやすい
void wifiScanReport() {
  if (!cfg.wifiSet()) { Serial.println("{\"ok\":0,\"error\":\"no ssid\"}"); return; }
  bool wasOff = WiFi.getMode() == WIFI_OFF;
  if (wasOff) WiFi.mode(WIFI_STA);
  int n = WiFi.scanNetworks(false, true);
  if (n < 0) { Serial.println("{\"ok\":0,\"error\":\"scan failed\"}"); if (wasOff) ctl::wifiOff(); return; }
  String aps;
  int same = 0;
  for (int i = 0; i < n; i++) {
    if (WiFi.SSID(i) != cfg.ssid) continue;
    const uint8_t *b = WiFi.BSSID(i);
    char e[96];
    snprintf(e, sizeof(e), "%s{\"rssi\":%d,\"ch\":%d,\"auth\":%d,\"bssid\":\"..:%02X:%02X\"}", same ? "," : "", (int)WiFi.RSSI(i),
             (int)WiFi.channel(i), (int)WiFi.encryptionType(i), b ? b[4] : 0, b ? b[5] : 0);
    aps += e;
    same++;
  }
  WiFi.scanDelete();
  if (wasOff) ctl::wifiOff();
  Serial.printf("{\"ok\":1,\"same\":%d,\"others\":%d,\"aps\":[%s]}\n", same, n - same, aps.c_str());
}

void serialHelp() {
  Serial.println("ControlDeck launcher " LAUNCHER_VERSION);
  Serial.println("commands: ver | slots | pt | ledger | wifi | sd | diag | erase <ota_N の N> | help");
#if defined(BOARD_CORES3)
  Serial.println("sd files: caps | ls [-r] <dir> | put <path> <size> <crc32> | get <path> | sha <path> | rm <path> | mkdir <path> | install <id> | boot <id>");
#endif
}
void serialCommand(String line) {
  line.trim();
  if (line.isEmpty()) return;
  if (line == "ver") {
    Serial.printf("launcher %s reset=%s heap=%u psram=%u\n", LAUNCHER_VERSION, resetName(esp_reset_reason()), ESP.getFreeHeap(), ESP.getFreePsram());
  } else if (line == "slots") {
    for (size_t i = 0; i < slots.size(); i++)
      Serial.printf("ota_%d off=0x%06X size=0x%06X valid=%d img=%u id=%s ver=%s\n", (int)i, slots[i].off, slots[i].size, slots[i].valid, slots[i].imgLen, slots[i].id.c_str(), slots[i].ver.c_str());
  } else if (line == "pt") {
    ptable::Layout l;
    if (readLayout(l, false)) {
      Serial.print(ptable::dump(l, "partition table (flash)").c_str());
      Serial.printf("free total=%u largest=%u\n", ptable::totalFree(l), ptable::largestFree(l));
    }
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
    if (d["url"].is<const char *>()) { String u = d["url"].as<String>(); while (u.endsWith("/")) u.remove(u.length() - 1); next.url = u; }
    if (d["key"].is<const char *>()) next.key = d["key"].as<String>();
    if (d["name"].is<const char *>() && d["name"].as<String>().length()) next.name = d["name"].as<String>().substring(0, 32);
    if (next.url.length() && !next.url.startsWith("http://") && !next.url.startsWith("https://")) { Serial.println("{\"ok\":0,\"error\":\"bad url\"}"); return; }
    cfg = next;
    store::save(cfg);
    catalogLoaded = false;
    Serial.printf("{\"ok\":1,\"ssid\":\"%s\",\"url\":\"%s\",\"key\":%d,\"name\":\"%s\"}\n", cfg.ssid.c_str(), cfg.url.c_str(), cfg.key.length() ? 1 : 0, cfg.name.c_str());
    if (screen == Screen::Menu || screen == Screen::Clock) draw();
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
    if (!up) { ctl::wifiOff(); Serial.printf("{\"ok\":0,\"stage\":\"wifi\",\"status\":%d,\"reason\":%d}\n", st, (int)lastReason); return; }
    String ip = WiFi.localIP().toString();
    int rssi = WiFi.RSSI();
    String err;
    int n = cfg.ready() ? ctl::fetchApps(cfg, catalog, err) : -1;
    if (n >= 0) catalogLoaded = true;
    ctl::wifiOff();
    if (n < 0) Serial.printf("{\"ok\":0,\"stage\":\"controldeck\",\"ip\":\"%s\",\"rssi\":%d,\"error\":\"%s\"}\n", ip.c_str(), rssi, cfg.ready() ? err.c_str() : "no key");
    else Serial.printf("{\"ok\":1,\"ip\":\"%s\",\"rssi\":%d,\"apps\":%d}\n", ip.c_str(), rssi, n);
  } else if (line == "wifi scan") {
    wifiScanReport();
  } else if (line == "wifi") {   // パスワードと鍵は出さない
    Serial.printf("ssid=%s url=%s key=%s name=%s tz=%d\n", cfg.ssid.c_str(), cfg.url.c_str(), cfg.key.length() ? "set" : "none", cfg.name.c_str(), cfg.tzMin);
  } else if (line == "sd") {
    rescanSd();
    for (auto &a : sdApps) Serial.printf("sd: id=%s name=%s ver=%s size=%u sha=%s\n", a.id.c_str(), a.name.c_str(), a.version.c_str(), a.size, a.sha256.c_str());
    Serial.printf("sd apps=%u\n", (unsigned)sdApps.size());
  } else if (line == "diag") {
    Serial.println(buildDiag());
  } else if (line.startsWith("erase ")) {
    int i = line.substring(6).toInt();
    if (i < 0 || i >= (int)slots.size()) { Serial.println("bad slot"); return; }
    installer::invalidate(slots[i].off);
    ledger::put(ledger::partKey(slots[i].off).c_str(), "");
    scanSlots();
    Serial.printf("erased ota_%d (image invalidated; partition kept)\n", i);
#if defined(BOARD_CORES3)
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
    if (c == '\n' || c == '\r') { serialCommand(buf); buf = ""; }
    else if (buf.length() < 1024) buf += c;   // prov の JSON（Wi-Fi・住所・鍵）が入る長さ
  }
}

// ------------------------------------------------------------ 起動
// 自動起動してよいか。最後に起動した区画が有効で、前回確認できていて、異常終了で戻ったのではなく、アプリが自分で戻ったのでもないとき
bool wantAuto(int &slot, bool stayFlag) {
  esp_reset_reason_t r = esp_reset_reason();
  if (ledger::lastBootFailed()) {
    failedBoot = true;
    failedReason = "前の起動は確認できませんでした";
  } else if (r == ESP_RST_PANIC || r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT || r == ESP_RST_BROWNOUT) {
    failedBoot = true;
    failedReason = String("異常終了で戻りました（") + resetName(r) + "）";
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
bool splashStay(int slot) {
  String name = slots[slot].known ? slots[slot].id : String("アプリ");
  if (const ctl::App *a = findCat(slots[slot].id)) name = a->name;
  uint32_t t0 = millis();
  // PC が USB から再起動させたとき（ControlDeck の USB 設定・sdctl）は、命令が届くのを長めに待つ。
  // USB から 1 行でも届いたらランチャーに留まる（読むのは後の serialPoll。ここでは消さない）
  const uint32_t waitMs = esp_reset_reason() == ESP_RST_USB ? AUTO_SPLASH_USB_MS : AUTO_SPLASH_MS;
  M5.update();
  while (millis() - t0 < waitMs) {
    M5.update();
    if ((board::kHasButtons && (M5.BtnA.wasPressed() || M5.BtnB.wasPressed())) || M5.Touch.getDetail().wasPressed()) return true;
    if (Serial.available()) return true;
    float f = (float)(millis() - t0) / waitMs;
    cv.fillScreen(C_BG);
    cv.setTextDatum(middle_center);
    if (SMALL) {
      cv.setFont(&fonts::lgfxJapanGothicP_28);
      cv.setTextColor(C_FG);
      cv.drawString(fit(name, W - 20), CX, 84);
      cv.setFont(&fonts::lgfxJapanGothicP_24);
      cv.setTextColor(C_ACCENT);
      cv.drawString("を起動します", CX, 124);
      cv.drawRoundRect(30, 160, W - 60, 14, 6, C_DIM);
      cv.fillRoundRect(32, 162, (int)((W - 64) * f), 10, 4, C_ACCENT);
      cv.setFont(&fonts::lgfxJapanGothicP_20);
      cv.setTextColor(C_DIM);
      cv.drawString("画面をさわるとランチャーに留まる", CX, 204);
      pushScreen();
      delay(20);
      continue;
    }
    cv.setFont(&fonts::lgfxJapanGothicP_28);
    cv.setTextColor(C_FG);
    cv.drawString(name, CX, 160);
    cv.setFont(&fonts::lgfxJapanGothicP_24);
    cv.setTextColor(C_ACCENT);
    cv.drawString("を起動します", CX, 204);
    cv.drawRoundRect(103, 250, 260, 14, 6, C_DIM);
    cv.fillRoundRect(105, 252, (int)(256 * f), 10, 4, C_ACCENT);
    cv.setFont(&fonts::lgfxJapanGothicP_20);
    cv.setTextColor(C_DIM);
    cv.drawString("タッチ・黄・青でランチャーに留まる", CX, 310);
    pushScreen();
    delay(20);
  }
  return false;
}

void setBright(uint8_t v) { M5.Display.setBrightness(v); }
}  // namespace

void setup() {
  auto c = M5.config();
  c.output_power = false;
  M5.begin(c);
#if !defined(BOARD_CORES3)
  M5.Power.M5pm1.setLedEnLevel(false);   // 電源の横の緑のライトを消す（コンパニオン・ChaosWatch と同じ。2026-12-05）
#endif
  setCpuFrequencyMhz(80);   // 待ち受けが主。Wi-Fi は 80MHz でも使える
#if defined(BOARD_CORES3)
  Serial.setRxBufferSize(sdremote::kRxBuffer);   // sdremote の put が応答を待たずに先送りする分（Serial.begin の前に）
#endif
  Serial.begin(115200);
  sdlock::handle();   // 画面と SD の直列化のロックを先に作る
  setBright(120);
  cv.setColorDepth(16);
  cv.setPsram(true);
  cv.createSprite(M5.Display.width(), M5.Display.height());
  store::load(cfg);
  scanSlots();
  restoreClockFromRtc();
  maybeMigrate();   // 旧版の表なら、ここで区画表を書き換えて再起動する（戻らない）
  String bga = ledger::get("bga");   // 区画表を書き換えて再起動した後、入れたアプリをそのまま起動する印（SD の「入れて起動」）
  if (bga.length()) {
    ledger::remove("bga");
    int k = actSlot(bga);
    if (k >= 0 && slots[k].valid && !ledger::lastBootFailed()) { launchSlot(k); if (screen == Screen::ConfirmBoot) return; }
  }
  bool stayFlag = ledger::takeFlag("stay");
  bool reqFlag = ledger::takeFlag("req");
  String res = ledger::get("res");   // 区画表を書き換えて再起動したときの結果
  if (res.length()) {
    ledger::remove("res");
    stayFlag = true;
  }
  int autoSlot = -1;
  if (wantAuto(autoSlot, stayFlag) && !splashStay(autoSlot)) {
    if (board::kHasSd) {   // SD に新しい版があれば、起動のとき入れ替える（SD が正本）
      rescanSd();
      buildRows();
      Row *r = findRow(slots[autoSlot].id);
      if (r && r->sdUpd) {
        sdBoot(r->id);
        if (screen == Screen::Result || screen == Screen::ConfirmBoot) return;   // 入れ替えに失敗した・戻れないアプリの確認
      }
    }
    bootSlot(autoSlot);
  }
  lastAct = millis();
  rescanSd();
  refreshFree();
  if (res.length()) {   // 形: ok|題|本文|起動できる区画の開始位置（-1 = なし）
    int a = res.indexOf('|'), b2 = res.indexOf('|', a + 1), c2 = res.indexOf('|', b2 + 1);
    if (a >= 0 && b2 > a && c2 > b2) {
      pendingBoot = res.substring(c2 + 1).toInt();
      if (slotByOff(pendingBoot) < 0) pendingBoot = -1;
      setResult(res.substring(0, a) == "1", res.substring(a + 1, b2), res.substring(b2 + 1, c2));
      go(Screen::Result);
      return;
    }
  }
  if (reqFlag && cfg.ready()) {   // アプリから「更新を頼む」で戻った
    refreshCatalog();
    go(Screen::Apps);
    return;
  }
  // 留まるときの時刻合わせ（1 日 1 回まで。Wi-Fi は終わったらすぐ切る）
  uint32_t sn = ledger::getU("sn");
  if (cfg.wifiSet() && (!clockKnown() || time(nullptr) - (time_t)sn > 86400) && !failedBoot) {
    String how;
    if (connectWifi()) {
      syncTime(how);
      ctl::wifiOff();
    }
    notice = "";
    noticeErr = "";
  }
  go(Screen::Clock);
}

void loop() {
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
      draw();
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
    if (in.a == ui::Action::None || (in.a != ui::Action::Next && in.a != ui::Action::Prev)) render();
  }
#endif
  if (awake) {
    handleInput(in);
    if (screen == Screen::Clock) {   // 分が変わったら描き直す
      struct tm tm;
      localTm(tm);
      if (tm.tm_min != lastMinute) { lastMinute = tm.tm_min; draw(); }
    }
  }
  delay(15);
}
