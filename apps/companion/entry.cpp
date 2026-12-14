// ControlDeckWatchCompanion を M5OS の ELF アプリにする入口（Arduino 形式の setup/loop をそのまま呼ぶ）。
// ビルドは tools/build_apps.sh companion <ControlDeckWatchCompanion のソースの場所> <stopwatch|cores3>（旗の詳細はそのスクリプトの companion の節）。
// アプリの setup/loop は -fvisibility=hidden なので、OS の同名の関数とは混ざらない。
// 戻るのはアプリの launcher::back()（OS ホームへ）。
void setup();
void loop();
extern "C" int app_main(int, char **) {
  setup();
  for (;;) loop();
  return 0;
}
