# M5OS — ランチャーを置き換える常駐の OS（ELF アプリを PSRAM で動かす）

この文書だけ読めば、同じ OS とアプリを作り直せるように書く。決まりが変わったら、この文書・`AGENTS.md`・`docs/app-guide.md` を同じ PR で直す。

## 0. 経緯と決定（利用者・2026-12-12）

- 「インストールを基本にすると、16MB に基礎の部分が入る分（ランチャーを含めて 3 つほど）しか入らない。OS で起動し、その中でアプリを起動して OS へ戻る形にしたい」。
- 「ChaosHead などを StopWatch でストリーミングしながら起動できるなら、その方法を取りたい」→ 試作で動いた（1 章）。
- 「CoreS3 も速くなるなら共通にする。今あるアプリとランチャーは全部消して OS に入れ替えてよい。最大の効率で」。
- 「CoreS3 は SD カードが主・Wi-Fi は副（素材の取り方を選べる）。CoreS3 は SD から手元で起動できるように」。

## 1. 結果（実機で確かめたこと）

| 項目 | ネイティブ（フラッシュの面に入れる） | M5OS（ELF を PSRAM で実行） |
|---|---|---|
| ChaosHead の大きさ | 2.3MB（ライブラリ込みの像） | **656KB**（ゲームの部分だけ） |
| 起動 | 面へ書いてから起動 | 本体の FAT から読み込み **115ms**（フラッシュの面に書かない） |
| 戦闘の速さ（`bench 20`・stage 100・絵と Wi-Fi あり） | 17.9fps（描画 35.9ms） | **18.3fps**（描画 35.0ms）＝ネイティブの 102% |
| 入れられる本数 | 面の空きで 3〜4 本 | 置き場（本体 FAT 6.8MB・CoreS3 は SD）の空きだけ |

StopWatch（2026-12-12）。速さが揃ったのは 3 章の内蔵 RAM の直しの後（直す前は 16.0fps）。

## 2. 全体の形

```
電源 → bootloader → M5OS（ota_0 か ota_1。A/B の 2 面）
  ├ 起動の要求が無い: 時計・一覧・目録・設定・SD など（ランチャーと同じ画面・同じソース src/ を -DM5OS で作る）
  └ 起動の要求がある（NVS cdlaunch の osreq）: 画面の部品・Wi-Fi を作る前に ELF を読み込み、loop のタスクで app_main を呼ぶ
アプリの「戻る」（launcher::back()・esp_restart）→ 再起動 → 要求は消えているので一覧へ
```

### 2.1 区画表（`partitions/os_stopwatch.csv`・`os_cores3.csv`）

| 区画 | StopWatch | CoreS3 | 中身 |
|---|---|---|---|
| nvs | 0x9000 / 64KB | 0x9000 / 20KB | **ランチャーの表と同じ位置**。Wi-Fi・ControlDeck の登録・各アプリのセーブ（Preferences）が残る |
| otadata | 0x19000 | 0xE000 | 起動する OS の面 |
| ota_0 / ota_1 | 4.5MB ×2 | 4.5MB ×2 | OS（今 4.1〜4.3MB）。自己更新は空いている面へ書いて切り替える |
| ffat | 0x920000 / 6.8MB | 0x910000 / 6.9MB | FAT（ウェアレベリング）。`/apps/<id>/app.elf`・`app.json`・素材 |
| coredump | 0xFF0000 | 0xFF0000 | |

### 2.2 アプリの置き場（`os/appstore.h`）

- 形はランチャーの SD と同じ: `/apps/<id>/app.elf` と `app.json`（`{"name","version","sha256",…}`。sha256 は app.elf のもの・`sdcat.h` の形）。素材は `/apps/<id>/data/`（アプリが自分で読む）。
- **CoreS3 は SD が主**: 目録から入れるとき、SD があれば SD へ、無ければ本体の FAT へ。SD のアプリは**そのまま SD から起動**する（本体へ写さない）。同じ id が両方にあれば新しい版、同じ版なら SD。
- **StopWatch は本体の FAT だけ**（SD が無い）。
- 起動は置き場から PSRAM（4 バイト境界）へ全部読み、sha256 を照合してから再配置する。

