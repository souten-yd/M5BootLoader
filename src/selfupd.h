// ランチャー自身の Wi-Fi 更新（自己更新）の純粋な部品。Arduino にも実機にも依らない（host の単体試験: test/test_selfupd.cpp）。
// 設計: docs/design.md 19 章。
//
// 流れ（工場の面 = factory。動いているランチャーは自分の面を消せないので、写しを経由する）:
//   1. factory のランチャーが、新しい像をアプリの領域の空き（写しの面）へ取り寄せて照合する（installer の部品）。
//      新しい区画なら区画表に載せて再起動する（アプリの導入と同じ手順）。
//   2. factory のランチャーが写しをもう一度照合し、起動先を写しにして再起動する（Trial）。
//   3. 写しの新しいランチャーが起動できたら（= 新しい版がこの機器で動くと分かったら）、factory を消して写し、読み戻して照合する（Copy）。
//   4. 起動先を factory に戻して再起動する（Clean）。新しい factory が写しを無効にし、写しの区画を表から外す。
// 途中で電源が切れても、記録（NVS cdlaunch の "su"）と「今どこで動いているか」から、次の起動で続きを決める（decide）。
// factory を消し始めた後は、起動先は必ず写し（照合済み・起動できると分かっている新しいランチャー）なので、USB なしで戻れる。
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace selfupd {

// 像の中のランチャーの印。ランチャーは自分の像にこの文字列を持つ（main.cpp の kSelfMark）。
//   "CDLAUNCHER-SELF:1|<機種>|<版>|"   機種は boardq::kBoard と同じ（stopwatch / cores3）
constexpr const char kMarkPrefix[] = "CDLAUNCHER-SELF:1|";
constexpr int kMaxTries = 3;    // factory から写しへ切り替える回数の上限（写しが起動できず戻ってきた回数を含む）
constexpr int kMaxBoots = 3;    // Trial の間に写しが起動した回数の上限（越えたら factory へ戻して中止）
constexpr uint16_t kChipEsp32S3 = 0x0009;   // 像の見出しの chip_id

enum class Phase : uint8_t {
  Idle = 0,
  Staged = 1,   // 写しの面へ取り寄せ中・取り寄せ済み（factory で動く）
  Trial = 2,    // 起動先を写しにした。写しが起動するのを待つ（factory は無傷）
  Copy = 3,     // 写しが factory へ書いている（factory は壊れているかもしれない。起動先は写し）
  Clean = 4,    // factory へ写し終えて照合した。起動先を factory へ戻し、写しを片づける
  Abort = 5,    // 中止（factory は無傷）。写しを片づける
};

inline const char *phaseName(Phase p) {
  switch (p) {
    case Phase::Idle: return "idle";
    case Phase::Staged: return "staged";
    case Phase::Trial: return "trial";
    case Phase::Copy: return "copy";
    case Phase::Clean: return "clean";
    case Phase::Abort: return "abort";
  }
  return "?";
}

// 記録（NVS の 1 つの文字列）。書いてから動く（write-ahead）
struct Rec {
  Phase ph = Phase::Idle;
  uint32_t off = 0;    // 写しの面の開始位置
  uint32_t size = 0;   // 像の大きさ（目録の size）
  uint32_t part = 0;   // 写しの面の大きさ
  bool tmp = false;    // 写しの面は更新のために足した区画（終わったら表から外す）。false = もとからあった空の面を借りた
  uint8_t tries = 0;   // factory から写しへ切り替えた回数
  uint8_t boots = 0;   // Trial / Copy の間に写しが起動した回数
  bool fail = false;   // Abort の理由が失敗か（結果の画面）
  std::string sha;     // 64 桁の 16 進（小文字）
  std::string ver;     // 新しい版
  std::string from;    // 更新前の版（結果の画面）
};

inline std::string encode(const Rec &r) {
  char b[96];
  snprintf(b, sizeof(b), "1|%u|%lx|%lu|%lx|%d|%u|%u|%d|", (unsigned)r.ph, (unsigned long)r.off, (unsigned long)r.size, (unsigned long)r.part, r.tmp ? 1 : 0,
           (unsigned)r.tries, (unsigned)r.boots, r.fail ? 1 : 0);
  return std::string(b) + r.sha + "|" + r.ver + "|" + r.from;
}

inline bool isHex64(const std::string &s) {
  if (s.size() != 64) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}

// 読めない記録は Idle（false）。壊れた記録で factory を触らないため、項目は全部そろっていること
inline bool decode(const std::string &s, Rec &r) {
  r = Rec();
  std::string f[12];
  size_t n = 0, p = 0;
  while (n < 12) {
    size_t q = s.find('|', p);
    if (q == std::string::npos) { f[n++] = s.substr(p); break; }
    f[n++] = s.substr(p, q - p);
    p = q + 1;
  }
  if (n != 12 || f[0] != "1") return false;
  auto num = [](const std::string &x, int base, unsigned long &v) {
    if (x.empty() || x.size() > 10) return false;
    char *e = nullptr;
    v = strtoul(x.c_str(), &e, base);
    return e && *e == 0;
  };
  unsigned long ph, off, size, part, tmp, tries, boots, fail;
  if (!num(f[1], 10, ph) || !num(f[2], 16, off) || !num(f[3], 10, size) || !num(f[4], 16, part) || !num(f[5], 10, tmp) || !num(f[6], 10, tries) ||
      !num(f[7], 10, boots) || !num(f[8], 10, fail))
    return false;
  if (ph < 1 || ph > 5 || tmp > 1 || fail > 1 || tries > 255 || boots > 255) return false;
  if (!isHex64(f[9]) || f[10].empty() || size == 0 || part < size) return false;
  r.ph = (Phase)ph;
  r.off = (uint32_t)off;
  r.size = (uint32_t)size;
  r.part = (uint32_t)part;
  r.tmp = tmp == 1;
  r.tries = (uint8_t)tries;
  r.boots = (uint8_t)boots;
  r.fail = fail == 1;
  r.sha = f[9];
  r.ver = f[10];
  r.from = f[11];
  return true;
}

// ---------------------------------------------------------------- 起動のたびの判断
enum class Running : uint8_t { Factory, Staging, Other };

struct Facts {
  Running running = Running::Factory;
  bool inTable = false;     // 写しの面が区画表に載っている（ota の区画として）
  bool stagingOk = false;   // 写しの面の像が記録の sha256・印と一致する（factory で動くときだけ調べる）
  bool factoryNew = false;  // factory の先頭 size バイトの sha256 が記録と一致する（= factory はもう新しい版）
  bool powerOk = false;     // 充電中か、電池がアプリの導入の条件を満たす
};

enum class Act : uint8_t {
  None,           // 何もしない（記録なし・関係のない起動）
  Forget,         // 記録を消すだけ（写しは区画表に無い・空きのまま）
  SwitchToStaging,// 起動先を写しにして再起動（factory で動く）
  Cleanup,        // 写しを無効にし、足した区画なら表から外して再起動（factory で動く）。記録は Clean / Abort のまま
  Finish,         // 写しを無効にし（表に残っていれば）、記録を消して結果を出す（factory で動く）
  WaitPower,      // 電池を待つ（写しで動く。factory が壊れているかもしれないので、ほかのことはしない）
  CopyToFactory,  // 写しが factory へ書く（写しで動く）。書く前に「起動できた」と bootloader に知らせる
  BootFactory,    // 起動先を factory に戻して再起動（写しで動く。otadata を消す）
};

inline const char *actName(Act a) {
  switch (a) {
    case Act::None: return "none";
    case Act::Forget: return "forget";
    case Act::SwitchToStaging: return "switch";
    case Act::Cleanup: return "cleanup";
    case Act::Finish: return "finish";
    case Act::WaitPower: return "wait-power";
    case Act::CopyToFactory: return "copy";
    case Act::BootFactory: return "boot-factory";
  }
  return "?";
}

struct Step {
  Act act = Act::None;
  Rec next;           // 動く前に書く記録（act が Forget / Finish なら消す）
  bool ok = true;     // Finish のときの結果（成功・失敗）
};

// 写しで動いているとき、setup の最初（画面・電源の部品を動かす前）に呼ぶ。新しい版が画面の初期化などで落ちても、
// 起動の回数が増えて kMaxBoots を越えたら factory（無傷）へ戻す。act が None なら続けて decide() を呼ぶ。
inline Step early(const Rec &r, Running running) {
  Step s;
  s.next = r;
  if (running != Running::Staging || r.ph == Phase::Idle) return s;
  switch (r.ph) {
    case Phase::Trial:
      s.next.boots = (uint8_t)(r.boots + 1);
      if (s.next.boots > kMaxBoots) {   // 写しが何度も途中で落ちた。factory は無傷なので戻して中止
        s.next.ph = Phase::Abort;
        s.next.fail = true;
        s.act = Act::BootFactory;
      }
      return s;
    case Phase::Copy:
      s.next.boots = (uint8_t)(r.boots < 255 ? r.boots + 1 : 255);   // 記録だけ（Copy は中止しない）
      return s;
    case Phase::Clean:
    case Phase::Abort:
      s.act = Act::BootFactory;   // otadata を消す前に電源が切れた
      return s;
    default:
      // 写しの面が、切り替えの記録の前に起動した（ふつうは無い）。factory は触っていないので戻す
      s.next.ph = Phase::Abort;
      s.next.fail = true;
      s.act = Act::BootFactory;
      return s;
  }
}

// 記録と事実から、次の一手を決める。next は「動く前に書く」記録。
inline Step decide(const Rec &r, const Facts &f) {
  Step s;
  s.next = r;
  if (r.ph == Phase::Idle) return s;
  if (f.running == Running::Other) return s;   // 写しでも factory でもない所で動いている（関係のない起動）

  if (f.running == Running::Staging) {
    // 起動の回数と「戻す」の判断は early() が setup の最初に済ませている
    switch (r.ph) {
      case Phase::Trial:
        if (!f.powerOk) { s.act = Act::WaitPower; return s; }
        s.next.ph = Phase::Copy;
        s.act = Act::CopyToFactory;
        return s;
      case Phase::Copy:
        // factory は書きかけかもしれない。写しはもう「起動できる」と分かっている。何度でもやり直す（中止はしない）
        if (!f.powerOk) { s.act = Act::WaitPower; return s; }
        s.act = Act::CopyToFactory;
        return s;
      default:
        s.act = Act::BootFactory;
        if (r.ph != Phase::Clean && r.ph != Phase::Abort) { s.next.ph = Phase::Abort; s.next.fail = true; }
        return s;
    }
  }

  // ---- factory で動いている
  auto giveUp = [&](Step &t) {
    t.next.ph = Phase::Abort;
    t.next.fail = true;
    if (f.inTable && r.tmp) t.act = Act::Cleanup;
    else { t.act = Act::Finish; t.ok = false; }
  };
  switch (r.ph) {
    case Phase::Staged:
      if (!f.inTable) {   // 取り寄せの途中で切れた・表を書く前に切れた。写しは空きにあるだけ
        if (!r.tmp) { giveUp(s); return s; }   // 借りた空の面が表から消えている（ふつうは無い）
        s.act = Act::Forget;
        return s;
      }
      [[fallthrough]];   // 表に載った。切り替える
    case Phase::Trial:
      if (!f.inTable || !f.stagingOk || !f.powerOk || r.tries >= kMaxTries) { giveUp(s); return s; }
      s.next.ph = Phase::Trial;
      s.next.tries = (uint8_t)(r.tries + 1);
      s.next.boots = 0;
      s.act = Act::SwitchToStaging;
      return s;
    case Phase::Copy:
      // 写しが書いている途中で、起動先が factory に戻った（otadata が消えた）。bootloader は検査の通った像しか起動しないので、
      // factory は「古いまま」か「新しく書き終わった」のどちらか
      if (f.factoryNew) { s.next.ph = Phase::Clean; }
      else if (f.inTable && f.stagingOk && r.tries < kMaxTries) {
        s.next.ph = Phase::Trial;
        s.next.tries = (uint8_t)(r.tries + 1);
        s.next.boots = 0;
        s.act = Act::SwitchToStaging;
        return s;
      } else { giveUp(s); return s; }
      [[fallthrough]];   // 書き終わっていた
    case Phase::Clean:
      if (!f.factoryNew) {   // Clean なのに factory が新しくない（ふつうは無い）。写しが無事ならやり直す
        if (f.inTable && f.stagingOk && r.tries < kMaxTries) {
          s.next.ph = Phase::Trial;
          s.next.tries = (uint8_t)(r.tries + 1);
          s.next.boots = 0;
          s.act = Act::SwitchToStaging;
          return s;
        }
        giveUp(s);
        return s;
      }
      s.next.ph = Phase::Clean;
      if (f.inTable && r.tmp) { s.act = Act::Cleanup; return s; }
      s.act = Act::Finish;
      s.ok = true;
      return s;
    case Phase::Abort:
      if (f.inTable && r.tmp) { s.act = Act::Cleanup; return s; }
      s.act = Act::Finish;
      s.ok = !r.fail;
      return s;
    case Phase::Idle:
      return s;
  }
  return s;
}

// ---------------------------------------------------------------- 照合
enum class Reject : uint8_t {
  Ok = 0,
  BadOffer,      // 目録の項目が欠けている（版・sha256・大きさ）
  TooLarge,      // factory の面に入らない
  TooSmall,      // 64KB 未満（像ではない）
  NotNewer,      // 今の版より新しくない
  ShaMismatch,   // 取り寄せた像の sha256 が目録と違う
  NotImage,      // 像の見出しが読めない・長さが大きさを超える
  NoHash,        // 像の末尾に SHA-256 が無い（bootloader が書きかけを見分けられない）
  WrongChip,     // ESP32-S3 の像ではない
  NoMark,        // ランチャーの印が無い（アプリなど別の像）
  WrongBoard,    // 別の機種のランチャー
  WrongVersion,  // 印の版が目録の版と違う
};

inline const char *rejectName(Reject r) {
  switch (r) {
    case Reject::Ok: return "ok";
    case Reject::BadOffer: return "bad-offer";
    case Reject::TooLarge: return "too-large";
    case Reject::TooSmall: return "too-small";
    case Reject::NotNewer: return "not-newer";
    case Reject::ShaMismatch: return "sha-mismatch";
    case Reject::NotImage: return "not-image";
    case Reject::NoHash: return "no-hash";
    case Reject::WrongChip: return "wrong-chip";
    case Reject::NoMark: return "no-mark";
    case Reject::WrongBoard: return "wrong-board";
    case Reject::WrongVersion: return "wrong-version";
  }
  return "?";
}

struct Offer {
  std::string version, sha256, url, board;   // board は任意（あれば自分の機種と一致すること）
  uint32_t size = 0;
};

// "0.4.5" 同士の比較（a が新しければ正）。ctl::cmpVer と同じ規則（数字 4 つまで）
inline int cmpVer(const std::string &a, const std::string &b) {
  size_t i = 0, j = 0;
  for (int k = 0; k < 4; k++) {
    long x = 0, y = 0;
    while (i < a.size() && a[i] >= '0' && a[i] <= '9') x = x * 10 + (a[i++] - '0');
    while (j < b.size() && b[j] >= '0' && b[j] <= '9') y = y * 10 + (b[j++] - '0');
    if (x != y) return x > y ? 1 : -1;
    if (i < a.size() && a[i] == '.') i++;
    if (j < b.size() && b[j] == '.') j++;
  }
  return 0;
}

// 取り寄せる前の照合（目録の項目だけ）。force = 同じ版・古い版でも入れる（USB シリアルの試験用。印の照合は省かない）
inline Reject checkOffer(const Offer &o, const char *board, const char *curVer, uint32_t factoryCap, bool force = false) {
  if (o.version.empty() || !isHex64(o.sha256) || o.size == 0) return Reject::BadOffer;
  if (!o.board.empty() && o.board != board) return Reject::WrongBoard;
  if (o.size < 65536) return Reject::TooSmall;
  if (o.size > factoryCap) return Reject::TooLarge;
  if (!force && cmpVer(o.version, curVer) <= 0) return Reject::NotNewer;
  return Reject::Ok;
}

struct Mark {
  std::string board, ver;
};

// 印の文字列（kMarkPrefix の直後から）を読む: "<機種>|<版>|"
inline bool parseMark(const char *p, size_t n, Mark &m) {
  std::string s(p, n);
  size_t a = s.find('|');
  if (a == std::string::npos || a == 0 || a > 16) return false;
  size_t b = s.find('|', a + 1);
  if (b == std::string::npos || b == a + 1 || b - a - 1 > 24) return false;
  m.board = s.substr(0, a);
  m.ver = s.substr(a + 1, b - a - 1);
  for (char c : m.board)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))) return false;
  for (char c : m.ver)
    if (!((c >= '0' && c <= '9') || c == '.' || c == '-' || (c >= 'a' && c <= 'z'))) return false;
  return true;
}

