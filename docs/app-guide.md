# アプリ・ゲームの作り方（StopWatch・CoreS3 共通）

アプリ・ゲームのひな形と、機種の違い・素材の道・アイコンの詳細です。

> **決まりは [AGENTS.md](../AGENTS.md) だけに書く**（2026-12-14 に統合）。この文書は仕組み・手順の詳細と記録で、決まりは書かない。

> 機器は M5OS で動く（2026-12-12〜）。アプリのソースはこの文書のひな形で作り、入れるときは ELF にする（入口 `apps/<id>/entry.cpp` の `app_main`・`tools/build_apps.sh`・`tools/sdctl.py push-elf`。詳しくは [os.md](os.md) 4 章）。

## 1. 決まり

AGENTS.md（3 章 アプリを作るとき・7 章 取り込むとき）。

## 2. 機種の違い

| | StopWatch | CoreS3 |
|---|---|---|
| SoC・PSRAM | ESP32-S3R8・**OPI** 8MB（`memory_type = qio_opi`） | ESP32-S3・**QSPI** 8MB（`memory_type = qio_qspi`） |
| board（PlatformIO） | `esp32s3box`（専用の定義が無い。ピンは M5Unified が実行時に判定） | `m5stack-cores3` |
| 画面 | 丸い AMOLED 466×466（M5GFX のパネルは 468×468・横に 6px ずれ）。320×240 の画面は等倍のまま中央に収まる（対角 400 < 466） | 液晶 320×240（SPI） |
| 入力 | タッチ・2 つのキー（A 黄・B 青）。ランチャーと同じく短押し＝次・決定、長押し＝前・戻るにそろえると迷わない。**2 つ同時の長押し（0.8 秒）＝設定を開く**（3.4） | タッチ。画面の下の帯を ボタン（前・次・決定・戻る）にする。**電源ボタンの短押し＝設定を開く**（3.4。長押しの電源断はそのまま） |
| SD | 無い | マイクロ SD（SPI。**画面と同じバス**。4.3） |
| 音 | ES8311・スピーカー（M5.Speaker）。32kHz で実績 | M5.Speaker。32kHz で実績 |
| その他 | BMI270・振動。**IMU が画面に対して 90 度ずれて付いている**（下の 2.1。補正が要る） | BMI270（補正は要らない） |
| アプリの置き場（M5OS） | 本体の FAT 6.8MB | SD（主）・本体の FAT 6.9MB（副） |

### 2.1 StopWatch の IMU の向き（必ず補正する）

StopWatch の BMI270 は、画面に対して時計回りに 90 度回った向きで付いている（2026-12-07 に実機で測定・利用者の指摘。M5Unified 0.2 系は StopWatch の軸を直さない）。補正しないと、12 時を上に持ったとき IMU の「上」が 3 時の方向になり、傾き・重力・振る操作が 90 度ずれる。

| 持ち方（画面を自分に向けて立てる） | 補正前の生の値 (ax, ay) | 補正後 (ax, ay) |
|---|---|---|
| 12 時を真上 | (-0.92, +0.03) | (+0.03, +0.92) |
| 3 時を真上 | (+0.03, +0.95) | (+0.95, -0.03) |

補正の式は `x = ay`、`y = -ax`、`z = az`。補正後は CoreS3 と同じ「x＝画面の右、y＝画面の上、z＝手前」の軸になる。`setup()` で `M5.begin()` の直後に 1 度だけ呼べば、`getAccel`・`getGyro`・`getImuData` がすべて補正済みになる。

```cpp
#if defined(APP_BOARD_STOPWATCH)
  M5.Imu.setAxisOrder(m5::IMU_Class::axis_y_pos, m5::IMU_Class::axis_x_neg, m5::IMU_Class::axis_z_pos);
#endif
```