### 2.3 起動の流れ（`os/elfrun.*`・`src/main.cpp` の `osLaunch`・`osRunEarly`）

1. 一覧で「起動」→ `osLaunch(id, 置き場)`: 台帳（最後に使ったアプリ `lastid`・`lastwh`）を書き、`cdenv` を書き（`envstore::publish`。アプリの素材の道はこれで決まる）、`elfrun::request` が NVS に `osreq` を書いて再起動する。
   - **RTC_NOINIT のメモリは esp_restart の後に残らなかった**（S3・実測）。要求は NVS に置く。
2. OS の `setup()` の最初で `elfrun::take` が要求を受け取り（1 回きりで消す）、ELF を読み込む。本体の FAT は閉じ、SD はバスを手放してから（アプリが自分で開く）、`esp_ota_mark_app_valid_cancel_rollback` を呼んで、**呼んだ loop のタスク（16KB・`SET_LOOP_TASK_STACK_SIZE`）でそのまま** `app_main(argc, argv)` を呼ぶ。
3. アプリが戻れば `stay` を付けて再起動（一覧に留まる）。落ちれば reset の理由で「失敗」と出し、自動起動しない。
4. 自動起動（設定 › 自動起動）: 前回のアプリを、1.5 秒の待ちの後に同じ流れで起動する（SD のアプリも）。

### 2.4 アプリから OS を守る（`os/elfsym.cpp` の差し替え）

古い shim の `begin()`・`back()` は otadata を消して「次はランチャー」にする。M5OS では otadata を消すと古い面の OS が起動しうるので、アプリからの次の 2 つは**何もせず成功を返す**:
- `esp_partition_erase_range`（otadata の区画だけ）
- `esp_ota_set_boot_partition`

`back()` の残り（`stay` を書いて `esp_restart`）はそのまま効き、OS の一覧へ戻る。

### 2.5 公開の記号（アプリが使える関数）

- 範囲は `tools/gen_keep.py`: M5Unified・M5GFX（フォントのデータと HDMI を除く）・Arduino の core とライブラリ（WiFi・HTTPClient・NetworkClientSecure・Preferences・SD・FS・FFat・SPI・Wire）・ESP-IDF の基本（FreeRTOS・heap・esp_timer・ringbuf・log・GPIO・I2S・LEDC・SPI・I2C・NVS）・libm・C の標準の一部。OS が使わない関数も `-Wl,-u` でリンクに残す。
- **公開しないもの**: TinyUSB（Serial は HWCDC なので不要・内蔵 RAM 31KB）と Bluetooth（IRAM 20KB）。使うアプリが出たら考える。
- 表（`tools/gen_exports.py`）は名前の FNV-1a 32 ビットと番地の組。名前の文字列は持たない。ハッシュが重なればビルドを止める。2 回目のリンクの `firmware.elf` から作り、3 回目で入れる（`tools/build_os.sh`。1 回目は部品を作るだけ）。
- **OS を作り直したら、ELF は作り直さなくてよい**（名前で結ぶので番地が変わっても動く）。ただし公開の範囲を狭めたら、その記号を使う ELF は起動しない（読み込みの失敗で一覧へ戻る）。

### 2.6 フォント

OS はゴシックの 12・16・20・24 だけを持つ。ほかの大きさ（28・32・P 系・DejaVu など）はアプリが自分の ELF に持つ必要があるが、**今の `tools/elfapp.py` の FALLBACK は `lgfx_fonts.cpp.o` を丸ごと取るため ld が落ちる**（2026-12-12・SplashBox・Companion）。直すまでは、OS の `KEEP_FONTS` に足すか、アプリが 12〜24 を使う。

## 3. 内蔵 RAM の決まり（速さはここで決まる）

ChaosHead は画面のフレームバッファ（320×240×2 = 153.6KB）を**内蔵 RAM の 1 つの塊**に取れないと PSRAM に置き、描画が 10% 以上遅くなる。M5OS で守ること:

