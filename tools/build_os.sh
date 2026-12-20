#!/usr/bin/env bash
# M5OS をビルドする（3 回リンクする）。
#   1 回目: 部品（ライブラリ）を作る。
#   2 回目: 公開する API の範囲（tools/gen_keep.py → os/gen/keep_<機種>.rsp）を残してリンク。
#   3 回目: 2 回目の firmware.elf の全部の大域の記号から作った表（tools/gen_exports.py → os/gen/exports_<機種>.S）を入れてリンク。
# 使い方: tools/build_os.sh stopwatch|cores3
set -euo pipefail
board="${1:?stopwatch か cores3}"
env="os_${board}"
root="$(cd "$(dirname "$0")/.." && pwd)"
pio="${PIO:-$HOME/.platformio/penv/bin/pio}"
tc="$HOME/.platformio/packages/toolchain-xtensa-esp-elf"
nm="$tc/bin/xtensa-esp32s3-elf-nm"
libm="$tc/xtensa-esp-elf/lib/esp32s3/no-rtti/libm.a"
# PSRAM の種類で ESP-IDF の書庫の置き場が違う（StopWatch は OPI、CoreS3 は QSPI。platformio.ini の memory_type と同じ）
mem="qio_opi"; [ "$board" = cores3 ] && mem="qio_qspi"
idfl="$HOME/.platformio/packages/framework-arduinoespressif32-libs/esp32s3"
# 公開するかどうかは os/library.txt が部品ごとに決める（ここは候補の書庫を渡すだけ）
idf=(--archive "$idfl/$mem/libfreertos.a")
for n in heap esp_timer; do idf+=(--archive "$idfl/lib/lib$n.a"); done
gen_s="$root/os/gen/exports_${board}.S"
keep="$root/os/gen/keep_${board}.rsp"
b="$root/.pio/build/$env"
cd "$root"
mkdir -p os/gen
rm -f "$gen_s" "$keep"
"$pio" run -e "$env"
libgcc="$tc/lib/gcc/xtensa-esp-elf/14.4.0/esp32s3/no-rtti/libgcc.a"
[ -f "$libgcc" ] || libgcc="$(ls "$tc"/lib/gcc/xtensa-esp-elf/*/esp32s3/no-rtti/libgcc.a | head -1)"
python3 tools/gen_keep.py "$b" "$keep" --nm "$nm" --archive "$libm" --archive "$libgcc" "${idf[@]}"
"$pio" run -e "$env"
rtl="$tc/xtensa-esp-elf/lib/esp32s3/no-rtti"
only=(--only "$keep" --runtime "$rtl/libstdc++.a" --runtime "$rtl/libc.a")
python3 tools/gen_exports.py "$b/firmware.elf" "$gen_s" "$b/exports.txt" --nm "$nm" "${only[@]}"
"$pio" run -e "$env"
# 3 回目のリンクで公開の記号が消えていないか（表に載せた記号が全部あるか）を確かめる
python3 tools/gen_exports.py "$b/firmware.elf" /dev/null "$b/exports.check.txt" --nm "$nm" "${only[@]}"
missing="$(LC_ALL=C comm -23 "$b/exports.txt" "$b/exports.check.txt" | head -5)"
if [ -n "$missing" ]; then echo "3 回目に消えた記号: $missing" >&2; exit 1; fi
ls -l "$b/firmware.bin"
