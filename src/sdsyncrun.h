// SD の素材を ControlDeck から差分更新する実行の部分（CoreS3 だけ）。判断は sdsync.h（host で試験済み）。設計: docs/design.md 20 章。
// 作業の置き場は <root>/.cdsync/ （root は目録の見出し。記録の決まりは設計書）:
//   <id>.idx   前回までに当て終えた目録（= 記録。ランチャーが置いたファイルの一覧。消すのはここに載るものだけ）
//   <id>.new   届いて検査し終えた新しい目録（全部を当て終えたら .idx になる）
//   <id>.work  取るファイルの一覧（本文を昇順 → 最後に置くもの）と見出し。<id>.pos = 何件目まで済んだか（追記・最後の行が有効）
//   <id>.del   消すファイルの一覧（前回の記録にあって新しい目録に無いもの）
// 全部を RAM に持たない（目録は 1 行ずつ読んで SD へ書く・突き合わせも 1 行ずつ）。画面は触らない（進み具合は Cb で呼び出し側へ）。
#pragma once
#include "psbuf.h"
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <WiFi.h>
#include <string>
#include <vector>
#include "ctl.h"
#include "sdfile.h"
#include "sdlock.h"
#include "sdstore.h"
#include "sdsync.h"
#include "store.h"
#include "xfer.h"

namespace sdsyncrun {
using namespace sdsync;

// 進み具合。phase: 0 目録を受け取る・1 SD を調べる・2 取る・3 消す・4 待つ（429）
struct Progress {
  int phase = 0;
  uint32_t files = 0, fileDone = 0, failed = 0;
  uint64_t bytes = 0, bytesDone = 0;
  uint32_t elapsedMs = 0, etaSec = 0, bps = 0, waitSec = 0;
  const char *path = "";
};
using Cb = bool (*)(const Progress &, void *);   // false を返すと中止
constexpr uint32_t kTickMs = 100;   // 中止の確認の間隔（画面の更新は呼び出し側が間引く）

// ---------------------------------------------------------------- SD の行の読み書き
struct LineReader {
  File f;
  std::string pend;
  size_t pos = 0;
  bool eof = false;
  bool open(const std::string &path) {
    sdlock::Guard g;
    if (!sdstore::begin()) return false;
    f = SD.open(path.c_str(), FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); return false; }
    return true;
  }
  bool next(std::string &line) {
    for (;;) {
      size_t nl = pend.find('\n', pos);
      if (nl != std::string::npos) {
        line.assign(pend, pos, nl - pos);
        pos = nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        return true;
      }
      if (eof) {
        if (pos < pend.size()) { line.assign(pend, pos, std::string::npos); pos = pend.size(); return true; }
        return false;
      }
      pend.erase(0, pos);
      pos = 0;
      uint8_t b[1024];
      int n;
      { sdlock::Guard g; n = f ? f.read(b, sizeof(b)) : 0; }
      if (n <= 0) eof = true; else pend.append((const char *)b, n);
    }
  }
  void close() { if (f) { sdlock::Guard g; f.close(); } }
  ~LineReader() { close(); }
};
struct LineWriter {
  File f;
  std::string buf;
  bool ok = false;
  bool open(const std::string &path, bool append = false) {
    sdlock::Guard g;
    if (!sdstore::begin()) { Serial.printf("[sync] writer: sd begin failed %s\n", path.c_str()); return false; }
    sdfile::mkdirs(SD, path);
    if (!append) SD.remove(path.c_str());
    f = SD.open(path.c_str(), append ? FILE_APPEND : FILE_WRITE);
    ok = (bool)f;
    if (!ok) Serial.printf("[sync] writer: open failed %s errno=%d\n", path.c_str(), errno);
    return ok;
  }
  void flush() {
    if (!ok || buf.empty()) return;
    sdlock::Guard g;
    if (f.write((const uint8_t *)buf.data(), buf.size()) != buf.size()) ok = false;
    buf.clear();
  }
  void put(const std::string &line) { buf += line; buf += '\n'; if (buf.size() >= 2048) flush(); }
  void close() { flush(); if (f) { sdlock::Guard g; f.close(); } }
  ~LineWriter() { close(); }
};
inline bool sdExists(const std::string &p) { sdlock::Guard g; return sdstore::begin() && SD.exists(p.c_str()); }
inline void sdRemove(const std::string &p) { sdlock::Guard g; if (sdstore::begin()) SD.remove(p.c_str()); }
inline bool sdRename(const std::string &a, const std::string &b) {
  sdlock::Guard g;
  if (!sdstore::begin()) return false;
  SD.remove(b.c_str());
  return SD.rename(a.c_str(), b.c_str());
}

