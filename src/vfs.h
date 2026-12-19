// USB シリアルのファイルの命令（sdremote.h・sdfile.h）が触るファイルシステムを、パスから選ぶ。
//   ランチャー（従来）: いつも SD（CoreS3）。
//   M5OS: "/ffat" で始まるパスは本体の FAT（区画 ffat。頭の "/ffat" を外す）。それ以外は SD。SD の無い機種（StopWatch）は全部が本体の FAT。
#pragma once
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <string>
#include "board.h"
#include "sdstore.h"
#if defined(M5OS)
#include <FFat.h>
#include "ffatopen.h"
#endif

namespace vfs {

#if defined(M5OS)
inline bool flashBegin() {
  static bool ok = false;
  if (!ok) {
    ok = ffatopen::mount();   // 空の区画だけ作り直す（中のアプリを消さない。ffatopen.h）
    if (ok && !FFat.exists("/apps")) FFat.mkdir("/apps");
  }
  return ok;
}
#endif

// path を書き換える（"/ffat/x" → "/x"）。使えなければ nullptr
inline fs::FS *pick(std::string &path) {
#if defined(M5OS)
  bool flash = !board::kHasSd;
  if (path == "/ffat" || path.compare(0, 6, "/ffat/") == 0) {
    flash = true;
    path = path.size() > 5 ? path.substr(5) : "/";
  }
  if (flash) return flashBegin() ? (fs::FS *)&FFat : nullptr;
#endif
  return sdstore::begin() ? (fs::FS *)&SD : nullptr;
}

}  // namespace vfs
