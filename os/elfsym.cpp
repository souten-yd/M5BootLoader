// M5OS が ELF アプリに見せる記号の表を引く（elf_loader の記号の解決をここで差し替える）。
// 表は tools/gen_exports.py が OS の firmware.elf の全部の大域記号から作る（os/gen/exports_<機種>.S・名前の順）。
// 1 回目のビルドは表が無い（下の弱い定義＝空）。2 回目で表が入る（tools/build_os.sh）。
#include <cstdint>
#include <cstring>
extern "C" {
#include "esp_elf.h"
#include "private/elf_symbol.h"
}
#include "elfsym.h"

extern "C" {
// 生成された表（os/gen/exports_<機種>.S）。無いとき（1 回目のビルド）は os/exports_stub.c の弱い空の表。
// 既定の値をここに書かない（同じ翻訳単位に 0 件が見えると、コンパイラが探す処理ごと畳んで表がリンクから消える）
extern const m5os::Export m5os_exports[];
extern const uint32_t m5os_export_count;
}

namespace m5os {

uint32_t exportCount() { return m5os_export_count; }

uint32_t hashName(const char *name) {
  uint32_t h = 0x811c9dc5u;
  for (const unsigned char *p = (const unsigned char *)name; *p; p++) h = (h ^ *p) * 0x01000193u;
  return h;
}

// 名前の文字列を持たない表なので、公開していない名前が同じハッシュに当たると別の記号を返しうる。
// アプリは tools/elfapp.py が OS の公開の一覧（名前）と照合してから作るので、公開していない名前は来ない前提（照合が関門）。
uintptr_t findExport(const char *name) {
  if (!name) return 0;
  uint32_t h = hashName(name), lo = 0, hi = m5os_export_count;
  while (lo < hi) {
    uint32_t mid = (lo + hi) / 2;
    uint32_t v = m5os_exports[mid].hash;
    if (v == h) return m5os_exports[mid].addr;
    if (v < h) lo = mid + 1; else hi = mid;
  }
  return 0;
}

}  // namespace m5os

// elf_loader の既定の解決（写さなかった esp_elf_symbol_registry.c の代わり）。実行時に登録した表（esp_elf_register_symbol）も見る
extern "C" uintptr_t elf_find_sym_default(const char *sym_name) {
  uintptr_t a = m5os::findExport(sym_name);
  if (a) return a;
  return esp_elf_find_symbol(sym_name);
}
