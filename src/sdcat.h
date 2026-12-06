// マイクロ SD の保管庫の決まり（機種にも実機にも依らない純粋な関数。host の単体試験: test/test_sdcat.cpp）。
// 置き方: /apps/<id>/app.bin（アプリの像）と /apps/<id>/app.json（{"name":"…","version":"…","sha256":"…"}。sha256 は任意）。
// <id> は台帳のキー（NVS の "O_<id>" は 15 文字まで）に入る形だけ: 小文字・数字・'-'・'_'、先頭は英数、12 文字まで。
#pragma once
#include <cstdint>
#include <string>

namespace sdcat {

constexpr uint32_t kMinImage = 65536;   // installer.h の下限と同じ（これより小さい像は入れない）

struct App {
  std::string id, name, version, sha256;   // sha256 は小文字 64 桁・無ければ空
  uint32_t size = 0;                       // app.bin の大きさ
};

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
