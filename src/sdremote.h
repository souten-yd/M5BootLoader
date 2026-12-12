// USB シリアルから SD のファイルを扱う命令（CoreS3）。PC 側は tools/sdctl.py。
// 命令（1 行）:
//   caps                      → "OK xfer 1 block=<byte> window=<n>"（転送の能力）
//   ls [-r] <dir>             → 行 "D <path>" / "F <path> <size>" を並べて "END"（-r は下まで。無ければ "ERR notdir"）
//   put <path> <size> <crc32> → "READY <block> <window>" の後、PC は block バイトずつ送る（応答を待たずに window 個まで先送りしてよい）。
//                               1 ブロック書くごとに "." を返す。全部届いたら CRC32 を照合して置き換え → "OK <size> <crc32>"（失敗は "ERR <理由>"）
//   get <path>                → "DATA <size>" + 生のバイト列 + "\nOK <crc32>"
//   sha <path>                → "OK <size> <sha256>"
//   rm <path>                 → "OK"（フォルダは中身ごと）
//   mkdir <path>              → "OK"
//   install <id> / boot <id>  → main.cpp が扱う（SD から面へ入れる・起動する）
// パスは xfer::okPath（".." などを拒否）。.tmp へ書いて照合してから置き換える。
#pragma once
#include "psbuf.h"
#include <Arduino.h>
#include "sdfile.h"
#include "xfer.h"

namespace sdremote {

constexpr size_t kBlock = 16384;
constexpr int kWindow = 2;           // 応答を待たずに先送りできるブロック数。受信リング（main.cpp の setRxBufferSize）に収まる値
constexpr size_t kRxBuffer = kBlock * kWindow + 8192;  // 先送りの全部（kBlock * kWindow）＋余裕。24KB（kWindow - 1 分）では 2 つ目のブロックがこぼれ、put が ERR timeout になった（実機 2026-12-06）

inline bool writeAll(const uint8_t *b, size_t n) {
  size_t o = 0;
  uint32_t last = millis();
  while (o < n) {
    size_t w = Serial.write(b + o, n - o);
    if (w) { o += w; last = millis(); }
    else if (millis() - last > 3000) return false;
    else delay(1);
  }
  return true;
}

inline void listDir(const std::string &dir, bool recursive, int depth, bool &ok) {
  std::vector<sdfile::Entry> es;
  if (!sdfile::list(dir, es)) { ok = false; return; }
  std::string base = dir == "/" ? "" : dir;
  if (!base.empty() && base.back() == '/') base.pop_back();
  for (auto &e : es) {
    std::string full = base + "/" + e.name;
    if (e.dir) {
      if (recursive && depth < 8) { bool k = true; listDir(full, true, depth + 1, k); }
      else Serial.printf("D %s\n", full.c_str());
    } else {
      Serial.printf("F %s %u\n", full.c_str(), (unsigned)e.size);
    }
  }
}

inline void put(const std::string &path, uint32_t size, uint32_t crc) {
  sdfile::Putter p;
  String e = p.begin(path, size);
  if (!e.isEmpty()) { Serial.printf("ERR %s\n", e.c_str()); return; }
  uint8_t *buf = (uint8_t *)heap_caps_malloc(kBlock, MALLOC_CAP_8BIT);
  if (!buf) { p.abort(); Serial.println("ERR memory"); return; }
  uint32_t savedMhz = getCpuFrequencyMhz();
  setCpuFrequencyMhz(240);
  Serial.printf("READY %u %d\n", (unsigned)kBlock, kWindow);
  Serial.flush();
  uint32_t left = size;
  const char *why = "";
  bool ok = true;
  while (left && ok) {
    size_t want = left < kBlock ? left : kBlock, got = 0;
    uint32_t last = millis();
    while (got < want && millis() - last < 5000) {
      int av = Serial.available();
      if (av > 0) {
        int n = Serial.read(buf + got, min((size_t)av, want - got));
        if (n > 0) { got += n; last = millis(); }
      } else {
        delay(1);
      }
    }
    if (got != want) { ok = false; why = "timeout"; break; }
    if (!p.write(buf, want)) { ok = false; why = "write"; break; }
    left -= want;
    Serial.write('.');
    Serial.flush();
  }
  free(buf);
  if (ok) {
    String f = p.finish(true, crc);
    if (!f.isEmpty()) { ok = false; why = f.c_str(); }
  } else {
    p.abort();
  }
  setCpuFrequencyMhz(savedMhz);
  if (!ok) { Serial.printf("ERR %s\n", why); return; }
  Serial.printf("OK %u %08x\n", (unsigned)size, (unsigned)p.crcValue());
}

inline void get(std::string path) {
  uint32_t size = 0;
  File f;
  {
    sdlock::Guard g;
    fs::FS *F = vfs::pick(path);
    if (!F) { Serial.println("ERR sd"); return; }
    f = F->open(path.c_str(), FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); Serial.println("ERR open"); return; }
    size = f.size();
  }
  uint32_t c = ~0u;
  PSBUF(b, 4096);
  Serial.printf("DATA %u\n", (unsigned)size);
  Serial.flush();
  for (uint32_t left = size; left;) {
    int n;
    { sdlock::Guard g; n = f.read(b, left < b_n ? left : b_n); }
    if (n <= 0) break;
    c = xfer::crcUpdate(c, b, n);
    if (!writeAll(b, n)) break;
    left -= n;
  }
  { sdlock::Guard g; f.close(); }
  Serial.printf("\nOK %08x\n", (unsigned)~c);
}

