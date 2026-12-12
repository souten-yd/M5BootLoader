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

// ---- アプリに見せる関数の差し替え（OS を守る）
// 古い shim（launcher_shim.h）の begin()/back() は otadata を消して「次はランチャー（factory）」にする。M5OS は A/B の 2 面で、
// otadata を消すと古い面（ota_0）の OS が起動しうるので、アプリからの otadata の消去と起動先の変更は何もしない（成功を返す）。
#include <esp_ota_ops.h>
#include <esp_partition.h>
namespace {
// アプリは OS の面（app の区画）と otadata を書けない。自分の OTA（Arduino の Update など）を持つアプリの書き込みも、ここで止まる
bool guarded(const esp_partition_t *p) {
  return p && (p->type == ESP_PARTITION_TYPE_APP || (p->type == ESP_PARTITION_TYPE_DATA && p->subtype == ESP_PARTITION_SUBTYPE_DATA_OTA));
}
esp_err_t guardEraseRange(const esp_partition_t *p, size_t off, size_t size) {
  if (p && p->type == ESP_PARTITION_TYPE_DATA && p->subtype == ESP_PARTITION_SUBTYPE_DATA_OTA) return ESP_OK;   // 古い shim の「ランチャーへ戻る」: 何もしない
  if (guarded(p)) return ESP_ERR_NOT_SUPPORTED;
  return esp_partition_erase_range(p, off, size);
}
esp_err_t guardWrite(const esp_partition_t *p, size_t off, const void *src, size_t size) {
  if (guarded(p)) return ESP_ERR_NOT_SUPPORTED;
  return esp_partition_write(p, off, src, size);
}
esp_err_t guardWriteRaw(const esp_partition_t *p, size_t off, const void *src, size_t size) {
  if (guarded(p)) return ESP_ERR_NOT_SUPPORTED;
  return esp_partition_write_raw(p, off, src, size);
}
esp_err_t guardSetBoot(const esp_partition_t *) { return ESP_OK; }
esp_err_t guardOtaBegin(const esp_partition_t *, size_t, esp_ota_handle_t *) { return ESP_ERR_NOT_SUPPORTED; }
struct Override { const char *name; uintptr_t addr; };
const Override kOverrides[] = {
    {"esp_partition_erase_range", (uintptr_t)&guardEraseRange},
    {"esp_partition_write", (uintptr_t)&guardWrite},
    {"esp_partition_write_raw", (uintptr_t)&guardWriteRaw},
    {"esp_ota_set_boot_partition", (uintptr_t)&guardSetBoot},
    {"esp_ota_begin", (uintptr_t)&guardOtaBegin},
};
}  // namespace

// elf_loader の既定の解決（写さなかった esp_elf_symbol_registry.c の代わり）。実行時に登録した表（esp_elf_register_symbol）も見る
extern "C" uintptr_t elf_find_sym_default(const char *sym_name) {
  if (sym_name)
    for (auto &o : kOverrides)
      if (!strcmp(o.name, sym_name)) return o.addr;
  uintptr_t a = m5os::findExport(sym_name);
  if (a) return a;
  return esp_elf_find_symbol(sym_name);
}
