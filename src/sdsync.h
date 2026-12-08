// SD の素材を ControlDeck から差分更新する、Arduino に依らない純粋な部分（host の単体試験: test/test_sdsync.cpp）。設計: docs/design.md 20 章。
// 目録（GET .../apps/<id>/data-index）は text/plain:
//   CDIDX1 count=<件数> bytes=<合計> rev=<16 桁 hex> root=<SD の置き場> [last=<a,b,c>] [知らない key=value は無視]
//   <size> <crc32 8 桁 hex 小文字> <相対パス>        （パスの昇順・1 行 1 件）
// 数千〜数万件になり得るので、全部を RAM に持たない。目録は届いたそばから 1 行ずつ検査して SD へ書き、
// 前回の記録（同じ形の目録）と新しい目録は、どちらも昇順なので 1 行ずつ読んで突き合わせる（mergeDiff）。
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace sdsync {

constexpr size_t kMaxLine = 400;        // 1 行の長さの上限（これを超える目録は壊れているとみなす）
constexpr size_t kMaxRel = 160;         // 相対パスの長さ
constexpr size_t kMaxRoot = 60;         // root の長さ
constexpr uint32_t kMaxCount = 200000;  // 件数の上限
constexpr size_t kMaxLast = 16;         // last= のパスの数の上限
constexpr uint64_t kSpaceMargin = 4ull * 1024 * 1024;   // SD の空きに残す余裕
// 時間の見込み（実測前の仮の値。実際の速さは進行中に測り直す）
constexpr uint32_t kEstBytesPerSec = 300 * 1024;
constexpr uint32_t kFileWeightBytes = 36 * 1024;   // 1 件ごとの手間（要求と rename）を、同じ時間で取れる大きさに換算

enum class Err : uint8_t {
  Ok = 0, Header, Row, Path, Root, Order, Count, Bytes, Rev, TooLong, Last,
};
inline const char *errName(Err e) {
  switch (e) {
    case Err::Ok: return "ok";
    case Err::Header: return "header";
    case Err::Row: return "row";
    case Err::Path: return "path";
    case Err::Root: return "root";
    case Err::Order: return "order";
    case Err::Count: return "count";
    case Err::Bytes: return "bytes";
    case Err::Rev: return "rev";
    case Err::TooLong: return "toolong";
    case Err::Last: return "last";
  }
  return "?";
}

// ---------------------------------------------------------------- パス
inline bool badChar(unsigned char c) {
  return c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|';
}
// 相対パス: 空・先頭 "/"・"\"・".."・"."・空の部品・末尾 "/"・制御文字・FAT で使えない字・長すぎ・".cdsync" の下・".part" で終わる、を拒否
inline bool validRel(const std::string &p) {
  if (p.empty() || p.size() > kMaxRel || p[0] == '/' || p.back() == '/') return false;
  for (unsigned char c : p)
    if (badChar(c)) return false;
  size_t i = 0;
  bool first = true;
  while (i <= p.size()) {
    size_t e = p.find('/', i);
    if (e == std::string::npos) e = p.size();
    std::string seg = p.substr(i, e - i);
    if (seg.empty() || seg == "." || seg == "..") return false;
    if (first && seg == ".cdsync") return false;
    first = false;
    i = e + 1;
  }
  if (p.size() >= 5 && p.compare(p.size() - 5, 5, ".part") == 0) return false;
  return true;
}
// root: "/" か、"/" で始まり末尾が "/" でないパス（".." などは相対と同じ規則）
inline bool validRoot(const std::string &r) {
  if (r == "/") return true;
  if (r.size() < 2 || r.size() > kMaxRoot || r[0] != '/' || r.back() == '/') return false;
  return validRel(r.substr(1));
}
inline std::string joinRoot(const std::string &root, const std::string &rel) { return root == "/" ? "/" + rel : root + "/" + rel; }
// アプリの id（URL と SD のファイル名に入る）
inline bool validId(const std::string &id) {
  if (id.empty() || id.size() > 32) return false;
  for (size_t i = 0; i < id.size(); i++) {
    char c = id[i];
    bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!(alnum || (i > 0 && (c == '-' || c == '_')))) return false;
  }
  return true;
}
// 記録・作業のファイル名（<root>/.cdsync/<id><ext>）
inline std::string metaPath(const std::string &root, const std::string &id, const char *ext) { return joinRoot(root, ".cdsync/" + id + ext); }
inline std::string metaDir(const std::string &root) { return root == "/" ? "/.cdsync" : root + "/.cdsync"; }

