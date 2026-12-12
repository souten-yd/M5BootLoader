// 試作 E: ChaosWatch をソースを変えずに M5OS の ELF アプリにする入口（Arduino 形式の setup/loop をそのまま呼ぶ）。
// ビルドは tools/build_apps.sh chaoswatch <ChaosWatch のソースの場所> <stopwatch|cores3>（旗の詳細はそのスクリプトの chaoswatch の節）。
// アプリの setup/loop は -fvisibility=hidden なので、OS の同名の関数とは混ざらない。
// 戻るのは各アプリの launcher::back() 等（今はランチャーへ再起動。OS へ戻す口は試作 C で）。
void setup();
void loop();
extern "C" int app_main(int, char **) {
  setup();
  for (;;) loop();
  return 0;
}