- CoreS3 では呼ばない（M5Unified が正しく直している）。
- 自分で式を書いて直さない。軸の変換は上の 1 行に任せ、二重に直さない。
- 傾きを使うアプリは、12 時を上・3 時を上の 2 つの持ち方で値を確かめる（6 章）。

### 2.2 タッチの補正（ランチャーが保存した値を使う）

利用者がランチャーの「メニュー > タッチの補正」で合わせた値（NVS `cdtouch`）を、アプリも同じに使う。`shim/launcher_touch.h`（読み取り専用。アプリは書かない）を `launcher_shim.h` と同じ所へ写し、**M5.Touch の座標を判定に使う直前に `launcher::touchFix(x, y)`** をかける。

```cpp
#include "launcher_touch.h"
auto t = M5.Touch.getDetail();
int x = t.x, y = t.y;
launcher::touchFix(x, y);   // 補正なしなら何もしない。かけたら画面の範囲へ丸める
```

- 値が壊れている（倍率が 0.5〜2 の外・ずれが ±160px 以上）ときは捨てて補正なし（恒等）として扱う。
- 補正が無い・古いランチャーでは何も変わらない（そのまま動く）。`launcher::touchCal()` で値（`set` が false なら補正なし）を読める（初回だけ NVS・以後はキャッシュ）。
- 両機種で同じ呼び方（丸い StopWatch は特に下の端でずれやすい）。自分で補正の式を足さない（二重に補正しない）。

詳しい配線・電源は ChaosWatch の `docs/HARDWARE.md` が詳しい（StopWatch の画面の電源・音の電源の入れ方など）。

## 3. ひな形

手本は SplashBox（両機種・ランチャー入り・素材は本体だけ）。素材を 3 つの道で届ける手本は ChaosHead（4.5）。

### 3.1 platformio.ini

```ini
[platformio]
default_envs = cores3-launcher, stopwatch-launcher

[common]
platform = https://github.com/pioarduino/platform-espressif32/releases/download/55.03.313/platform-espressif32.zip
framework = arduino
build_flags = -DESP32S3 -DBOARD_HAS_PSRAM -DARDUINO_USB_CDC_ON_BOOT=1 -DARDUINO_USB_MODE=1 -DCORE_DEBUG_LEVEL=1
lib_deps =
    M5GFX=https://github.com/m5stack/M5GFX.git#0.3.1
    M5Unified=https://github.com/m5stack/M5Unified.git#0.3.1

[env:cores3-launcher]
platform = ${common.platform}
framework = ${common.framework}
board = m5stack-cores3
board_build.arduino.memory_type = qio_qspi
board_build.partitions = default_16MB.csv
board_upload.flash_size = 16MB
build_flags = ${common.build_flags} -DAPP_BOARD_CORES3=1 -DAPP_LAUNCHER=1
lib_deps = ${common.lib_deps}

[env:stopwatch-launcher]
platform = ${common.platform}
framework = ${common.framework}
board = esp32s3box
board_build.arduino.memory_type = qio_opi
board_build.partitions = partitions/launcher_16MB.csv   ; このリポジトリから写す
board_upload.flash_size = 16MB
board_upload.maximum_size = 16777216
board_build.f_cpu = 240000000L
build_flags = ${common.build_flags} -DAPP_BOARD_STOPWATCH=1 -DAPP_LAUNCHER=1
lib_deps = ${common.lib_deps}
```

- 単体で書く env（ランチャー無し）が要るなら別に足す。ランチャー入りの env と混ぜない。
- platform は 55.03.313 に固定する。別の版を使うなら `core_dir` を分ける（AGENTS.md 6 章）。

### 3.2 Board.h（機種の違いはここだけ）

```cpp
#pragma once
namespace board {
#if defined(APP_BOARD_STOPWATCH)
constexpr bool kRound = true;  constexpr int kW = 466, kH = 466;
constexpr bool kHasKeys = true; constexpr bool kHasSd = false;
#elif defined(APP_BOARD_CORES3)
constexpr bool kRound = false; constexpr int kW = 320, kH = 240;
constexpr bool kHasKeys = false; constexpr bool kHasSd = true;
#else
#error "APP_BOARD_STOPWATCH か APP_BOARD_CORES3 を定義する"
#endif
}
```