// URL のパス部分（"/" は残し、ASCII の英数と -_.~ 以外を %XX にする）
inline std::string urlEncodePath(const std::string &p) {
  std::string o;
  char b[4];
  for (unsigned char c : p) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' || c == '/') o += (char)c;
    else { snprintf(b, sizeof(b), "%%%02X", c); o += b; }
  }
  return o;
}

// ---------------------------------------------------------------- 行・見出し
struct Row {
  uint32_t size = 0, crc = 0;
  std::string path;
};
inline bool hexN(const std::string &s, size_t n, uint32_t &v) {
  if (s.size() != n) return false;
  v = 0;
  for (char c : s) {
    int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;   // 小文字だけ
    if (d < 0) return false;
    v = v * 16 + d;
  }
  return true;
}
inline bool decU64(const std::string &s, uint64_t &v) {
  if (s.empty() || s.size() > 18) return false;
  v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    v = v * 10 + (c - '0');
  }
  return true;
}
// "<size> <crc> <path>"。パスの検査まで行う
inline Err parseRow(const std::string &line, Row &r) {
  if (line.size() > kMaxLine) return Err::TooLong;
  size_t a = line.find(' ');
  if (a == std::string::npos) return Err::Row;
  size_t b = line.find(' ', a + 1);
  if (b == std::string::npos) return Err::Row;
  uint64_t sz;
  if (!decU64(line.substr(0, a), sz) || sz > 0x7FFFFFFFull) return Err::Row;
  uint32_t crc;
  if (!hexN(line.substr(a + 1, b - a - 1), 8, crc)) return Err::Row;
  std::string p = line.substr(b + 1);
  if (!validRel(p)) return Err::Path;
  r.size = (uint32_t)sz;
  r.crc = crc;
  r.path = p;
  return Err::Ok;
}
inline std::string formatRow(const Row &r) {
  char b[24];
  snprintf(b, sizeof(b), "%u %08x ", (unsigned)r.size, (unsigned)r.crc);
  return std::string(b) + r.path;
}

struct Header {
  uint32_t count = 0;
  uint64_t bytes = 0;
  std::string rev, root;
  std::vector<std::string> last;   // 最後に置くパス（並べた順）
};
// key=value の並び（空白区切り）。= の無い語は直前の値の続き（空白を含むパスのため）。知らない key は呼び出し側が無視する
inline std::vector<std::pair<std::string, std::string>> parseKV(const std::string &rest) {
  std::vector<std::pair<std::string, std::string>> kv;
  size_t i = 0;
  while (i < rest.size()) {
    size_t e = rest.find(' ', i);
    if (e == std::string::npos) e = rest.size();
    std::string tok = rest.substr(i, e - i);
    i = e + 1;
    if (tok.empty() && kv.empty()) continue;
    size_t eq = tok.find('=');
    if (eq != std::string::npos && eq > 0) kv.push_back({tok.substr(0, eq), tok.substr(eq + 1)});
    else if (!kv.empty()) kv.back().second += " " + tok;
  }
  return kv;
}
inline bool validRev(const std::string &s) {
  uint32_t x;
  return s.size() == 16 && hexN(s.substr(0, 8), 8, x) && hexN(s.substr(8), 8, x);
}
// 見出しの検査。kMagic は "CDIDX1"
inline Err parseHeader(const std::string &line, Header &h) {
  if (line.size() > kMaxLine * 8) return Err::TooLong;
  const char magic[] = "CDIDX1 ";
  if (line.compare(0, sizeof(magic) - 1, magic) != 0) return Err::Header;
  h = Header();
  bool gotCount = false, gotBytes = false, gotRev = false, gotRoot = false;
  for (auto &kv : parseKV(line.substr(sizeof(magic) - 1))) {
    uint64_t v;
    if (kv.first == "count") { if (!decU64(kv.second, v) || v > kMaxCount) return Err::Count; h.count = (uint32_t)v; gotCount = true; }
    else if (kv.first == "bytes") { if (!decU64(kv.second, v)) return Err::Bytes; h.bytes = v; gotBytes = true; }
    else if (kv.first == "rev") { if (!validRev(kv.second)) return Err::Rev; h.rev = kv.second; gotRev = true; }
    else if (kv.first == "root") { if (!validRoot(kv.second)) return Err::Root; h.root = kv.second; gotRoot = true; }
    else if (kv.first == "last") {
      size_t i = 0;
      const std::string &s = kv.second;
      while (i < s.size()) {
        size_t e = s.find(',', i);
        if (e == std::string::npos) e = s.size();
        std::string p = s.substr(i, e - i);
        if (!validRel(p) || h.last.size() >= kMaxLast) return Err::Last;
        h.last.push_back(p);
        i = e + 1;
      }
    }   // それ以外の key は無視する（先へ広げられるように）
  }
  return (gotCount && gotBytes && gotRev && gotRoot) ? Err::Ok : Err::Header;
}

