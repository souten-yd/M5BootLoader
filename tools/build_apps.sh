#!/usr/bin/env bash
# 既存のアプリ（別のリポジトリ）を M5OS の ELF アプリにする（試作 E・2026-12-12）。
# 使い方: tools/build_apps.sh <app> <アプリのソースの場所> <stopwatch|cores3> [出力の dir（既定 .pio/elfapp）]
#   app: splashbox | chaoswatch | karage | chaosdiving | companion | chaoshead
#   ソースの場所は、そのリポジトリの checkout（読むだけ。karage・chaosdiving は素材の header を作るため、その場所へ out/・include/ を書く。
#   汚したくなければ git archive で取り出した写しを渡す）。OS（tools/build_os.sh）は先にビルドしておく。
# 旗は各アプリの platformio.ini の「ランチャー入りの env」の build_flags を写した。足りない記号があれば elfapp.py が一覧を出して止まる。
# 環境変数 ELFAPP でスクリプトを差し替えられる（例: OS に無いフォントの切り出しを外した版）。
set -euo pipefail
app=${1:?app}; src=$(cd "${2:?src}" && pwd); dev=${3:?stopwatch|cores3}; out=${4:-.pio/elfapp}
here=$(cd "$(dirname "$0")/.." && pwd); cd "$here"
elfapp=${ELFAPP:-tools/elfapp.py}
case $dev in stopwatch) U=STOPWATCH;; cores3) U=CORES3;; *) echo "機種は stopwatch か cores3"; exit 2;; esac
env=os_$dev; elf=$out/$app-$dev.elf; mkdir -p "$out"
FW=~/.platformio/packages/framework-arduinoespressif32/libraries
run() { python3 "$elfapp" --env "$env" --out "$elf" "$@"; }
case $app in
  chaoshead)   # ChaosHead: <src> は ChaosHead/ChaosHead のある場所
    run -D CHAOS_LAUNCHER=1 -D CHAOS_$U=1 --flag=-std=gnu++17 --flag=-O2 -I "$src/ChaosHead" apps/chaoshead/entry.cpp "$src/ChaosHead/RuntimeApp.cpp";;
  splashbox)   # env m5stack-{stopwatch,cores3}-launcher
    run -D SB_BOARD_$U=1 -D SB_LAUNCHER=1 -D CORE_DEBUG_LEVEL=2 -I "$src/src" -I "$src/lib/splashcore/src" \
      apps/splashbox/entry.cpp "$src"/src/*.cpp "$src"/lib/splashcore/src/*.cpp;;
  chaoswatch)  # env m5stack-stopwatch-launcher（CoreS3 は launcher の env が無いので m5stack-cores3 に CW_LAUNCHER を足した）
    cs=(); [ "$dev" = cores3 ] && cs=(-D CW_BOARD_CORES3=1 -D CW_UI_CORES3=1)
    run -D CW_DEVICE=1 -D CW_LAUNCHER=1 "${cs[@]}" -D CORE_DEBUG_LEVEL=3 --flag=-std=gnu++17 --flag=-O2 \
      -I "$src/src" -I "$src/src/hal" -I "$src/lib/chaoscore/src" \
      apps/chaoswatch/entry.cpp "$src/src/main.cpp" "$src"/src/hal/*.cpp $(find "$src/lib/chaoscore/src" -name '*.cpp');;
  karage)      # env {cores3,stopwatch}-launcher。素材の header（out/<機種>/builtin_assets.h）を先に作る
    (cd "$src" && python3 tools/assets/build.py >/dev/null)
    # MapGen.cpp の static thread_local は 1 つのタスクだけが使う。ELF は TLS の再配置（51）を読めないので static にする
    run -D APP_BOARD_$U=1 -D APP_LAUNCHER=1 -D CORE_DEBUG_LEVEL=1 --flag=-ffp-contract=off --flag=-Dthread_local= \
      -I "$src/core" -I "$src/ui" -I "$src/src" -I "$src/shim" -I "$src/out/$dev" \
      apps/karage/entry.cpp "$src/src/main.cpp" "$src"/core/*.cpp "$src"/ui/*.cpp;;
  chaosdiving) # env {cores3,stopwatch}-launcher。include/generated_palette.h を先に作る
    (cd "$src" && python3 -c "import sys; sys.path.insert(0,'tools'); from pack_assets import pack; pack()")
    run -D APP_BOARD_$U=1 -D APP_LAUNCHER=1 -D CORE_DEBUG_LEVEL=1 -I "$src/include" -I "$src/src" -I "$src/shim" \
      apps/chaosdiving/entry.cpp "$src/src/main.cpp";;
  companion)   # env m5-stopwatch-launcher（StopWatch だけ）。埋め込みの絵の束は .incbin で自分に持つ。WebServer・DNSServer・AsyncUDP・Hash は Arduino 同梱のソースを一緒に翻訳する
    [ "$dev" = stopwatch ] || { echo "companion は stopwatch だけ"; exit 2; }
    ver=$(grep -o 'FW_VERSION=[^ ]*' "$src/platformio.ini" | head -1 | sed 's/FW_VERSION=//; s/\\"/"/g')
    mkdir -p "$out/gen"; packs=$out/gen/companion-packs.c
    { echo '__asm__(".section .rodata\n.balign 4\n"'
      for n in rain kizuna; do
        echo "\".global _binary_assets_companions_${n}_${n}_pack_start\n_binary_assets_companions_${n}_${n}_pack_start:\n\""
        echo "\".incbin \\\"$src/assets/companions/$n/$n.pack\\\"\n\""
        echo "\".global _binary_assets_companions_${n}_${n}_pack_end\n_binary_assets_companions_${n}_${n}_pack_end:\n.byte 0\n.balign 4\n\""
      done; echo '".previous\n");'; } > "$packs"
    run -D "FW_VERSION=$ver" -D CDC_LAUNCHER=1 -D CORE_DEBUG_LEVEL=1 --flag=-Dindex=strchr \
      -I "$src/src" -I "$src/launcher" -I "$FW/WebServer/src" -I "$FW/DNSServer/src" -I "$FW/AsyncUDP/src" -I "$FW/Hash/src" \
      apps/companion/entry.cpp "$src"/src/*.cpp "$packs" $(find "$FW/WebServer/src" -name '*.cpp') \
      "$FW/DNSServer/src/DNSServer.cpp" "$FW/AsyncUDP/src/AsyncUDP.cpp" "$FW"/Hash/src/*.cpp;;
  *) echo "知らないアプリ: $app"; exit 2;;
esac
