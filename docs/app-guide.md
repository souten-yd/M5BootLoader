# アプリ・ゲームの作り方（StopWatch・CoreS3 共通）

このランチャーの上で動くアプリやゲームを作る人と AI の担い手は、**作り始める前に必ずこの文書を読みます**（AGENTS.md の決まり）。読み終えれば、次の 4 つが分かるように書いてあります。
- 両機種のアプリを同時に作る方法
- 素材（絵・音・ステージなど）を届ける 3 つの方法
- 作ったアプリを機器へ入れる方法
- 守る決まり

関係する文書:
| 文書 | 何が書いてあるか | いつ読む |
|---|---|---|
| この文書 | 作り方の全体・決まり・ひな形 | 作り始める前 |
| [rules.md](rules.md) | 機器へ書くときの決まり（書く前の確かめ・戻し方） | 実機へ書く前 |
| [streaming.md](streaming.md) | 目録からの「その場で起動」と、素材の取り寄せの設計 | 素材の取り寄せを作るとき |
| [design.md](design.md) | ランチャー自身の設計（区画表・起動と戻り・SD・LRU） | ランチャーを直すとき |

## 1. 必ず守る決まり

1. **StopWatch と CoreS3 の両方を、同時並行で作る。** 片方だけで仕上げてから移すことはしない。1 つのソースから env で両機種を作り、機種による違いは `Board.h` の 1 か所に集める（3 章）。
2. **素材を届ける 3 つの方法を、最初から用意する**（4 章）。
   - **本体**: 像（firmware.bin）に埋め込む。最低限遊べる「基本の素材」。通信も SD も無くても動く。
   - **SD**: CoreS3 のマイクロ SD に置く。全部の素材をそろえた形。
   - **ストリーミング**: ControlDeck（LAN）から、要る分だけ HTTP で取り寄せる。SD の無い StopWatch の主な道。
   
   素材は 1 つの口（`AssetSource`）を通して読む。アプリの本体のコードは、素材がどこから来たかを知らなくてよい。**どの道でも取れないときは基本の素材に落ちて、止まらずに動き続ける。**
3. **ランチャーの shim を入れる**（`shim/launcher_shim.h`）。`setup()` の最初で `launcher::begin("<id>", 版)`、30 秒ほど動いたら `launcher::confirm()`、戻る操作は `launcher::back()`。
4. **自分の OTA（`Update`）を持たない。** 更新はランチャー（目録・SD）が行う。
5. **`pio run -t upload` は使わない。** 実機へ書く前に [rules.md](rules.md) を読む。
6. **大きさ**: 像は 64KB 以上 4MB 以下（ControlDeck の目録の上限）。それより大きい素材は、本体に埋め込まず SD かストリーミングへ回す。
7. **id**: 小文字・数字・`-`・`_` だけで、12 文字まで（台帳のキー `O_<id>` が 15 文字に収まるため）。版は `x.y.z`。
8. Wi-Fi・ControlDeck の住所・鍵はランチャーの設定（NVS）を**読むだけ**にする。アプリが書き換えたり、ログに出したりしない（4.4）。

## 2. 機種の違い

| | StopWatch | CoreS3 |
|---|---|---|
| SoC・PSRAM | ESP32-S3R8・**OPI** 8MB（`memory_type = qio_opi`） | ESP32-S3・**QSPI** 8MB（`memory_type = qio_qspi`） |
| board（PlatformIO） | `esp32s3box`（専用の定義が無い。ピンは M5Unified が実行時に判定） | `m5stack-cores3` |
| 画面 | 丸い AMOLED 466×466（M5GFX のパネルは 468×468・横に 6px ずれ）。320×240 の画面は等倍のまま中央に収まる（対角 400 < 466） | 液晶 320×240（SPI） |
| 入力 | タッチ・2 つのキー（A 黄・B 青）。ランチャーと同じく短押し＝次・決定、長押し＝前・戻るにそろえると迷わない | タッチだけ。画面の下の帯を ボタン（前・次・決定・戻る）にする |
| SD | 無い | マイクロ SD（SPI。**画面と同じバス**。4.3） |
| 音 | ES8311・スピーカー（M5.Speaker）。32kHz で実績 | M5.Speaker。32kHz で実績 |
| その他 | BMI270・振動 | BMI270 |
| 区画表（ランチャー入り） | `partitions/launcher_16MB.csv` | ランチャーが書き換える（アプリの env では `default_16MB.csv` でよい。書き込みはランチャーか rules.md の手順） |
| アプリの領域 | 0x2E0000〜0xFF0000（約 13MB） | 0x2D0000〜0xFF0000（約 13MB） |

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
- platform は 55.03.313 に固定する。別の版を使うなら `core_dir` を分ける（rules.md 7 章）。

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
#endif