// 届いたバイト列を 1 行ずつにする（"\n" 区切り・"\r" は捨てる）。長すぎる行は error
class LineSplitter {
 public:
  template <class F>
  bool feed(const uint8_t *d, size_t n, F onLine) {   // onLine(const std::string&) が false を返したら止める
    for (size_t i = 0; i < n; i++) {
      char c = (char)d[i];
      if (c == '\n') {
        if (!onLine(buf_)) return false;
        buf_.clear();
      } else if (c != '\r') {
        if (buf_.size() >= kMaxLine * 8) return false;
        buf_ += c;
      }
    }
    return true;
  }
  // 最後に改行の無い行が残っていれば渡す
  template <class F>
  bool finish(F onLine) {
    if (buf_.empty()) return true;
    bool ok = onLine(buf_);
    buf_.clear();
    return ok;
  }
 private:
  std::string buf_;
};

// 届いた目録を 1 行ずつ検査する（行の流れ）。見出し → 本文。昇順（同じパスの重複も拒否）・件数・合計を数える
class IndexValidator {
 public:
  Err err = Err::Ok;
  Header hdr;
  uint32_t rows = 0;
  uint64_t bytes = 0;
  bool feedLine(const std::string &line) {
    if (err != Err::Ok) return false;
    if (!haveHeader_) {
      err = parseHeader(line, hdr);
      haveHeader_ = err == Err::Ok;
      return err == Err::Ok;
    }
    if (line.empty()) return true;
    Row r;
    err = parseRow(line, r);
    if (err != Err::Ok) return false;
    if (rows > 0 && !(prev_ < r.path)) { err = Err::Order; return false; }
    prev_ = r.path;
    rows++;
    bytes += r.size;
    if (rows > hdr.count) { err = Err::Count; return false; }
    return true;
  }
  Err finish() {
    if (err != Err::Ok) return err;
    if (!haveHeader_) return err = Err::Header;
    if (rows != hdr.count) return err = Err::Count;
    if (bytes != hdr.bytes) return err = Err::Bytes;
    return Err::Ok;
  }
 private:
  bool haveHeader_ = false;
  std::string prev_;
};

// ---------------------------------------------------------------- 差分（突き合わせ）
enum class Ev : uint8_t {
  Same,    // 前回の記録と同じ（size・crc）。何もしない
  Fetch,   // 前回の記録にあるが size か crc が違う → 取る
  Probe,   // 前回の記録に無い → SD に同じものがあるか確かめ、無ければ取る（初回は SD の crc を計算して、同じなら取らない）
  Delete,  // 前回の記録にあって新しい目録に無い → ランチャーが置いたものだけを消す
};
// 昇順の 2 つの行の流れ（prev = 前回の記録・next = 新しい目録）を 1 行ずつ読んで突き合わせる。
// src は bool(Row &) を返す関数（行があれば true）。emit(Ev, const Row &)。昇順でなければ Err::Order
template <class PrevSrc, class NextSrc, class Emit>
Err mergeDiff(PrevSrc prevSrc, NextSrc nextSrc, Emit emit) {
  Row p, n;
  std::string lastP, lastN;
  bool hp = prevSrc(p), hn = nextSrc(n), firstP = true, firstN = true;
  while (hp || hn) {
    if (hp && !firstP && !(lastP < p.path)) return Err::Order;
    if (hn && !firstN && !(lastN < n.path)) return Err::Order;
    int c = !hp ? 1 : (!hn ? -1 : p.path.compare(n.path));
    if (c < 0) {
      emit(Ev::Delete, p);
      lastP = p.path; firstP = false;
      hp = prevSrc(p);
    } else if (c > 0) {
      emit(Ev::Probe, n);
      lastN = n.path; firstN = false;
      hn = nextSrc(n);
    } else {
      emit((p.size == n.size && p.crc == n.crc) ? Ev::Same : Ev::Fetch, n);
      lastP = p.path; lastN = n.path; firstP = firstN = false;
      hp = prevSrc(p);
      hn = nextSrc(n);
    }
  }
  return Err::Ok;
}

