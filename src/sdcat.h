// マイクロ SD の保管庫の決まり（機種にも実機にも依らない純粋な関数。host の単体試験: test/test_sdcat.cpp）。
// 置き方: /apps/<id>/app.bin（アプリの像）と /apps/<id>/app.json（{"name":"…","version":"…","sha256":"…"}。sha256 は任意）。
// <id> は台帳のキー（NVS の "O_<id>" は 15 文字まで）に入る形だけ: 小文字・数字・'-'・'_'、先頭は英数、12 文字まで。
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace sdcat {

constexpr uint32_t kMinImage = 65536;   // installer.h の下限と同じ（これより小さい像は入れない）

struct App {
  std::string id, name, version, sha256;   // sha256 は小文字 64 桁・無ければ空
  uint32_t size = 0;                       // app.bin の大きさ
  std::string description;                 // app.json の "description"（任意・1 行）
  std::vector<uint16_t> icon;              // app.json の "icon"（任意）。32×32 RGB565 を 1024 個。無ければ空
  std::string color;                       // app.json の "color"（任意）。"#RRGGBB"。絵が無いときのアイコンの色（無ければ id から決まる）
};

constexpr int kIconPx = 32 * 32;

// base64（標準）。不正なら false。空白は読み飛ばす
inline bool b64decode(const std::string &in, std::vector<uint8_t> &out) {
  out.clear();
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    int v;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else if (c == '=') break;
    else if (c == ' ' || c == '\n' || c == '\r') continue;
    else return false;
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) { bits -= 8; out.push_back((uint8_t)((acc >> bits) & 0xFF)); }
  }
  return true;
}
// icon の読み取り: base64 で 2048 バイト（32×32 の RGB565・リトルエンディアン）ちょうどのときだけ。違えば空（アイコンなし）
inline std::vector<uint16_t> decodeIcon(const std::string &b64) {
  std::vector<uint8_t> raw;
  std::vector<uint16_t> px;
  if (b64.empty() || !b64decode(b64, raw) || raw.size() != (size_t)kIconPx * 2) return px;
  px.resize(kIconPx);
  for (int i = 0; i < kIconPx; i++) px[i] = (uint16_t)(raw[2 * i] | (raw[2 * i + 1] << 8));
  return px;
}

// 版の比較（"1.2.3" の数字を最大 4 つ。ctl::cmpVer と同じ決まり）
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

// SD の版が、本体の面に入っている版より新しい（入れ替えが要る）か。
// 面の sha256（入れたときに台帳へ残した値）と SD の sha256 が両方あれば、それだけで決める（違えば更新）。
// どちらかが無ければ版の文字列で決める（SD の方が新しいときだけ更新）。面に入っていなければ更新ではない（「SD だけ」）
inline bool needsUpdate(bool installed, const std::string &instSha, const std::string &instVer, const std::string &sdSha, const std::string &sdVer) {
  if (!installed) return false;
  // SD の版が入っている版より古いなら、入れ替えない（2026-12-09 CoreS3: 目録から入れた 0.4.2 を、SD に残っていた 0.4.0 が
  // 「SD の新しい版」として起動のたびに上書きし、素材と合わずに止まった）。版が同じなら sha で比べる（作り直し）
  if (!instVer.empty() && !sdVer.empty() && cmpVer(sdVer, instVer) < 0) return false;
  if (!instSha.empty() && !sdSha.empty()) return instSha != sdSha;
  return cmpVer(sdVer, instVer) > 0;
}

inline bool validId(const std::string &id) {
  if (id.empty() || id.size() > 12) return false;
  for (size_t i = 0; i < id.size(); i++) {
    char c = id[i];
    bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
    if (!(alnum || (i > 0 && (c == '-' || c == '_')))) return false;
  }
  return true;
}

// 16 進 64 桁なら小文字にして返す。空は空（sha256 は任意）。それ以外は valid=false
inline std::string normSha(const std::string &s, bool &valid) {
  valid = true;
  if (s.empty()) return "";
  if (s.size() != 64) { valid = false; return ""; }
  std::string o;
  for (char c : s) {
    if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) { valid = false; return ""; }
    o += c;
  }
  return o;
}

inline std::string binPath(const std::string &id) { return "/apps/" + id + "/app.bin"; }
inline std::string jsonPath(const std::string &id) { return "/apps/" + id + "/app.json"; }

// 入れるか: 本体に同じ id の像が無い、または中身（sha256）が違うときだけ写す。同じなら写さずに起動
enum class Step { Copy, BootInstalled };
inline Step decide(bool installed, const std::string &installedSha, const std::string &wantSha) {
  return (installed && !wantSha.empty() && installedSha == wantSha) ? Step::BootInstalled : Step::Copy;
}

}  // namespace sdcat