// 像の [0, len) から印を探す。read(offset, buf, n) は成功なら true。4KB ずつ読み、境目をまたぐ分は持ち越す。
// 印が複数あれば最初のもの。見つからなければ false
template <class Read>
bool findMark(Read read, uint32_t len, Mark &out) {
  constexpr size_t kChunk = 4096, kTail = 64;   // 印の全体（接頭辞＋機種＋版）は 64 バイトに収まる
  const size_t m = sizeof(kMarkPrefix) - 1;
  static uint8_t buf[kChunk + kTail];
  size_t carry = 0;
  for (uint32_t o = 0; o < len; o += kChunk) {
    size_t n = (len - o) < kChunk ? (len - o) : kChunk;
    if (!read(o, buf + carry, n)) return false;
    size_t total = carry + n;
    for (size_t i = 0; i + m <= total; i++) {
      if (buf[i] != (uint8_t)kMarkPrefix[0] || memcmp(buf + i, kMarkPrefix, m) != 0) continue;
      size_t rest = total - i - m;
      if (rest < kTail - m && o + n < len) break;   // 印の後ろが次の塊にまたがる: 持ち越して読み直す
      if (parseMark((const char *)buf + i + m, rest < kTail ? rest : kTail, out)) return true;
    }
    carry = total < kTail ? total : kTail;
    memmove(buf, buf + total - carry, carry);
  }
  return false;
}

