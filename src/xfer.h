// SD への転送（USB シリアル）で使う純粋な関数（機種にも実機にも依らない。host の単体試験: test/test_xfer.cpp）。
// パスの検査・CRC32（表引き）・命令の引数の読み取り。
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace xfer {

// SD のパス: "/" で始まり、".." ・"\\" ・"//" ・制御文字を含まず、末尾が "/" でなく、".tmp" で終わらない（.tmp は転送の作業用）。120 文字まで
inline bool okPath(const std::string &p) {
  if (p.size() < 2 || p.size() > 120 || p[0] != '/' || p.back() == '/') return false;
  if (p.find("..") != std::string::npos || p.find("//") != std::string::npos) return false;
  for (unsigned char c : p)
    if (c < 0x20 || c == 0x7f || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') return false;
  if (p.size() >= 4 && p.compare(p.size() - 4, 4, ".tmp") == 0) return false;
  return true;
}
// 一覧・フォルダ作成の対象: okPath に加え、ルート "/" と末尾の "/" を許す
inline bool okDir(const std::string &p) {
  if (p == "/") return true;
  std::string q = p;
  if (q.size() > 1 && q.back() == '/') q.pop_back();
  return okPath(q);
}
inline std::string tmpOf(const std::string &p) { return p + ".tmp"; }

// CRC32（IEEE 802.3・zlib.crc32 と同じ値）。表引き
inline const uint32_t *crcTable() {
  static uint32_t t[256];
  static bool ready = false;
  if (!ready) {
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int j = 0; j < 8; j++) c = (c >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(c & 1)));
      t[i] = c;
    }
    ready = true;
  }
  return t;
}
// 途中経過 c（初期値 ~0u）を進める。最後に ~c が zlib.crc32 の値
inline uint32_t crcUpdate(uint32_t c, const uint8_t *d, size_t n) {
  const uint32_t *t = crcTable();
  for (size_t i = 0; i < n; i++) c = t[(c ^ d[i]) & 0xFF] ^ (c >> 8);
  return c;
}
inline uint32_t crc32(const uint8_t *d, size_t n) { return ~crcUpdate(~0u, d, n); }

inline bool parseHex32(const std::string &s, uint32_t &v) {
  if (s.empty() || s.size() > 8) return false;
  v = 0;
  for (char c : s) {
    int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
    if (d < 0) return false;
    v = v * 16 + d;
  }
  return true;
}
inline bool parseU32(const std::string &s, uint32_t &v) {
  if (s.empty() || s.size() > 10) return false;
  uint64_t x = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
    x = x * 10 + (c - '0');
  }
  if (x > 0xFFFFFFFFull) return false;
  v = (uint32_t)x;
  return true;
}

// 命令の行 "<cmd> <引数>" の引数（先頭の命令と区切りの空白を除く）。引数が無ければ空
inline std::string argOf(const std::string &line) {
  size_t sp = line.find(' ');
  if (sp == std::string::npos) return "";
  while (sp < line.size() && line[sp] == ' ') sp++;
  return line.substr(sp);
}
// "put <path> <size> <crc32>"（path に空白があってよいよう、後ろの 2 語から読む）。crc は 16 進 8 桁まで
inline bool parsePut(const std::string &line, std::string &path, uint32_t &size, uint32_t &crc) {
  std::string a = argOf(line);
  size_t s2 = a.rfind(' ');
  if (s2 == std::string::npos || s2 == 0) return false;
  size_t s1 = a.rfind(' ', s2 - 1);
  if (s1 == std::string::npos || s1 == 0) return false;
  path = a.substr(0, s1);
  return parseU32(a.substr(s1 + 1, s2 - s1 - 1), size) && parseHex32(a.substr(s2 + 1), crc);
}

}  // namespace xfer