1. **アプリはまっさらな状態で始める**: 起動の要求は再起動をまたぎ、OS の画面・Wi-Fi・FAT を作る前に実行する。OS の作業用の大きなバッファは `src/psbuf.h` の `PSBUF`（M5OS では初めて使うときに PSRAM に取る）。4KB 以上の静的な配列を足さない。
2. **アプリ用に別のスタックを内蔵 RAM に取らない**: 一番大きい塊から 32KB を取られて、153.6KB が入らなくなった（実測）。loop のタスク（16KB）でそのまま動かす。
3. **公開の範囲に、使わない部品を入れない**（その静的な領域が内蔵 RAM を食う）。足すときは `xtensa-esp32s3-elf-size -A firmware.elf` の `.dram0.bss`・`.iram0.text` を前後で比べる。
4. 測るのは実機の `bench`（ChaosHead）と、OS の `ver` に出る直前の記録（`last=run <id> … internal=… largest=…`）。

| 版（StopWatch） | IRAM | DRAM（data+bss） | 起動時の最大の塊 | ChaosHead |
|---|---|---|---|---|
| 最初 | 125KB | 134KB | — | 16.3fps（画面 PSRAM） |
| TinyUSB・BT を外す | 104KB | 100KB | 172KB | 16.2fps（32KB のタスクに取られる） |
| loop で実行・PSBUF・FAT を閉じる | 104KB | 67KB | — | **18.3fps（画面 内蔵）** |

## 4. アプリの作り方（ELF）

### 4.1 入口と約束

```cpp
// apps/<id>/entry.cpp（このリポジトリに置く。アプリのソースは変えない）
extern "C" int app_main(int argc, char **argv) {   // argv[0] = id・argv[1] = 機種（"stopwatch"/"cores3"）
  setup();
  for (;;) loop();
  return 0;
}
```
- `M5.begin()`・Wi-Fi・SD はアプリが自分で始めてよい（ネイティブと同じソースのまま動く）。
- 例外・RTTI・`thread_local` は使えない（Arduino の libstdc++ が no-rtti。`__cxa_thread_atexit` は公開していない）。
- `std::map`・`std::set`（`_Rb_tree_*`）は今は公開していない（KarageDungeon が要る・2026-12-12）。
- 自分の OTA（`Update`）を持たない。otadata は触っても無効（2.4）。
- ELF の中の記号は隠す（`-fvisibility=hidden`）。OS と同じ名前の大域の記号は OS の方に結ばれる。

### 4.2 作る

```bash
tools/build_os.sh stopwatch                        # 先に OS（.pio/build/os_<機種>/exports.txt が公開の一覧）
tools/build_apps.sh chaoshead <ChaosHead の checkout> stopwatch     # 既存のアプリ（旗は各アプリの launcher の env から写した）
python3 tools/elfapp.py --env os_stopwatch --out out.elf apps/hello/hello.cpp   # 新しいアプリ
```
- `elfapp.py` は OS と同じ旗・同じヘッダ（`pio project metadata`）で翻訳し、`-fPIC -nostdlib -shared -e app_main` でリンクする。**OS が公開していない記号を使っていたら、ビルドで止まって一覧を出す**（照合が関門。表は名前を持たないので、実機では見つけられない）。
- 既存のアプリの ELF 化の状況（2026-12-12）: ChaosHead（StopWatch・実機で 18.3fps）・ChaosDiving（両機種のリンクまで）・ChaosWatch（StopWatch のリンクまで）。SplashBox（フォント）・KarageDungeon（`_Rb_tree`・`thread_local`）・Companion（フォント・WebServer・自分の OTA）は記号が足りない。

### 4.3 入れる