// 呼び出し側へ進み具合を知らせる（kTickMs ごと。中止の確認を兼ねる）。false が返ったら中止
struct Ticker {
  Cb cb = nullptr;
  void *user = nullptr;
  Progress pg;
  uint32_t t0 = 0, last = 0;
  bool cancelled = false;
  void start() { t0 = millis(); last = 0; }
  bool tick(bool force = false) {
    uint32_t now = millis();
    if (!force && now - last < kTickMs) return !cancelled;
    last = now;
    pg.elapsedMs = now - t0;
    if (cb && !cb(pg, user)) cancelled = true;
    return !cancelled;
  }
};

// ---------------------------------------------------------------- 目録の確認（先頭の行だけ読んで切る）
enum class CheckState { None, Same, Changed, Error };
struct CheckResult {
  CheckState st = CheckState::Error;
  Header hdr;
  String err;
};
struct HeadCtx { LineSplitter sp; std::string first; bool got = false; };
inline bool headSink(const uint8_t *d, size_t n, void *u) {
  HeadCtx *c = (HeadCtx *)u;
  bool more = c->sp.feed(d, n, [&](const std::string &l) { c->first = l; c->got = true; return false; });
  return more;
}
// knownRev が空でなければ If-None-Match を付ける。304 = Same。404 = None（このアプリに素材は無い）
inline CheckResult checkIndex(const Cfg &cfg, const String &id, const String &knownRev) {
  CheckResult r;
  HeadCtx c;
  ctl::GetResult g = ctl::dataGet(cfg, id + "/data-index", knownRev, headSink, &c, 10000);
  if (g.code == 304) { r.st = CheckState::Same; return r; }
  if (g.code == 404) { r.st = CheckState::None; return r; }
  if (g.code != 200 || !c.got) { r.err = g.err.length() ? g.err : String("目録を読めません"); return r; }
  Err e = parseHeader(c.first, r.hdr);
  if (e != Err::Ok) { r.err = String("目録の見出しが正しくありません（") + errName(e) + "）"; return r; }
  r.st = r.hdr.rev == knownRev.c_str() ? CheckState::Same : CheckState::Changed;
  return r;
}

// ---------------------------------------------------------------- 計画（目録を受け取り、前回の記録と突き合わせる）
enum class PlanState { Error, Cancelled, NoIndex, Unchanged, Work };
struct PlanResult {
  PlanState st = PlanState::Error;
  Work w;
  String err;
  bool resumed = false;
};

struct IdxCtx {
  LineSplitter sp;
  IndexValidator val;
  LineWriter w;
  std::string id, tmpPath, newPath, workPath;
  bool opened = false, resume = false, failed = false;
  Work wk;
  Ticker *tk = nullptr;
  bool line(const std::string &l) {
    if (!opened) {
      if (!val.feedLine(l)) return false;
      std::string root = val.hdr.root;
      // 前の作業が同じ目録（rev・root）なら、受け取り直さずにそこから続ける
      LineReader wr;
      std::string hl;
      if (wr.open(workPath) && wr.next(hl) && parseWork(hl, wk) && wk.rev == val.hdr.rev && wk.root == root && sdExists(newPath)) { resume = true; return false; }
      if (!w.open(tmpPath)) { failed = true; return false; }
      opened = true;
      w.put(l);
      return true;
    }
    if (!val.feedLine(l)) return false;
    w.put(l);
    tk->pg.fileDone = val.rows;
    tk->tick();
    return !tk->cancelled;
  }
};
inline bool idxSink(const uint8_t *d, size_t n, void *u) {
  IdxCtx *c = (IdxCtx *)u;
  return c->sp.feed(d, n, [&](const std::string &l) { return c->line(l); });
}