ゲームの画面を 320×240 で作るなら、StopWatch では中央に置く（左上 (73,113)）。丸の外にはみ出す所が無いので、そのままで遊べる。

### 3.3 setup()

```cpp
#include <M5Unified.h>
#if APP_LAUNCHER
#include "launcher_shim.h"     // このリポジトリの shim/ から写す（目印を volatile で読む版）
#include "launcher_assets.h"   // 素材の共通の部品（launcher_env.h・launcher_chain.h・launcher_plan.h・launcher_wifi.h も同じ所へ写す）
#endif

static const uint8_t kLogo[] = { /* 基本の素材（本体に埋め込む） */ };
static const launcher::assets::Builtin kBuiltin[] = {{"logo.bin", kLogo, sizeof(kLogo)}};

void setup() {
#if APP_LAUNCHER
  launcher::begin("myapp", APP_VERSION);   // 最初に。以後のリセットはランチャーへ戻る
#endif
  auto cfg = M5.config();
  M5.begin(cfg);
#if defined(APP_BOARD_STOPWATCH)
  M5.Imu.setAxisOrder(m5::IMU_Class::axis_y_pos, m5::IMU_Class::axis_x_neg, m5::IMU_Class::axis_z_pos);   // IMU の向きの補正（2.1）
#endif
  launcher::assets::begin("myapp", kBuiltin, sizeof(kBuiltin) / sizeof(kBuiltin[0]));   // 道の順は自動（4 章）
  uint32_t n;
  if (launcher::assets::size("logo.bin", n)) { /* バッファを n で用意して */ launcher::assets::read("logo.bin", 0, buf, n); }
}

void loop() {
  static uint32_t t0 = millis(); static bool ok = false;
#if APP_LAUNCHER
  if (!ok && millis() - t0 > 30000) { launcher::confirm(); ok = true; }
#endif
  // 戻る操作（例: B の長押し）で M5.Speaker.stop(); launcher::back();
}
```

### 3.4 設定の画面と、開く物理ボタン（全アプリで必ず入れる）

どのアプリも設定の画面（少なくとも音と画質）を持ち、同じ物理ボタンで開けるようにする。決まりは AGENTS.md 3 章。

| 機種 | 開く・閉じる操作 |
|---|---|
| CoreS3 | 電源ボタンの短押し（`M5.BtnPWR.wasClicked()`） |
| StopWatch | A と B を同時に 0.8 秒押し続ける |

```cpp
#include "launcher_keys.h"   // shim/ から写す

void loop() {
  launcher::update();   // M5.update() の代わり（USB の試しの命令の仮想のボタン launcher::vkeyPress を入れる）
  if (launcher::settingsKey()) { /* 設定の画面を開く（開いていれば閉じる）。遊びの最中なら、遊びを止めてから開き、閉じたら続きから */ }
  // 単独のキーの操作は「離したとき」に動かし、2 つを押していた間の離しは無視する（長押しの途中で画面が動かない）
  static bool both = false;
  if (launcher::settingsKeysHeld()) both = true;
  if (both) { if (!M5.BtnA.isPressed() && !M5.BtnB.isPressed()) both = false; }
  else if (M5.BtnA.wasReleased()) { /* 次・決定 */ }
}
```

手本は ChaosDiving の `src/main.cpp` の `settingsByKey`・`settingsToggle`（港と港から入る画面では港の上に開く。潜水の最中は潜水を止めて、その上に設定を描く＝`openDivePause`・`divePauseTick`、`src/screens_fw.h` の `v3fw::pauseBegin`・`pauseDraw`）。

試しの命令で、ボタンとタップを USB から押して確かめる（ChaosDiving の例）:

```
t key ab 1000   # StopWatch: A と B を 1 秒（設定を開く）
t key pwr       # CoreS3: 電源の短押し
t tap 183 401   # 画面の座標をタップ
t ui            # 今の画面 id・設定が開いているか・潜水を止めているか
t shot          # いま送ってある面を送る → tools/shot2png.py <記録> out.png
```

ビルドの通る最小の例は `examples/assets_demo/main.cpp`（このリポジトリで `pio run -e assets_demo_stopwatch` / `-e assets_demo_cores3`。実機には書かない）。

## 4. 素材を届ける 3 つの方法

### 4.1 考え方
- 素材の正本は、アプリのリポジトリの `assets/` 1 か所に置く。3 つの道へは、そこから道具で作る（手で写さない）。
- 素材の一覧（**manifest**）を 1 つ作り、3 つの道で共有する。中身はパス・大きさ・照合の値（sha256 か CRC32）。**照合はアプリが manifest で行う**（共通の部品が確かめるのは大きさだけ）。
- 道の選択・Wi-Fi への接続・失敗したときの次の道への落ち方は、shim の共通の部品が行う。アプリは PSRAM のキャッシュ（LRU）を持ってよい（ChaosHead の `AssetCache.h`）。

### 4.2 自動で決まる仕組み（利用者は何も設定しない）

**ランチャーが渡す環境（NVS `cdenv`）。** アプリを起動する直前（自動起動・一覧から・詳細の「起動」のどれでも）に、ランチャーが書く。値が変わったときだけ書く。

| キー | 型 | 中身 |
|---|---|---|
| `v` | u8 | 形式の版（今は 1） |
| `board` | 文字列 | `"stopwatch"` / `"cores3"` |
| `launcher` | 文字列 | ランチャーの版 |
| `sd` | u8 0/1 | 起動の時点で SD が読めたか（SD の無い機種は 0） |
| `net` | u8 0/1 | Wi-Fi・ControlDeck の url・key がそろっているか（つながるかは試さない。起動を遅くしない） |
| `id` | 文字列 | 起動するアプリの id |
| `abase` | 文字列 | 素材の取り寄せ先 `<url>/api/v1/companion/device/apps/<id>/data`（`net` が 0 なら空） |

鍵・パスワードは `cdenv` に写さない。Wi-Fi・url・key は NVS の `cdwifi`・`cdctl` を読む（書かない・ログに出さない）。

**予備の Wi-Fi**: `cdwifi` の `ssid2`・`pass2`（ControlDeck で登録する 2 つめの接続先。無ければ空）も shim が読み、プライマリが見えずセカンダリが見えるときはセカンダリへつなぐ（順序は `shim/launcher_wifi.h`・design.md 21 章）。**アプリ側で `launcher_wifi.h` を含む新しい shim へ更新しないと、予備は使われない**（古い shim はプライマリだけ）。

**道の順**（`shim/launcher_plan.h` の `launcher::plan(boardHasSd, sd, net)`・host 試験あり）:
1. **SD**: `sd` が 1 のときだけ（CoreS3）。`/apps/<id>/data/<パス>`
2. **ストリーミング**: `net` が 1 のとき。`<abase>/<パス>`（`Authorization: Bearer <機器の鍵>`・Range で部分読みもできる）
3. **本体（埋め込み）**: アプリが `begin` で渡した表。**必ず最後**。基本の素材は小さく保つ（像は 4MB まで）。

StopWatch は 2 → 3。途中の道が失敗したら（SD を抜いた・Wi-Fi が切れた・サーバーが無い）次の道へ進み、止まらない。CoreS3 では、ストリーミングで取れた「ファイル全体」を SD へ書き残す（`begin` の `sdWriteback`・既定は入。次からは SD から読める。一時名へ書いて改名するので、欠けたファイルは残らない。部分読みは残さない）。

