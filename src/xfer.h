// SD への転送（シリアル・HTTP）で使う純粋な関数（機種にも実機にも依らない。host の単体試験: test/test_xfer.cpp）。
// パスの検査・CRC32（表引き）・URL のデコード・HTTP の最小の読み取り・暗証番号。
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

// %xx と + を戻す（不正な % は失敗）。plus=true なら + を空白にする（クエリ用）
inline bool urlDecode(const std::string &in, std::string &out, bool plus = false) {
  out.clear();
  for (size_t i = 0; i < in.size(); i++) {
    char c = in[i];
    if (c == '%') {
      uint32_t v;
      if (in.size() < i + 3 || !parseHex32(in.substr(i + 1, 2), v)) return false;
      out += (char)v;
      i += 2;
    } else if (plus && c == '+') {
      out += ' ';
    } else {
      out += c;
    }
  }
  return true;
}

struct Request {
  std::string method, path, query;   // path・query はデコード前
};
// "PUT /api/sd/apps/a/app.bin?x=1 HTTP/1.1"
inline bool parseRequestLine(const std::string &line, Request &r) {
  size_t a = line.find(' ');
  if (a == std::string::npos || a == 0) return false;
  size_t b = line.find(' ', a + 1);
  if (b == std::string::npos || b == a + 1) return false;
  r.method = line.substr(0, a);
  std::string t = line.substr(a + 1, b - a - 1);
  if (line.compare(b + 1, 5, "HTTP/") != 0) return false;
  size_t q = t.find('?');
  r.path = q == std::string::npos ? t : t.substr(0, q);
  r.query = q == std::string::npos ? "" : t.substr(q + 1);
  return !r.path.empty() && r.path[0] == '/';
}
// "Name: value" → 名前（小文字）と値（前後の空白なし）
inline bool parseHeader(const std::string &line, std::string &name, std::string &val) {
  size_t c = line.find(':');
  if (c == std::string::npos || c == 0) return false;
  name = line.substr(0, c);
  for (auto &ch : name) if (ch >= 'A' && ch <= 'Z') ch = (char)(ch - 'A' + 'a');
  size_t s = c + 1;
  while (s < line.size() && (line[s] == ' ' || line[s] == '\t')) s++;
  size_t e = line.size();
  while (e > s && (line[e - 1] == ' ' || line[e - 1] == '\t' || line[e - 1] == '\r')) e--;
  val = line.substr(s, e - s);
  return true;
}
// クエリから key の値（デコード済み）
inline bool queryGet(const std::string &q, const std::string &key, std::string &out) {
  size_t i = 0;
  while (i <= q.size()) {
    size_t e = q.find('&', i);
    if (e == std::string::npos) e = q.size();
    std::string kv = q.substr(i, e - i);
    size_t eq = kv.find('=');
    std::string k = eq == std::string::npos ? kv : kv.substr(0, eq);
    if (k == key) return urlDecode(eq == std::string::npos ? "" : kv.substr(eq + 1), out, true);
    i = e + 1;
  }
  return false;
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

// 6 桁の暗証番号（乱数 r から）。先頭が 0 でもよい
inline std::string makePin(uint32_t r) {
  char b[8];
  snprintf(b, sizeof(b), "%06u", (unsigned)(r % 1000000u));
  return b;
}
// 一定時間で比べる（桁ごとの早抜けをしない）
inline bool pinEq(const std::string &a, const std::string &b) {
  if (a.size() != b.size() || a.empty()) return false;
  unsigned char d = 0;
  for (size_t i = 0; i < a.size(); i++) d |= (unsigned char)(a[i] ^ b[i]);
  return d == 0;
}

// JSON の文字列に入れるための最小のエスケープ
inline std::string jsonEsc(const std::string &s) {
  std::string o;
  for (unsigned char c : s) {
    if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
    else if (c < 0x20) { char b[8]; snprintf(b, sizeof(b), "\\u%04x", c); o += b; }
    else o += (char)c;
  }
  return o;
}

}  // namespace xfer
