# elf_loader（写し）

- 元: https://github.com/espressif/esp-iot-solution/tree/master/components/elf_loader （2.1.0・commit 11ba526・Apache-2.0。`LICENSE`）
- 写したもの: `src/esp_elf.c`・`src/esp_elf_adapter.c`・`src/esp_elf_validate.c`・`src/arch/esp_elf_xtensa.c`・`include/`。**中身は変えていない。**
- 写さないもの: 記号の表（`esp_elf_symbol.c`・`esp_elf_symbol_registry.c`）。M5OS は自分の全部の記号を並べた表（`os/exports_gen.S`・二分探索）を持ち、`elf_find_sym_default` を `os/elfsym.cpp` で定める。
- Kconfig の代わりに `library.json` の旗で S3 の PSRAM 実行（`LOAD_PSRAM`・`CACHE_OFFSET`・`BUS_ADDRESS_MIRROR`）を選ぶ。
