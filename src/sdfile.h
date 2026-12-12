// SD のファイル操作（CoreS3）。USB シリアルの命令（sdremote.h）が使う。
// 書き込みは「<path>.tmp へ書く → 大きさと CRC32 を確かめる → 元のファイルを消して rename」。途中で切れても元のファイルは残る。
// SD に触る区間は sdlock::Guard で直列にする（画面と同じバス）。ブロックごとに取って放すので、2 つの経路が交互に書ける。
#pragma once
#include "psbuf.h"
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <mbedtls/sha256.h>
#include <functional>
#include <string>
#include <vector>
#include "sdlock.h"
#include "sdstore.h"
#include "vfs.h"
#include "xfer.h"

namespace sdfile {

// "/a/b/c.bin" の親フォルダ "/a" "/a/b" を作る
inline void mkdirs(fs::FS &F, const std::string &filePath) {
  std::string cur;
  size_t i = 1;
  while (true) {
    size_t s = filePath.find('/', i);
    if (s == std::string::npos) break;
    cur = filePath.substr(0, s);
    if (!F.exists(cur.c_str())) F.mkdir(cur.c_str());
    i = s + 1;
  }
}

struct Entry { std::string name; bool dir; uint32_t size; };
// dir の直下だけ。名前は dir を除いた 1 つ分。無ければ false
inline bool list(std::string dir, std::vector<Entry> &out) {
  sdlock::Guard g;
  out.clear();
  fs::FS *F = vfs::pick(dir);
  if (!F) return false;
  File d = F->open(dir.c_str());
  if (!d || !d.isDirectory()) { if (d) d.close(); return false; }
  for (File f = d.openNextFile(); f; f = d.openNextFile()) {
    std::string n = f.name();
    size_t sl = n.rfind('/');
    if (sl != std::string::npos) n = n.substr(sl + 1);
    out.push_back({n, f.isDirectory(), (uint32_t)f.size()});
    f.close();
  }
  d.close();
  return true;
}

// 全部の下の ".tmp" を含めて、ファイル・空でないフォルダも消す（深さ 8 まで）。ルートは消さない
inline bool removeTreeIn(fs::FS &F, const std::string &path, int depth) {
  sdlock::Guard g;
  if (path == "/" || depth > 8) return false;
  File f = F.open(path.c_str());
  if (!f) return false;
  bool dir = f.isDirectory();
  std::vector<std::string> kids;
  if (dir)
    for (File c = f.openNextFile(); c; c = f.openNextFile()) {
      std::string n = c.name();
      size_t sl = n.rfind('/');
      if (sl != std::string::npos) n = n.substr(sl + 1);
      kids.push_back(path + (path.back() == '/' ? "" : "/") + n);
      c.close();
    }
  f.close();
  if (!dir) return F.remove(path.c_str());
  for (auto &k : kids)
    if (!removeTreeIn(F, k, depth + 1)) return false;
  return F.rmdir(path.c_str());
}
inline bool removeTree(std::string path) {
  fs::FS *F = vfs::pick(path);
  return F && removeTreeIn(*F, path, 0);
}

// ファイルの sha256（16 進）と大きさ。読めなければ空
inline String sha256(std::string path, uint32_t &size, void (*tick)() = nullptr) {
  size = 0;
  fs::FS *F = vfs::pick(path);
  if (!F) return "";
  File f;
  { sdlock::Guard g; f = F->open(path.c_str(), FILE_READ); }
  if (!f || f.isDirectory()) { if (f) f.close(); return ""; }
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  PSBUF(buf, 8192);
  while (true) {
    int n;
    { sdlock::Guard g; n = f.read(buf, buf_n); }
    if (n <= 0) break;
    mbedtls_sha256_update(&c, buf, n);
    size += n;
    if (tick) tick();
  }
  { sdlock::Guard g; f.close(); }
  uint8_t d[32];
  mbedtls_sha256_finish(&c, d);
  mbedtls_sha256_free(&c);
  return installer::hex(d);
}

// 1 つのファイルの書き込み（.tmp → 照合 → 置き換え）
struct Putter {
  fs::FS *F = nullptr;
  File f;
  std::string path, tmp;
  uint32_t size = 0, done = 0, crc = ~0u;
  bool open = false;

  // 成功なら空の文字列。失敗は理由（"path"・"size"・"sd"・"open" の短い語）
  String begin(const std::string &p, uint32_t sz) {
    if (!xfer::okPath(p)) return "path";
    if (sz > 0x7FFFFFFFu) return "size";
    sdlock::Guard g;
    path = p;
    F = vfs::pick(path);
    if (!F) return "sd";
    tmp = xfer::tmpOf(path); size = sz; done = 0; crc = ~0u;
    mkdirs(*F, path);
    F->remove(tmp.c_str());
    f = F->open(tmp.c_str(), FILE_WRITE);
    if (!f) return "open";
    open = true;
    return "";
  }
  bool write(const uint8_t *b, size_t n) {
    if (!open) return false;
    sdlock::Guard g;
    if (f.write(b, n) != n) return false;
    crc = xfer::crcUpdate(crc, b, n);
    done += n;
    return true;
  }
  // wantCrc があれば照合。成功なら空
  String finish(bool haveCrc, uint32_t wantCrc) {
    if (!open) return "open";
    sdlock::Guard g;
    open = false;
    f.close();
    String err;
    if (done != size) err = "size";
    else if (haveCrc && ~crc != wantCrc) err = "crc";
    if (err.isEmpty()) {
      F->remove(path.c_str());
      if (!F->rename(tmp.c_str(), path.c_str())) err = "rename";
    }
    if (!err.isEmpty()) F->remove(tmp.c_str());
    return err;
  }
  void abort() {
    if (!open) return;
    sdlock::Guard g;
    open = false;
    f.close();
    F->remove(tmp.c_str());
  }
  uint32_t crcValue() const { return ~crc; }
};

}  // namespace sdfile
