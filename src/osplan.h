// M5OS の起動の要求（NVS cdlaunch の osreq）と、取得の判断の純粋な部分（host の試験: test/test_osplan.cpp）。
// 要求の形: "<where>|<id>"（where 0=Flash・1=SD。従来のまま）、"2|<id>|<sha256>|<size>|<keep>|<stack>|<version>|<color>|<name>|<url>"（Net＝目録からその場で起動。url は最後なので '|' を含んでもよい）。
// 目的: ELF を実行する前に sha256 を必須にする・取得の締め切りを大きさで決める・置き場へ写す空きの判断を 1 か所に置く（docs/os.md 3 章・docs/streaming.md 4.2）。
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <string>

namespace osplan {

constexpr uint8_t kNet = 2;   // appstore::Where は Flash=0・Sd=1。Net は置き場ではなく「いま取る」

// 16 進 64 桁（大文字小文字どちらも可）。空・長さ違い・16 進でない字は false
inline bool validSha256(const std::string &s) {
  if (s.size() != 64) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) return false;
  return true;
}
inline std::string lowerSha(std::string s) {
  for (char &c : s)
    if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
  return s;
}

// 区画の先頭が全部 0xFF（一度も作られていない・消されたまま）か。FAT を作り直してよいかの判断に使う（src/ffatopen.h）
inline bool allFF(const uint8_t *p, size_t n) {
  if (!p || n == 0) return false;
  for (size_t i = 0; i < n; i++)
    if (p[i] != 0xFF) return false;
  return true;
}

// ELF の取得の全体の締め切り（ミリ秒）。30 秒 + 1MB あたり 20 秒（切り上げ）。遅い Wi-Fi でも進んでいる間は待ち、止まった取得は打ち切る
inline uint32_t deadlineMs(uint32_t size) {
  uint32_t mb = (size + (1u << 20) - 1) >> 20;
  return 30000u + mb * 20000u;
}

// 置き場へ写しを書いてよいか: ELF の大きさ + 256KB の余裕（app.json・FAT の管理・ほかのアプリの書き込み）
constexpr uint64_t kCacheMargin = 256 * 1024;
inline bool canCache(uint64_t freeBytes, uint32_t size) { return size > 0 && freeBytes >= (uint64_t)size + kCacheMargin; }

inline bool validId(const std::string &id) {
  if (id.empty() || id.size() > 12) return false;
  for (char c : id)
    if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_')) return false;
  return true;
}

struct NetReq {
  std::string id, sha, url;
  std::string version, color, name;   // 置き場へ写すときの app.json の内容（name は '|' を含まない）
  uint32_t size = 0, stack = 0;       // stack: app.json の "stack"（0 = loop のタスク）
  int keep = -1;   // Wi-Fi をつないだまま渡すか: 1=つないだまま・0=切って渡す・-1=設定の既定に従う
};

inline std::string cleanField(std::string s) {
  for (char &c : s)
    if (c == '|' || c == '\n' || c == '\r') c = ' ';
  return s;
}

inline std::string encodeNet(const NetReq &n) {
  return "2|" + n.id + "|" + n.sha + "|" + std::to_string(n.size) + "|" + std::to_string(n.keep) + "|" + std::to_string(n.stack) + "|" + cleanField(n.version) + "|" +
         cleanField(n.color) + "|" + cleanField(n.name) + "|" + n.url;
}

// 要求を解く。where と id は従来の形でも取れる。Net のときは net に入れる。不正なら false
inline bool decode(const std::string &v, uint8_t &where, std::string &id, NetReq *net) {
  size_t bar = v.find('|');
  if (bar == std::string::npos || bar == 0 || bar + 1 >= v.size()) return false;
  int w = atoi(v.substr(0, bar).c_str());
  if (w < 0 || w > kNet) return false;
  where = (uint8_t)w;
  if (w != kNet) {
    id = v.substr(bar + 1);
    return !id.empty();
  }
  std::string f[9];   // id・sha・size・keep・stack・version・color・name・url
  size_t pos = bar + 1;
  for (int i = 0; i < 8; i++) {
    size_t e = v.find('|', pos);
    if (e == std::string::npos) return false;
    f[i] = v.substr(pos, e - pos);
    pos = e + 1;
  }
  f[8] = v.substr(pos);
  if (!validId(f[0]) || !validSha256(f[1]) || f[8].empty() || f[5].empty()) return false;
  long sz = atol(f[2].c_str());
  if (sz <= 0 || sz > 6 * 1024 * 1024) return false;
  int k = atoi(f[3].c_str());
  if (k < -1 || k > 1) return false;
  long st = atol(f[4].c_str());
  if (st < 0 || st > 256 * 1024) return false;
  id = f[0];
  if (net) {
    net->id = f[0];
    net->sha = lowerSha(f[1]);
    net->size = (uint32_t)sz;
    net->keep = k;
    net->stack = (uint32_t)st;
    net->version = f[5];
    net->color = f[6];
    net->name = f[7].empty() ? f[0] : f[7];
    net->url = f[8];
  }
  return true;
}

// シリアルへ出す 1 行（実機の試しが読む）。cache は stored / off / nospace / fail:<理由>
inline std::string netLine(uint32_t wifiMs, uint32_t getMs, uint32_t bytes, bool shaOk, const std::string &cache) {
  char b[160];
  snprintf(b, sizeof(b), "[os] net wifi=%ums get=%ums bytes=%u sha=%s cache=%s", (unsigned)wifiMs, (unsigned)getMs, (unsigned)bytes, shaOk ? "ok" : "ng",
           cache.c_str());
  return b;
}

}  // namespace osplan