// 取り寄せた像の事実（実機では flash から読む・host では試験が組み立てる）
struct ImageInfo {
  std::string sha;        // 書いた像の sha256（読み戻し）
  uint32_t size = 0;      // 書いた大きさ
  uint32_t imgLen = 0;    // 見出しから求めた像の長さ（0 = 像ではない）
  uint16_t chip = 0;      // 見出しの chip_id
  bool hashAppended = false;
  bool markFound = false;
  Mark mark;
};

// 見出しの 24 バイトから chip_id と hash_appended を読む（ESP-IDF の esp_image_header_t）
inline bool readHeader(const uint8_t *h24, uint16_t &chip, bool &hashAppended) {
  if (h24[0] != 0xE9) return false;
  chip = (uint16_t)(h24[12] | (h24[13] << 8));
  hashAppended = h24[23] == 1;
  return true;
}

inline Reject checkImage(const Offer &o, const ImageInfo &im, const char *board) {
  if (im.size != o.size) return Reject::BadOffer;
  if (im.sha != o.sha256) return Reject::ShaMismatch;
  if (im.imgLen == 0 || im.imgLen > im.size) return Reject::NotImage;
  if (!im.hashAppended) return Reject::NoHash;
  if (im.chip != kChipEsp32S3) return Reject::WrongChip;
  if (!im.markFound) return Reject::NoMark;
  if (im.mark.board != board) return Reject::WrongBoard;
  if (im.mark.ver != o.version) return Reject::WrongVersion;
  return Reject::Ok;
}

// ---------------------------------------------------------------- 試験のための「ここで止める」（USB シリアルの selfupdate run --stop-after）
// 止める = 電源が切れたのと同じく、後始末をせずに再起動する
enum class Stop : uint8_t { None, Download, Trial, Half, Copied, Clean };
inline Stop parseStop(const std::string &s) {
  if (s == "download") return Stop::Download;   // 写しへ取り寄せて照合した直後（表に載せる前）
  if (s == "trial") return Stop::Trial;         // 写しが起動した直後（bootloader へ「起動できた」と知らせる前）
  if (s == "half") return Stop::Half;           // factory を消して半分だけ書いたところ
  if (s == "copied") return Stop::Copied;       // factory へ書いて照合した直後（記録を Clean にする前）
  if (s == "clean") return Stop::Clean;         // 記録を Clean にした直後（起動先を factory へ戻す前）
  return Stop::None;
}
inline const char *stopName(Stop s) {
  switch (s) {
    case Stop::None: return "";
    case Stop::Download: return "download";
    case Stop::Trial: return "trial";
    case Stop::Half: return "half";
    case Stop::Copied: return "copied";
    case Stop::Clean: return "clean";
  }
  return "";
}

}  // namespace selfupd