// SD にあるファイルが row と同じ（大きさと crc32）か。読む間は進み具合を知らせる
inline bool sdSame(const std::string &abs, const Row &row, Ticker &tk) {
  File f;
  { sdlock::Guard g; if (!sdstore::begin()) return false; f = SD.open(abs.c_str(), FILE_READ); }
  if (!f) return false;
  if (f.isDirectory() || (uint32_t)f.size() != row.size) { sdlock::Guard g; f.close(); return false; }
  uint32_t c = ~0u;
  PSBUF(b, 4096);
  uint32_t left = row.size;
  bool bad = false;
  while (left) {
    int n;
    { sdlock::Guard g; n = f.read(b, left < b_n ? left : b_n); }
    if (n <= 0) { bad = true; break; }
    c = xfer::crcUpdate(c, b, n);
    left -= n;
    tk.pg.bytesDone += n;
    if (!tk.tick()) { bad = true; break; }
  }
  { sdlock::Guard g; f.close(); }
  return !bad && ~c == row.crc;
}

inline void cleanWork(const std::string &root, const std::string &id) {
  // .new.tmp はここで消さない: 受け取った目録を .new へ改名する直前にも呼ぶため（消すと改名する物が無くなる。2026-12-09 実機で発見）。
  // 残った .new.tmp は、次に目録を受け取るとき LineWriter::open が書き直す
  for (const char *e : {".work", ".work.tmp", ".pos", ".del", ".rows", ".fail"}) sdRemove(metaPath(root, id, e));
}