// 扱った（応答を出した）なら true。install / boot / その他は false（呼び出し側が扱う）
inline bool handle(const String &lineS) {
  std::string line = lineS.c_str();
  std::string cmd = line.substr(0, line.find(' '));
  std::string arg = xfer::argOf(line);
  if (cmd == "caps") {
    Serial.printf("OK xfer 1 block=%u window=%d\n", (unsigned)kBlock, kWindow);
  } else if (cmd == "ls") {
    bool rec = false;
    if (arg.compare(0, 3, "-r ") == 0) { rec = true; arg = xfer::argOf("x " + arg.substr(3)); }
    if (arg.empty()) arg = "/";
    if (!xfer::okDir(arg)) { Serial.println("ERR path"); return true; }
    bool ok = true;
    listDir(arg, rec, 0, ok);
    if (!ok) Serial.println("ERR notdir");
    else Serial.println("END");
  } else if (cmd == "put") {
    std::string path;
    uint32_t size, crc;
    if (!xfer::parsePut(line, path, size, crc)) { Serial.println("ERR args"); return true; }
    put(path, size, crc);
  } else if (cmd == "get") {
    if (!xfer::okPath(arg)) { Serial.println("ERR path"); return true; }
    get(arg);
  } else if (cmd == "sha") {
    if (!xfer::okPath(arg)) { Serial.println("ERR path"); return true; }
    uint32_t sz;
    String h = sdfile::sha256(arg, sz);
    if (h.isEmpty()) Serial.println("ERR open");
    else Serial.printf("OK %u %s\n", (unsigned)sz, h.c_str());
  } else if (cmd == "rm") {
    if (!xfer::okPath(arg)) { Serial.println("ERR path"); return true; }
    bool exists;
    { sdlock::Guard g; std::string a2 = arg; fs::FS *F = vfs::pick(a2); exists = F && F->exists(a2.c_str()); }
    if (!exists) Serial.println("ERR missing");
    else Serial.println(sdfile::removeTree(arg) ? "OK" : "ERR remove");
  } else if (cmd == "mkdir") {
    if (!xfer::okDir(arg) || arg == "/") { Serial.println("ERR path"); return true; }
    sdlock::Guard g;
    std::string a2 = arg;
    fs::FS *F = vfs::pick(a2);
    if (!F) { Serial.println("ERR sd"); return true; }
    std::string d = a2.back() == '/' ? a2 : a2 + "/";
    sdfile::mkdirs(*F, d + "x");
    Serial.println(F->exists(a2.c_str()) ? "OK" : "ERR mkdir");
  } else {
    return false;
  }
  return true;
}

}  // namespace sdremote