```bash
python3 tools/sdctl.py push-elf <id> out.elf --name 名前 --version 1.0 [--flash] [--launch] --port /dev/ttyACMx
```
- CoreS3 は既定で SD の `/apps/<id>/`、`--flash` で本体の FAT。StopWatch は常に本体の FAT。
- 目録（ControlDeck）からは、各アプリの `elf: {url, sha256, size}` を読む（`url` が絶対なら GitHub の Release などから直に取る。鍵は ControlDeck の住所へだけ送る）。`elf` の無いアプリは「M5OS 用の配信がありません」。
- 素材は今までと同じ道（`cdenv` → shim の `launcher_assets.h`）。StopWatch でも `sdctl sync` で本体の FAT へ素材を置ける（パスは同じ `/apps/<id>/data/…`）。

## 5. セーブデータ

- アプリのセーブ（Preferences ＝ NVS の名前空間: ChaosHead `chaoshead`・ChaosDiving `chaosdiving`・SplashBox `splashbox` など）は **nvs の区画に残る**。OS の区画表は nvs を同じ位置に置き、`tools/os_install.py` は nvs を書かない。ELF でも同じ名前空間を読むので、ネイティブのときのセーブがそのまま続く（仕組みの上で。セーブの中身が続いたかの実機の確認はまだ）。
- 消えるのは、フラッシュの面・SPIFFS・LittleFS に置いていたもの（今のアプリには無い）。入れ替えの前の全体のバックアップ（16MB）から戻せる。
- アプリを消しても（一覧の削除）、ELF と app.json だけを消し、素材（`data/`）と NVS のセーブは残す。

## 6. 機器へ入れる（`tools/os_install.py`）

```bash
tools/build_os.sh stopwatch
python3 tools/os_install.py --board stopwatch --port /dev/ttyACM0 --mac <MAC> --backup <16MB の控えの置き場> --yes
# OS だけ入れ直す（置いたアプリを残す）: --keep-ffat
```
- 手順: `fuser` で使用中でないか → MAC の照合（違えば書かない）→ 16MB のバックアップ（あれば読まない）→ otadata を消す → ffat を消す（前の表のアプリの残りを FAT と読み違えないように）→ bootloader・区画表・OS（ota_0）を書く。nvs は触らない。像に `M5OS-SELF:1|<機種>|` が無ければ書かない（別の機種の像を防ぐ）。
- 既定は命令を出すだけ（`--yes` で書く）。`pio run -t upload` は使わない（rules.md）。同じ機器を触る担い手に予告する。
- 戻すとき: バックアップを `write_flash 0 <控え>` で全部書く。

## 7. OS の自己更新（A/B）

メニュー › アップデート（ランチャーと同じ画面）。`/companion/device/launcher?board=<機種>&kind=m5os` の配信を、空いている面へ書き、sha256 と印（`M5OS-SELF:1|<機種>|`）を確かめてから起動先にして再起動する。新しい OS が一覧まで来たら `esp_ota_mark_app_valid_cancel_rollback`。来なければ bootloader が前の面へ戻す。**ControlDeck 側の `kind=m5os` の配信はまだ無い**（無ければ「配信はありません」）。

## 8. USB シリアルの命令（OS）

| 命令 | 中身 |
|---|---|
| `ver` | 版・reset の理由・内蔵 RAM・直前のアプリの記録（`last=`） |
| `apps` | 置き場の ELF（`flash|sd id 版 大きさ sha256`） |
| `launch <id> [sd|flash]` | 起動（既定は SD にあれば SD） |
| `rescan` | 置き場を読み直す |
| `ls`・`put`・`get`・`sha`・`rm`・`mkdir` | ファイル（`tools/sdctl.py`）。CoreS3 は SD、`/ffat/…` は本体の FAT。StopWatch は全部が本体 |
| `prov`・`touchcal`・`sdsync` ほか | ランチャーと同じ |

## 9. まだのこと

- ControlDeck の目録に `elf` と OS の配信（`kind=m5os`）を足す。各アプリの CI で `*-stopwatch.elf`・`*-cores3.elf` を Release に添える。
- 公開の記号を足す: `_Rb_tree_*`・`__atomic_exchange_1`・`esp_ota_get_partition_description`・フォント（2.6）。
- CoreS3 の実機の確認（2026-12-12 に OS を書いた。アプリはまだ置いていない）。
- 画面の文言（「ランチャー」「区画」）を OS 向けに直す。