// 目録を受け取って検査し、前回の記録と突き合わせて、取るもの・消すものの一覧を作る。
// 取るものは SD を調べて決める（記録に無いファイルは、同じ大きさのものがあれば crc を計算し、同じなら取らない）。
inline PlanResult plan(const Cfg &cfg, const String &idS, const String &knownRev, Cb cb, void *user) {
  PlanResult R;
  std::string id = idS.c_str();
  Ticker tk;
  tk.cb = cb; tk.user = user;
  tk.start();
  tk.pg.phase = 0;
  IdxCtx c;
  c.id = id;
  c.tk = &tk;
  // root は目録の見出しで分かる。見出しを読むまで作業の場所が決まらないので、ファイル名は後で組む（見出しの検査の中で）
  // → 先に仮の場所（root 未定）を避けるため、見出しだけ別に確かめてから本体を受け取る
  CheckResult ck = checkIndex(cfg, idS, knownRev);
  if (ck.st == CheckState::None) { R.st = PlanState::NoIndex; return R; }
  if (ck.st == CheckState::Same) { R.st = PlanState::Unchanged; return R; }
  if (ck.st == CheckState::Error) { R.err = ck.err; return R; }
  const std::string root = ck.hdr.root;
  const std::string pIdx = metaPath(root, id, ".idx"), pNew = metaPath(root, id, ".new");
  c.tmpPath = metaPath(root, id, ".new.tmp");
  c.newPath = pNew;
  c.workPath = metaPath(root, id, ".work");
  tk.pg.files = ck.hdr.count;
  tk.pg.bytes = ck.hdr.bytes;
  ctl::GetResult g = ctl::dataGet(cfg, idS + "/data-index", "", idxSink, &c, 15000);
  c.w.close();
  if (c.resume) {   // 前の作業の続き
    R.st = PlanState::Work; R.w = c.wk; R.resumed = true;
    return R;
  }
  if (tk.cancelled) { sdRemove(c.tmpPath); R.st = PlanState::Cancelled; return R; }
  if (c.failed) { sdRemove(c.tmpPath); R.err = "SD に書けません"; return R; }
  if (g.code != 200) { sdRemove(c.tmpPath); R.err = g.err.length() ? g.err : String("目録を受け取れません"); return R; }
  if (c.val.err != Err::Ok || !g.complete) {
    sdRemove(c.tmpPath);
    R.err = c.val.err != Err::Ok ? String("目録が正しくありません（") + errName(c.val.err) + "）" : (g.err.length() ? g.err : String("受信が途中で切れました"));
    return R;
  }
  if (!c.w.ok) { sdRemove(c.tmpPath); R.err = "SD に書けません"; return R; }
  Err fe = c.val.finish();
  if (fe != Err::Ok) { sdRemove(c.tmpPath); R.err = String("目録が正しくありません（") + errName(fe) + "）"; return R; }
  const Header hdr = c.val.hdr;
  // 古い作業（別の rev のもの）を片づけてから、受け取った目録を確定する
  cleanWork(root, id);
  if (!sdRename(c.tmpPath, pNew)) { R.err = "SD に書けません"; return R; }

  // 突き合わせ: 前回の記録（.idx。root が同じときだけ）と新しい目録（.new）
  LineReader prev, nxt;
  bool havePrev = false;
  {
    std::string hl;
    Header ph;
    if (prev.open(pIdx) && prev.next(hl) && parseHeader(hl, ph) == Err::Ok && ph.root == root) havePrev = true;
  }
  std::string hl;
  if (!nxt.open(pNew) || !nxt.next(hl)) { R.err = "SD を読めません"; return R; }   // 見出しを読み飛ばす
  LineWriter rows, dels;
  std::string pRows = metaPath(root, id, ".rows"), pDel = metaPath(root, id, ".del");
  if (!rows.open(pRows) || !dels.open(pDel)) { R.err = "SD に書けません"; return R; }
  std::vector<Row> lastRows(hdr.last.size());
  std::vector<bool> lastHas(hdr.last.size(), false);
  Work w;
  w.rev = hdr.rev;
  w.root = root;
  tk.pg.phase = 1;
  tk.pg.files = hdr.count;
  tk.pg.fileDone = 0;
  tk.pg.bytes = hdr.bytes;
  tk.pg.bytesDone = 0;
  bool bad = false;
  auto src = [&](LineReader &rd, Row &r) {
    std::string l;
    while (!tk.cancelled && rd.next(l)) {
      if (l.empty()) continue;
      if (parseRow(l, r) == Err::Ok) return true;
      bad = true;
      return false;
    }
    return false;
  };
  Err me = mergeDiff(
      [&](Row &r) { return havePrev && src(prev, r); }, [&](Row &r) { return src(nxt, r); },
      [&](Ev ev, const Row &r) {
        if (ev == Ev::Delete) { w.dels++; w.delBytes += r.size; dels.put(formatRow(r)); return; }
        tk.pg.fileDone++;
        tk.pg.path = "";
        if (ev == Ev::Same) return;
        if (ev == Ev::Probe && sdSame(joinRoot(root, r.path), r, tk)) return;
        if (tk.cancelled) return;
        for (size_t i = 0; i < hdr.last.size(); i++)
          if (hdr.last[i] == r.path) { lastRows[i] = r; lastHas[i] = true; return; }
        rows.put(formatRow(r));
        w.body++;
        w.bytes += r.size;
        tk.tick();
      });
  prev.close();
  nxt.close();
  rows.close();
  dels.close();
  if (tk.cancelled) { cleanWork(root, id); sdRemove(pNew); R.st = PlanState::Cancelled; return R; }
  if (bad || me != Err::Ok || !rows.ok || !dels.ok) { cleanWork(root, id); sdRemove(pNew); R.err = "目録を読み直せません"; return R; }
  // last を、並べた順に本文の後ろへ
  {
    LineReader rr;
    LineWriter out;
    std::string pTmp = metaPath(root, id, ".work.tmp");
    if (!out.open(pTmp)) { R.err = "SD に書けません"; return R; }
    uint32_t nLast = 0;
    uint64_t lastBytes = 0;
    for (size_t i = 0; i < lastRows.size(); i++)
      if (lastHas[i]) { nLast++; lastBytes += lastRows[i].size; }
    w.files = w.body + nLast;
    w.bytes += lastBytes;
    out.put(encodeWork(w));
    std::string l;
    if (rr.open(pRows)) while (rr.next(l)) out.put(l);
    for (size_t i = 0; i < lastRows.size(); i++)
      if (lastHas[i]) out.put(formatRow(lastRows[i]));
    out.close();
    rr.close();
    if (!out.ok) { cleanWork(root, id); R.err = "SD に書けません"; return R; }
    sdRemove(pRows);
    if (w.files == 0 && w.dels == 0) {   // 取るものも消すものも無い（SD はもう同じ）。記録だけ更新する
      cleanWork(root, id);
      if (!sdRename(pNew, pIdx)) { R.err = "SD に書けません"; return R; }
      R.st = PlanState::Unchanged;
      R.w = w;
      return R;
    }
    if (!sdRename(pTmp, metaPath(root, id, ".work"))) { R.err = "SD に書けません"; return R; }
  }
  R.st = PlanState::Work;
  R.w = w;
  return R;
}

// ---------------------------------------------------------------- 実行
enum class RunState { Done, Cancelled, Interrupted, Partial, Error };
struct RunResult {
  RunState st = RunState::Error;
  uint32_t done = 0, failed = 0;
  uint64_t bytes = 0;
  String err;
};

