// ControlDeckWatchCompanion を M5OS の ELF アプリにする入口（Arduino 形式の setup/loop をそのまま呼ぶ）。
// ビルドは tools/build_apps.sh companion <ControlDeckWatchCompanion のソースの場所> <stopwatch|cores3>（旗の詳細はそのスクリプトの companion の節）。
// アプリの setup/loop は -fvisibility=hidden なので、OS の同名の関数とは混ざらない。
// 戻るのはアプリの launcher::back()（OS ホームへ）。
// Kept in .rodata and read at the entry, so the server can reject a board mix-up.
#if defined(BOARD_CORES3)
static const char target[] = "M5OS-APP:1|companion|cores3|";
#else
static const char target[] = "M5OS-APP:1|companion|stopwatch|";
#endif
void setup();
void loop();
extern "C" int app_main(int, char **) {
  if (*static_cast<const volatile char *>(target) != 'M') return -1;
  setup();
  for (;;) loop();
  return 0;
}