void setup() {
#if APP_LAUNCHER
  launcher::begin("myapp", APP_VERSION);   // 最初に。以後のリセットはランチャーへ戻る
#endif
  auto cfg = M5.config();
  M5.begin(cfg);
  assets::begin();                          // 4 章: 本体 → SD → ストリーミングの順に使える道を調べる
}

void loop() {
  static uint32_t t0 = millis(); static bool ok = false;
#if APP_LAUNCHER
  if (!ok && millis() - t0 > 30000) { launcher::confirm(); ok = true; }
#endif
  // 戻る操作（例: B の長押し）で M5.Speaker.stop(); launcher::back();
}
```

## 4. 素材を届ける 3 つの方法

### 4.1 考え方
- 素材の正本は、アプリのリポジトリの `assets/` 1 か所に置く。3 つの道へは、そこから道具で作る（手で写さない）。
- 素材の一覧（**manifest**）を 1 つ作り、3 つの道で共有する。中身はパス・大きさ・照合の値（sha256 か CRC32）。アプリは manifest を見て、取ったものを照合してから使う。
- アプリは `AssetSource` を通して読み、PSRAM のキャッシュ（LRU）に置く。

```cpp
struct AssetSource {                    // 3 つの道に共通の口（ChaosHead の runtime/AssetCache.h と同じ形）
  virtual bool read(const AssetRecord &r, void *out, size_t n) = 0;   // r = manifest の 1 行（パス・大きさ・照合の値）
  virtual ~AssetSource() = default;
};
```

### 4.2 探す順と、道ごとの置き方

| 順 | 道 | 置き方 | 使える機種 | 今使えるか |
|---|---|---|---|---|
| 1 | **SD** | `/apps/<id>/data/<パス>`（manifest は `/apps/<id>/data/manifest.bin`） | CoreS3 | 使える |
| 2 | **本体（取り寄せた素材を残す）** | アプリの面の後ろの素材の区画 `d_<id>`。mmap で直に読む | 両方 | **未実装**（ランチャー側。streaming.md 4.3・段 3） |
| 3 | **ストリーミング** | `<ControlDeck>/api/v1/companion/device/apps/<id>/data/<パス>`（機器の鍵で取る。予定）。それまでは LAN の静的なサーバー `http://<PC>:<port>/<id>/<パス>` | 両方（Wi-Fi） | アプリ側で作れる（ControlDeck の口は予定） |
| 4 | **本体（埋め込み）** | 像の中の定数の配列（基本の素材） | 両方 | 使える |

- 4 は必ず用意する（どの道も使えないときに落ちる先）。基本の素材は小さく保つ（像は 4MB まで）。
- CoreS3 は 1 → 3 → 4、StopWatch は 3 → 4。2 が入ったら、StopWatch は 2 → 3 → 4 になり、一度取った素材は通信が無くても使える。
- ストリーミングで取ったものを CoreS3 は SD に書き残してよい（次からは 1 で読める）。

### 4.3 SD を読むときの注意（CoreS3）
- SD は画面と同じ SPI（SCK 36・MISO 35・MOSI 37・CS 4。MISO の 35 は画面の D/C と兼用）。SD を触る前に画面の転送を終わらせる（`M5.Display.waitDMA(); M5.Display.endWrite();`）。ChaosHead の `CardLease` が手本。
- `SPI.begin(36,35,37,4)` と `SD.begin(4, SPI, 20000000)` は 1 度だけ。`SPI.end()` は呼ばない（画面ごと止まった実例がある）。
- 読むのはメインのタスクから、描画の合間に。大きな素材は先読みしておき、フレームの途中で SD を待たない。