**古いランチャー・USB で単体に書いたアプリのとき**（`cdenv` が無い）: 部品は `fromLauncher=false` として、機種が CoreS3 なら自分で SD を試し、`cdwifi`・`cdctl` がそろっていればストリーミングも試し、最後に本体へ落ちる。つまり同じコードのまま動く。

**将来**（ランチャー側・未実装。streaming.md 4.3 段 3）: アプリの面の後ろの素材の区画 `d_<id>`（mmap）が入ったら、StopWatch は区画 → ストリーミング → 本体になる。アプリのコードは変えない。

### 4.2.1 SD の素材の Wi-Fi 更新（CoreS3・2026-12-08）
ControlDeck が `GET …/apps/<id>/data-index`（`CDIDX1`）と `data/<相対パス>` を配信するアプリは、ランチャーが差分だけ SD の `<root>/<相対パス>` へ取り込む（`root` は目録の見出し。chaoshead は `/`）。アプリが気にすること:
- 取り込み中はアプリは起動しない。最後に置くファイル（`last=`。chaoshead は索引・manifest）は、ほかの全部が揃ってから置かれるので、**索引・manifest が新しければ素材は揃っている**と考えてよい。
- `<root>/.cdsync/` はランチャーの作業の置き場。アプリは触らない。`*.part` は取り込み中の一時ファイル（読まない）。

### 4.3 SD を読むときの注意（CoreS3）
共通の部品が守っている決まりだが、自分で SD を触るアプリ（ChaosHead の `CardLease` など）も同じにする。
- SD は画面と同じ SPI（SCK 36・MISO 35・MOSI 37・CS 4。MISO の 35 は画面の D/C と兼用）。SD を触る前に画面の転送を終わらせる（`M5.Display.waitDMA(); M5.Display.endWrite();`）。
- `SPI.begin(36,35,37,4)` と `SD.begin(4, SPI, 20000000)` は 1 度だけ。`SPI.end()` は呼ばない（画面ごと止まった実例がある）。
- 読むのはメインのタスクから、描画の合間に。大きな素材は先読みしておき、フレームの途中で SD を待たない。

### 4.4 ストリーミングの注意
- 部品は Wi-Fi への接続を、ストリーミングが要る最初の読み出しで行う（10 秒で時間切れ。失敗したら 30 秒は試さない）。機器が話す相手は ControlDeck（または LAN のサーバー）だけ。GitHub や NAS へは直に取りに行かない（ControlDeck が取り込んで配る）。
- **場面の前にまとめて取る**（読み込み画面）。遊んでいる最中に通信を待たない。取れなかった素材は基本の素材で代える。
- 音は少しずつ取りながら鳴らすか、1 曲ずつ PSRAM に置く。PSRAM の残りを見て大きさを決める。
- 取った素材は manifest の大きさ・照合の値と合ったときだけ使う（アプリの仕事）。

### 4.5 手本
- `shim/launcher_assets.h` が `Source`（`SdSource`・`HttpSource`・`BuiltinSource`）と `Chain` の実装。`Source`・`Chain` は `launcher_chain.h`（Arduino に依らず host 試験される）。
- ChaosHead の `runtime/AssetCache.h`: PSRAM 4MB の LRU のキャッシュ。`ChaosHead/Storage.h`: 従来の SD の道（置き場は古い形の `/ChaosHead/`。新しいアプリは `/apps/<id>/data/` にそろえる）。StopWatch 版の HTTP の道（`HttpAssetSource`）はブランチ `feat/stopwatch`。共通の部品へ置き換えていく。

## 5. 作ったアプリを入れる方法

