// 公開の記号の表が無いとき（tools/build_os.sh の 1 回目のビルド）の空の表。2 回目は os/gen/exports_<機種>.S の強い定義が勝つ。
#include <stdint.h>
struct m5os_export { uint32_t hash; uintptr_t addr; };
__attribute__((weak)) const struct m5os_export m5os_exports[1] = {{0, 0}};
__attribute__((weak)) const uint32_t m5os_export_count = 0;