struct FileSink {
  File f;
  uint8_t *buf = nullptr;
  size_t fill = 0;
  uint32_t crc = ~0u, got = 0, size = 0;
  bool werr = false, over = false;
  Ticker *tk = nullptr;
  uint64_t base = 0;
  bool flush() {
    if (!fill) return true;
    sdlock::Guard g;
    if (f.write(buf, fill) != fill) werr = true;
    fill = 0;
    return !werr;
  }
};
constexpr size_t kBuf = 8192;
inline bool fileSink(const uint8_t *d, size_t n, void *u) {
  FileSink *s = (FileSink *)u;
  if (s->got + n > s->size) { s->over = true; return false; }
  s->crc = xfer::crcUpdate(s->crc, d, n);
  s->got += n;
  while (n) {
    size_t k = n < kBuf - s->fill ? n : kBuf - s->fill;
    memcpy(s->buf + s->fill, d, k);
    s->fill += k; d += k; n -= k;
    if (s->fill == kBuf && !s->flush()) return false;
  }
  s->tk->pg.bytesDone = s->base + s->got;
  return s->tk->tick();
}

enum class Fetch { Ok, Retry, RateLimited, Cancelled, WifiLost, SdError };
inline Fetch fetchOne(const Cfg &cfg, const String &id, const std::string &root, const Row &row, uint8_t *buf, Ticker &tk, int &retryAfter) {
  std::string abs = joinRoot(root, row.path), part = abs + ".part";
  FileSink s;
  s.buf = buf; s.size = row.size; s.tk = &tk; s.base = tk.pg.bytesDone;
  {
    sdlock::Guard g;
    if (!sdstore::begin()) return Fetch::SdError;
    sdfile::mkdirs(SD, abs);
    SD.remove(part.c_str());
    s.f = SD.open(part.c_str(), FILE_WRITE);
    if (!s.f) return Fetch::SdError;
  }
  ctl::GetResult g = ctl::dataGet(cfg, id + "/data/" + urlEncodePath(row.path).c_str(), "", fileSink, &s);
  bool flushed = s.flush();
  { sdlock::Guard g2; s.f.close(); }
  tk.pg.bytesDone = s.base;   // 取れた分だけ数える（取り直しで二重に数えない）
  auto fail = [&](Fetch r) { sdRemove(part); return r; };
  if (tk.cancelled) return fail(Fetch::Cancelled);
  if (g.code == 429) { retryAfter = g.retryAfter; return fail(Fetch::RateLimited); }
  if (s.werr || !flushed) return fail(Fetch::SdError);
  if (g.code <= 0 && WiFi.status() != WL_CONNECTED) return fail(Fetch::WifiLost);
  if (g.code != 200 || !g.complete || s.over || s.got != row.size || ~s.crc != row.crc) return fail(Fetch::Retry);
  if (!sdRename(part, abs)) return fail(Fetch::SdError);
  tk.pg.bytesDone = s.base + row.size;
  return Fetch::Ok;
}

inline uint32_t readPos(const std::string &p) {
  LineReader r;
  uint32_t v = 0;
  std::string l;
  if (r.open(p))
    while (r.next(l)) {
      uint64_t x;
      if (decU64(l, x)) v = (uint32_t)x;
    }
  return v;
}

// 空きが足りるか。足りなければ false（free と必要量を返す）
inline bool hasSpace(const Work &w, uint64_t &freeBytes) {
  sdlock::Guard g;
  if (!sdstore::begin()) { freeBytes = 0; return false; }
  freeBytes = SD.totalBytes() - SD.usedBytes();
  return spaceOk(freeBytes, w.bytes, w.delBytes);
}