| 方法 | いつ使う | やり方 |
|---|---|---|
| 目録（Wi-Fi） | 配る・更新する | GitHub Release に `<id>-stopwatch.elf`・`<id>-cores3.elf` を載せ、ControlDeck の目録（`backend/app/companion/apps.py` の `APPS`）に `elf` の資産名を足す。管理者が画面で取り込むと、機器の一覧に出る |
| USB（`sdctl push-elf`） | 開発中・手元で入れる | `tools/sdctl.py --port <口> push-elf <id> <elf> --name … --version … [--stack N] [--flash]`（CoreS3 は既定で SD、StopWatch は本体の FAT）。素材は `/apps/<id>/data/` へ（CoreS3 は `sdsync <id>` で ControlDeck から取り込める） |

### 5.1 ホームのアイコン

ランチャーのホームはアイコン式（StopWatch は横のカルーセル・CoreS3 は 3×2 の格子）。アプリは**何もしなくてもアイコンが出る**。

| 何を用意するか | ホームでの見え方 |
|---|---|
| 何もしない | id から決まる色（12 色の見本のどれか。同じ id はいつも同じ色）のグラデーションに、**名前の頭文字**（英小文字は大文字） |
| 色を名乗る（`"color": "#RRGGBB"`） | その色のグラデーションに頭文字。明るすぎる色は、白い字が読めるところまで自動で落とす |
| 絵を渡す（`"icon"`） | 32×32 の絵を引き伸ばして、角を丸めて（StopWatch は丸く切り抜いて）出す |

- `icon` の形: **32×32 画素・RGB565・リトルエンディアン・左上から行ごと・2048 バイトを base64**（2732 文字）。形が違えば無視して、色と頭文字になる。
- 作り方: `tools/sdctl.py push-app <id> app.bin --name … --version … --icon icon.png [--color #RRGGBB]` が PNG を縮めて入れる。自分で作るなら
  `python3 -c "import base64,struct,sys;from PIL import Image;print(base64.b64encode(b''.join(struct.pack('<H',((r&0xF8)<<8)|((g&0xFC)<<3)|(b>>3)) for r,g,b in Image.open(sys.argv[1]).convert('RGB').resize((32,32)).getdata())).decode())" icon.png`
- 置く場所: SD は `/apps/<id>/app.json` の `icon`・`color`。目録（ControlDeck の `/companion/device/apps`）は各アプリの `icon`・`color`（ランチャー 0.4.0 から読む。どちらも任意）。両方にあれば SD が先。
- 絵の作り方の目安: 32×32 を 4 倍（StopWatch の中央は 128px）まで引き伸ばすので、**細い線や小さい字を入れない**。StopWatch は円に切り抜くので、**大事な部分を中央の円（直径 32 の内接円）に収める**。背景は透明にせず塗る（透明は持てない）。
- 状態の印（更新・未インストール・SD・前回起動・要注意）はランチャーがアイコンの四隅に重ねる。アプリの絵の四隅には大事なものを置かない。
- 既存のアプリ（companion・chaoshead・chaoswatch・splashbox）の絵と色の正本は [assets/app-icons/](../assets/app-icons/)（`icons.json` に `name`・`color`・`icon`。`preview.png` が両機種での見え方）。各アプリはここから SD の `app.json` と Release の `manifest.json` へ写す（ChaosHead は `assets/app-icon/` に写し、包みの道具が両方へ入れる）。
- 画面の見本は `tools/uishot`（host で全画面を PNG にする。`cmake -S tools/uishot -B build/uishot && cmake --build build/uishot && build/uishot/uishot <出力先>`）。

## 6. 仕上げの前の確かめ

AGENTS.md の 7 章（取り込むとき）で確かめる。

## 7. 参考のアプリ

| アプリ | 見どころ |
|---|---|
| SplashBox（souten-yd/SplashBox） | 両機種の env と `Board.h`、ランチャー入り。素材は本体だけ |
| ChaosWatch（souten-yd/ChaosWatch） | StopWatch の画面・音・電源の扱い（`docs/HARDWARE.md`） |
| ChaosHead（souten-yd/ChaosHead） | 素材の口（`AssetSource`）・SD・ストリーミング（`feat/stopwatch`） |
