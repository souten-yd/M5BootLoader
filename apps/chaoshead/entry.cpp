// 試作 B: ChaosHead（souten-yd/ChaosHead）をソースを変えずに M5OS の ELF アプリにする入口。
// ビルド: tools/elfapp.py --env os_stopwatch --out .pio/elfapp/chaoshead-stopwatch.elf -D CHAOS_LAUNCHER=1 -D CHAOS_STOPWATCH=1
//         --flag=-std=gnu++17 --flag=-O2 apps/chaoshead/entry.cpp <ChaosHead>/ChaosHead/RuntimeApp.cpp
// 戻るのは ChaosHead の launcher::back()（今はランチャーへ再起動。OS へ戻す口は試作 C で）。
#include "RuntimeApp.h"
extern "C" int app_main(int, char **) {
  runtimeSetup();
  for (;;) runtimeLoop();
  return 0;
}