### 4.4 ストリーミングの注意
- Wi-Fi はランチャーの設定を読むだけ: NVS の `cdwifi`（`ssid`・`pass`）と `cdctl`（`url`・`key`）。ControlDeck へは `Authorization: Bearer <key>` を付ける（ランチャーの `src/ctl.cpp` と同じ）。値はログに出さない。
- 機器が話す相手は ControlDeck（または LAN のサーバー）だけ。GitHub や NAS へは直に取りに行かない（ControlDeck が取り込んで配る）。
- **場面の前にまとめて取る**（読み込み画面）。遊んでいる最中に通信を待たない。取れなかった素材は基本の素材で代える。
- 音は少しずつ取りながら鳴らすか、1 曲ずつ PSRAM に置く。PSRAM の残りを見て大きさを決める。
- 取った素材は manifest の大きさ・照合の値と合ったときだけ使う。

### 4.5 手本: ChaosHead
- `runtime/AssetCache.h`: `AssetSource` と PSRAM 4MB の LRU のキャッシュ。
- `ChaosHead/Storage.h`: SD の道（manifest.bin・照合・SD が無ければ基本の絵）。置き場は古い形の `/ChaosHead/`。新しいアプリは 4.2 の `/apps/<id>/data/` にそろえる。
- StopWatch 版の HTTP の道（`HttpAssetSource`）は 2026-12-07 からブランチ `feat/stopwatch` で作っている。確かめ終わったら、共通の部品としてこのリポジトリの `shim/` へ移す予定（移したらこの節を書き換える）。

## 5. 作ったアプリを入れる方法

| 方法 | いつ使う | やり方 |
|---|---|---|
| 目録（Wi-Fi） | 配る・更新する | GitHub Release に `<id>-launcher.bin`（StopWatch）と `<id>-cores3-launcher.bin`（CoreS3）を載せる。ControlDeck の `backend/app/companion/apps.py` の `APPS` に repo と資産名を足す（ControlDeck への PR）。管理者が画面で取り込むと、機器の一覧に出る |
| SD（CoreS3） | 目録を通さず手元で入れる・素材ごと渡す | `tools/sdctl.py push-app --port …` で `/apps/<id>/app.bin` と `app.json`（`{"name","version","sha256"}`、任意で `description`・32×32 の `icon`）を置く。素材は `/apps/<id>/data/` へ |
| USB で面へ直に | 開発中の差し替え | [rules.md](rules.md) 3 章の 2。書く前の確かめ（機器の MAC・`fuser`・区画表・控え）を必ずする |

ランチャーは、目録や SD に新しい版があれば「更新あり」を出し、起動の操作で入れ替える。面が足りなければ、SD に元のあるアプリから古い順に空ける。

## 6. 仕上げの前の確かめ（PR を出す前）

- [ ] `pio run -e cores3-launcher` と `pio run -e stopwatch-launcher` が両方とも通る。像は 4MB 以下。
- [ ] `grep -ac "CDLAUNCHER-SHIM:1" firmware.bin` が両方の像で 1 以上。
- [ ] 素材の 3 つの道（本体・SD・ストリーミング）をそれぞれ確かめた。**どの道も無い状態**（SD 無し・Wi-Fi 無し）でも起動して遊べる。
- [ ] 両機種の実機で、起動 → 遊ぶ → 戻る（`launcher::back()` とリセット）→ ランチャーの `slots` に版が出る、まで確かめた（rules.md 5 章）。
- [ ] 鍵・Wi-Fi のパスワードがコード・ログ・コミットに無い。
- [ ] README に、両機種の操作の割り当てと、素材の置き方を書いた。

## 7. 参考のアプリ

| アプリ | 見どころ |
|---|---|
| SplashBox（souten-yd/SplashBox） | 両機種の env と `Board.h`、ランチャー入り。素材は本体だけ |
| ChaosWatch（souten-yd/ChaosWatch） | StopWatch の画面・音・電源の扱い（`docs/HARDWARE.md`） |
| ChaosHead（souten-yd/ChaosHead） | 素材の口（`AssetSource`）・SD・ストリーミング（`feat/stopwatch`） |