inline RunResult execute(const Cfg &cfg, const String &idS, const Work &w, Cb cb, void *user) {
  RunResult R;
  std::string id = idS.c_str(), root = w.root;
  Ticker tk;
  tk.cb = cb; tk.user = user;
  tk.start();
  tk.pg.phase = 2;
  tk.pg.files = w.files;
  tk.pg.bytes = w.bytes;
  uint8_t *buf = (uint8_t *)malloc(kBuf);
  if (!buf) { R.err = "メモリが足りません"; return R; }
  std::string pWork = metaPath(root, id, ".work"), pPos = metaPath(root, id, ".pos");
  LineReader wr;
  std::string l;
  if (!wr.open(pWork) || !wr.next(l)) { free(buf); R.err = "作業の一覧を読めません"; return R; }
  uint32_t idx = readPos(pPos);
  if (idx > w.files) idx = 0;
  Row row;
  uint64_t skippedBytes = 0;
  for (uint32_t i = 0; i < idx; i++) {   // 済んだ分は読み飛ばす
    if (!wr.next(l) || parseRow(l, row) != Err::Ok) { idx = 0; break; }
    skippedBytes += row.size;
  }
  if (idx == 0 && skippedBytes) { wr.close(); wr.open(pWork); wr.next(l); skippedBytes = 0; }
  tk.pg.fileDone = idx;
  tk.pg.bytesDone = skippedBytes;
  const uint32_t startFiles = idx;
  const uint64_t startBytes = skippedBytes;
  LineWriter pos, fails;
  pos.open(pPos);
  pos.put(String(idx).c_str());
  pos.flush();
  uint32_t failed = 0, sincePos = 0;
  bool failsOpen = false;
  {   // 前の続きなら、すでに失敗した分も数える
    LineReader fr0;
    std::string x;
    if (idx > 0 && fr0.open(metaPath(root, id, ".fail")))
      while (fr0.next(x)) failed++;
    tk.pg.failed = failed;
  }
  bool wifiLost = false;
  uint32_t saved = getCpuFrequencyMhz();
  setCpuFrequencyMhz(240);
  while (idx < w.files) {
    if (idx >= w.body && failed > 0) break;   // 本文に失敗が残るうちは、最後に置くものを置かない（新旧の混在を避ける）
    if (!wr.next(l) || parseRow(l, row) != Err::Ok) { R.err = "作業の一覧が壊れています"; break; }
    tk.pg.path = row.path.c_str();
    Fetch fr = Fetch::Retry;
    int attempts = 0;
    {   // 作業の一覧を作った後に SD の中身が変わることがある（続きの前に PC で書いた等）。もう同じなら取らない（2026-12-09）
      uint64_t b0 = tk.pg.bytesDone;
      if (sdSame(joinRoot(root, row.path), row, tk)) { fr = Fetch::Ok; tk.pg.bytesDone = b0 + row.size; }
      else tk.pg.bytesDone = b0;
      if (tk.cancelled) fr = Fetch::Cancelled;
    }
    if (fr == Fetch::Retry)
    while (true) {
      if (WiFi.status() != WL_CONNECTED) { fr = Fetch::WifiLost; break; }
      int ra = 0;
      fr = fetchOne(cfg, idS, root, row, buf, tk, ra);
      if (fr == Fetch::RateLimited) {   // 429: Retry-After を待つ（取り直しの回数には数えない）。待つ間も中止と Wi-Fi を見る
        if (ra < 1) ra = 5;
        if (ra > 120) ra = 120;
        int prevPhase = tk.pg.phase;
        tk.pg.phase = 4;
        for (int ms = ra * 1000; ms > 0 && !tk.cancelled && WiFi.status() == WL_CONNECTED; ms -= 200) {
          tk.pg.waitSec = (ms + 999) / 1000;
          tk.tick(true);
          delay(200);
        }
        tk.pg.phase = prevPhase;
        tk.pg.waitSec = 0;
        if (tk.cancelled) { fr = Fetch::Cancelled; break; }
        continue;
      }
      if (fr != Fetch::Retry) break;   // Ok・中止・Wi-Fi 切れ・SD の失敗
      if (++attempts > 2) break;       // 最初 + 2 回
      delay(300);
    }
    if (fr == Fetch::Ok) {
      idx++;
      tk.pg.fileDone = idx;
      R.done++;
      if (++sincePos >= 8) { pos.put(String(idx).c_str()); pos.flush(); sincePos = 0; }
      tk.pg.etaSec = remainingSec(millis() - tk.t0, idx - startFiles, tk.pg.bytesDone - startBytes, w.files - startFiles, w.bytes - startBytes);
      uint32_t el = millis() - tk.t0;
      tk.pg.bps = el ? (uint32_t)((tk.pg.bytesDone - startBytes) * 1000ull / el) : 0;
      tk.tick(true);
      if (tk.cancelled) break;
    } else if (fr == Fetch::Cancelled) {
      break;
    } else if (fr == Fetch::WifiLost) {
      wifiLost = true;
      break;
    } else {   // 取り直しても取れなかった: この 1 件は失敗として続ける
      if (!failsOpen) failsOpen = fails.open(metaPath(root, id, ".fail"), true);
      fails.put(formatRow(row));
      failed++;
      tk.pg.failed = failed;
      idx++;
      tk.pg.fileDone = idx;
    }
  }
  setCpuFrequencyMhz(saved);
  free(buf);
  fails.close();
  R.failed = failed;
  R.bytes = tk.pg.bytesDone;
  // 止まった: 続きの位置を残す（失敗した件はもう .fail にあるので、位置は進んだところまで）
  if (tk.cancelled || wifiLost || R.err.length()) {
    pos.put(String(idx).c_str());
    pos.close();
    wr.close();
    R.st = tk.cancelled ? RunState::Cancelled : (wifiLost ? RunState::Interrupted : RunState::Error);
    return R;
  }
  pos.close();
  if (failed > 0) {
    // 失敗した件と、まだ置いていない last を新しい作業にして、次回はそこから（取り直し）
    std::vector<Row> rest;
    while (idx < w.files && wr.next(l)) { Row r2; if (parseRow(l, r2) == Err::Ok) rest.push_back(r2); idx++; }
    wr.close();
    LineReader fr;
    LineWriter out;
    Work nw = w;
    nw.files = failed + rest.size();
    nw.body = failed;
    nw.bytes = 0;
    std::vector<Row> fl;
    if (fr.open(metaPath(root, id, ".fail"))) { std::string x; Row r2; while (fr.next(x)) if (parseRow(x, r2) == Err::Ok) fl.push_back(r2); }
    for (auto &r2 : fl) nw.bytes += r2.size;
    for (auto &r2 : rest) nw.bytes += r2.size;
    std::string pTmp = metaPath(root, id, ".work.tmp");
    if (out.open(pTmp)) {
      out.put(encodeWork(nw));
      for (auto &r2 : fl) out.put(formatRow(r2));
      for (auto &r2 : rest) out.put(formatRow(r2));
      out.close();
      if (out.ok) { sdRename(pTmp, pWork); sdRemove(pPos); sdRemove(metaPath(root, id, ".fail")); }
    }
    R.st = RunState::Partial;
    return R;
  }
  wr.close();
  // 消す: 前回の記録にあって新しい目録に無いもの（ランチャーが置いたものだけ）
  tk.pg.phase = 3;
  {
    LineReader dr;
    if (dr.open(metaPath(root, id, ".del"))) {
      uint32_t n = 0;
      while (dr.next(l)) {
        Row r2;
        if (parseRow(l, r2) != Err::Ok) continue;
        std::string abs = joinRoot(root, r2.path);
        { sdlock::Guard g; SD.remove(abs.c_str()); }
        // 空になったフォルダは片づける（root までは上らない）
        std::string dir = abs;
        for (int k = 0; k < 8; k++) {
          size_t sl = dir.rfind('/');
          if (sl == std::string::npos || sl == 0) break;
          dir.erase(sl);
          if (dir.size() <= root.size()) break;
          sdlock::Guard g;
          if (!SD.rmdir(dir.c_str())) break;
        }
        tk.pg.fileDone = ++n;
        tk.tick();
      }
    }
  }
  // 当て終えた目録を記録にする
  std::string pNew = metaPath(root, id, ".new"), pIdx = metaPath(root, id, ".idx");
  if (!sdExists(pNew) || !sdRename(pNew, pIdx)) { R.err = "記録を更新できません"; R.st = RunState::Error; return R; }
  cleanWork(root, id);
  R.st = RunState::Done;
  return R;
}

// ---------------------------------------------------------------- 台帳（NVS）に覚える: 最後に当て終えた rev と、更新ありの印（ホームの印・起動の前の確認に使う）
inline String revKey(const String &id) { return ("sy_" + id).substring(0, 15); }
inline String availKey(const String &id) { return ("sa_" + id).substring(0, 15); }
inline String knownRev(const String &id) { return ledger::get(revKey(id).c_str()); }
inline void setKnownRev(const String &id, const String &rev) { ledger::put(revKey(id).c_str(), rev); ledger::remove(availKey(id).c_str()); }
// 更新あり: 値は目録の合計バイト（0 より大きい）。無ければ 0
inline uint64_t availBytes(const String &id) { return strtoull(ledger::get(availKey(id).c_str()).c_str(), nullptr, 10) + 0; }
inline void setAvail(const String &id, uint64_t bytes) {
  if (bytes == 0) ledger::remove(availKey(id).c_str());
  else ledger::put(availKey(id).c_str(), String((unsigned long)bytes));
}

}  // namespace sdsyncrun