// ---------------------------------------------------------------- 作業の見出し（.work）
struct Work {
  std::string rev, root;
  uint32_t files = 0;     // 取るファイルの数（本文 + last）
  uint64_t bytes = 0;     // 取る合計
  uint32_t body = 0;      // そのうち本文（last より前）の数。残りが last（最後に置く）
  uint32_t dels = 0;
  uint64_t delBytes = 0;
  std::string delRoot;    // 消すものの置き場（前回の root）
};
inline std::string encodeWork(const Work &w) {
  char b[200];
  snprintf(b, sizeof(b), "CDWORK1 rev=%s files=%u bytes=%llu body=%u dels=%u delbytes=%llu root=%s", w.rev.c_str(), (unsigned)w.files, (unsigned long long)w.bytes,
           (unsigned)w.body, (unsigned)w.dels, (unsigned long long)w.delBytes, w.root.c_str());
  return b;
}
inline bool parseWork(const std::string &line, Work &w) {
  const char magic[] = "CDWORK1 ";
  if (line.compare(0, sizeof(magic) - 1, magic) != 0) return false;
  w = Work();
  int got = 0;
  for (auto &kv : parseKV(line.substr(sizeof(magic) - 1))) {
    uint64_t v;
    if (kv.first == "rev") { if (!validRev(kv.second)) return false; w.rev = kv.second; got |= 1; }
    else if (kv.first == "root") { if (!validRoot(kv.second)) return false; w.root = kv.second; got |= 2; }
    else if (kv.first == "files") { if (!decU64(kv.second, v)) return false; w.files = (uint32_t)v; got |= 4; }
    else if (kv.first == "bytes") { if (!decU64(kv.second, v)) return false; w.bytes = v; got |= 8; }
    else if (kv.first == "body") { if (!decU64(kv.second, v)) return false; w.body = (uint32_t)v; got |= 16; }
    else if (kv.first == "dels") { if (!decU64(kv.second, v)) return false; w.dels = (uint32_t)v; got |= 32; }
    else if (kv.first == "delbytes") { if (!decU64(kv.second, v)) return false; w.delBytes = v; got |= 64; }
  }
  return got == 127 && w.body <= w.files;
}

// ---------------------------------------------------------------- 空き・時間
// 取る合計 + 余裕が、SD の空き + 消して空く分に収まるか（置き換えで空く分は数えない＝安全側）
inline bool spaceOk(uint64_t freeBytes, uint64_t fetchBytes, uint64_t delBytes) { return freeBytes + delBytes >= fetchBytes + kSpaceMargin; }
inline uint32_t estimateSec(uint32_t files, uint64_t bytes) { return (uint32_t)((bytes + (uint64_t)files * kFileWeightBytes) / kEstBytesPerSec); }
// 進み具合から残りの秒（重み = バイト + 件数 × kFileWeightBytes）。まだ測れないとき（進んでいない）は見込みを返す
inline uint32_t remainingSec(uint32_t elapsedMs, uint32_t doneFiles, uint64_t doneBytes, uint32_t totalFiles, uint64_t totalBytes) {
  uint64_t w = doneBytes + (uint64_t)doneFiles * kFileWeightBytes;
  uint64_t W = totalBytes + (uint64_t)totalFiles * kFileWeightBytes;
  if (w == 0 || elapsedMs < 2000) return estimateSec(totalFiles - doneFiles, totalBytes - doneBytes);
  if (w >= W) return 0;
  return (uint32_t)((uint64_t)elapsedMs * (W - w) / w / 1000);
}

}  // namespace sdsync
