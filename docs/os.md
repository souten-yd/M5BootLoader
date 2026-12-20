# M5OS — ランチャーを置き換える常駐の OS（ELF アプリを PSRAM で動かす）

この文書だけ読めば、同じ OS とアプリを作り直せるように書く（仕組み・手順・記録）。

> **決まりは [AGENTS.md](../AGENTS.md) だけに書く**（2026-12-14 に統合）。この文書は仕組み・手順の詳細と記録で、決まりは書かない。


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

StopWatch（2026-12-12）。速さが揃ったのは内蔵 RAM の直しの後（perf-checklist.md 21 章）（直す前は 16.0fps）。

**CoreS3**（2026-12-12・SD から起動・素材も SD）: ChaosHead 16.4fps（同じ機器のネイティブ 16.6fps＝98.5%）。SD からの読み込みは 0.5〜0.7 秒（本体の FAT は 0.1〜0.2 秒）。

既存の 6 アプリの実機の起動（2026-12-12）:

| アプリ | StopWatch（本体） | CoreS3（SD） | 備考 |
|---|---|---|---|
| ChaosHead 0.4.3 | 18.3fps | 16.4fps | |
| ChaosDiving 0.9.37（2026-12-14） | 潜水 76ms（高） | 潜水 47ms | stack 32KB |
| SplashBox | 36fps | 起動 | フォント 28・32 はアプリが持つ |
| ChaosWatch | 34fps | 61fps | stack 24KB。2026-12-14 に shim を正本へ（古い shim は otadata を消していた。ChaosWatch PR #13） |
| KarageDungeon | 起動 | 起動 | `thread_local` を static に |
| Companion 0.6.0（2026-12-14） | 起動・設定・ホームへ | — | 自分の Wi-Fi の入口と OTA を外し、登録は OS（Companion PR #16）。StopWatch だけ |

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
- 起動は置き場から PSRAM（4 バイト境界）へ全部読み、sha256 を照合してから再配置する。**sha256（16 進 64 桁）の無い app.json は起動しない**・大きさ 0 は置かない（2026-12-19）。
- 本体の FAT のマウントに失敗しても、**区画の先頭が全部 0xFF（一度も作られていない）のとき以外は作り直さない**（`src/ffatopen.h`。起動の経路は空でも作り直さない）。

### 2.3 起動の流れ（`os/elfrun.*`・`src/main.cpp` の `osLaunch`・`osRunEarly`）

1. 一覧で「起動」→ `osLaunch(id, 置き場)`: 台帳（最後に使ったアプリ `lastid`・`lastwh`）を書き、`cdenv` を書き（`envstore::publish`。アプリの素材の道はこれで決まる）、`elfrun::request` が NVS に `osreq` を書いて再起動する。
   - **RTC_NOINIT のメモリは esp_restart の後に残らなかった**（S3・実測）。要求は NVS に置く。
2. OS の `setup()` の最初で `elfrun::take` が要求を受け取り（1 回きりで消す）、ELF を読み込む。本体の FAT は閉じ、SD はバスを手放してから（アプリが自分で開く）、`esp_ota_mark_app_valid_cancel_rollback` を呼んで、**呼んだ loop のタスク（16KB・`SET_LOOP_TASK_STACK_SIZE`）でそのまま** `app_main(argc, argv)` を呼ぶ。
   - 再配置が済むと、`elfrun::run` が ELF の元の像（PSRAM）を返してから `app_main` を呼ぶ（再配置は像を `text`・`data` へ写すだけで、あとから像を指す物が残らない。`lib/elf_loader` で確認）。
   - `app_main` に入って 20 秒たつと、OS が起動の確認の印（`cdlaunch` の `ok = try`）を書く（`esp_timer`。shim の `launcher::confirm()` を呼ばないアプリでも自動起動が止まらない。呼んでも同じ値）。
   - **Net（目録からその場で起動）**: 要求が `where=2` のとき、手順 2 の前に Wi-Fi → 取得 → sha256 照合 →（置き場へ写し）を行う。詳細は [streaming.md 4.2](streaming.md)。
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

### 2.5.1 艦隊ペアのUSB書き込み（試験ビルド専用）

ControlDeck のUSB管理へ渡す最小の機器側契約。既定のM5OSには入らない。試験時だけ `PLATFORMIO_BUILD_SRC_FLAGS=-DM5OS_FLEET_USB_ENABLE tools/build_os.sh <stopwatch|cores3>`。Wi-Fiやネットワークからの入口は作らず、OSホームの既存物理USBコンソールにだけ入れる。ControlDeck側の書き込み・ゲーム内のチャレンジ認証はこのスライスに含まない。

- `fleet status` は規格版・機種・有効/候補/拒否境界の世代だけを返す。応答は `fleet v=1 board=cores3 ok active=0 staged=0 floor=0` の1行（StopWatchなら `board=stopwatch`）。鍵・ペアID・MACは表示しない。
- `fleet stage <対象MAC> <display|watch> <世代> <ペアID> <相手MAC> <鍵>` は候補だけを置く。MACは区切りなしの小文字16進12文字、ペアIDは32文字、自明でないランダムな鍵は64文字、世代は0ではない32ビット十進数。対象はUSBのTTY名ではなく端末のeFuse MACと一致させ、ディスプレイはCoreS3、操作側はStopWatchに限る。
- `fleet commit <対象MAC> <世代> <ペアID>` で一致する候補を有効にする。同じ確定を再試行しても変更しない。新しい世代に同じ鍵は流用できない。候補書き込みだけで旧ペアを止めない。2台の確定は単一の処理ではないので、将来ゲーム側は不一致を必ず拒否し、画面は片側失敗を成功と表示しない。
- `fleet clear <対象MAC> <世代> <ペアID>` は現在の一致する有効/候補を消し、旧世代の投入を拒む境界は残す。有効な相手がある場合には古い消去指示や候補だけを指定しても消さない。返り値は `ok` / `unchanged` / `invalid` / `wrong_device` / `wrong_role` / `stale` / `mismatch` / `reused_key` / `storage_error`。
- 専用名前空間 `cdfleet` の `pair1` だけ。基板のeFuse MACにもひも付けた、形式付き130バイトの単一NVS blobで、ランチャー登録・Wi-Fiパスワード・アプリのセーブは変更しない。別アプリのNVSやセーブ同期にこの資格を混ぜない。壊れた／未対応の形式を上書きしない。論理的に失効させるもので、フラッシュ残留への物理消去は保証しない。
- 端末側は対象・役割・世代を照合する。管理画面側の所有者・USB登録・送信直前の安定したFD照合は引き続き必要。コマンドや生の鍵をホストのログ・シェル履歴・診断へ出さない。


### 2.6 フォント

OS が公開するのは、ゴシックの 12・16・20・24、プロポーショナルのゴシック 16・20・24・28（OS の画面が使うので大きさは増えない）、DejaVu 9・12・18・24・40・56・72。
ほかのフォント（ゴシック 28・32 など）は、`tools/elfapp.py` がアプリの中に作る: `lgfx_fonts.cpp` の `const U8g2font 名前 = { データ };` の行から物の定義を生成し（`fonts_gen.cpp`）、データ（`lgfx_font_japan_gothic_28` など）は Fonts/ の部品から `ld -r --gc-sections` で切り出す。`lgfx_fonts.cpp.o` を丸ごと取ると、vtable が OS を指していて ld が内部エラーで落ちる（2026-12-12）。

## 3. 内蔵 RAM

速さとメモリの話は [perf-checklist.md](perf-checklist.md) の 1 本にまとめた（E 章・21 章）。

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
- 例外・RTTI は使えない（Arduino の libstdc++ が no-rtti）。
- `thread_local` は使えない（elf_loader が TLS の再配置を読めず「info=51 is not supported」で起動しない）。1 つのタスクだけが使うなら `--flag=-Dthread_local=` で static にする（KarageDungeon）。
- `std::map`・`std::set`・`new[]/delete[]`・libgcc の算術の補助は公開している（2026-12-12 に足した）。
- 自分の OTA（`Update`）を持たない。アプリから app の区画・otadata への書き込みと `esp_ota_begin` は OS が止める（2.4）。
- **スタック**: 既定は OS の loop のタスク（16KB）で動く。足りないアプリは `app.json` の `"stack"`（バイト。`sdctl push-elf --stack 32768`）を書く。16KB より大きいと、内蔵 RAM の一番大きい塊を避けた別のタスクで動かす（画面のフレームバッファを内蔵に取るアプリの邪魔をしない）。ChaosDiving 32KB・ChaosWatch 24KB。あふれると `Stack canary watchpoint triggered` で落ちる（どの関数かは 4.3）。
- コードが 256KB を超える ELF は、定数を関数の近くに置く（`elfapp.py` が `-mtext-section-literals` を付ける。付けないと `l32r: literal target out of range` でリンクが落ちる）。
- ELF の中の記号は隠す（`-fvisibility=hidden`）。OS と同じ名前の大域の記号は OS の方に結ばれる。

### 4.2 作る

```bash
tools/build_os.sh stopwatch                        # 先に OS（.pio/build/os_<機種>/exports.txt が公開の一覧）
tools/build_apps.sh chaoshead <ChaosHead の checkout> stopwatch     # 既存のアプリ（旗は各アプリの launcher の env から写した）
python3 tools/elfapp.py --env os_stopwatch --out out.elf apps/hello/hello.cpp   # 新しいアプリ
```
- `elfapp.py` は OS と同じ旗・同じヘッダ（`pio project metadata`）で翻訳し、`-fPIC -nostdlib -shared -e app_main` でリンクする。**OS が公開していない記号を使っていたら、ビルドで止まって一覧を出す**（照合が関門。表は名前を持たないので、実機では見つけられない）。
- OS に無いフォント（ゴシック 28・32 など）は、`elfapp.py` が `lgfx_fonts.cpp` の定義の行からフォントの物をアプリの中に作り、データを Fonts/ の部品から切り出す（2.6）。
- 既存のアプリの状況は 1 章の表。ソースは各リポジトリのまま（このリポジトリには入口 `apps/<id>/entry.cpp` と `tools/build_apps.sh` の旗だけを置く）。

### 4.3 落ちたとき（どの関数か）

OS は実行の直前に `[os] elf entry=0x…` を出す。Backtrace の ELF の中の番地（OS の firmware.elf で `??` になるもの）は:
```bash
python3 tools/elfaddr.py .pio/elfapp/<id>-<機種>.elf.unstripped 0x<entry> "<Backtrace の行>"
```
OS の側の番地は `xtensa-esp32s3-elf-addr2line -pfiaC -e .pio/build/os_<機種>/firmware.elf`。

### 4.4 入れる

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
- **セーブの同期**（SD・ControlDeck・機器のあいだで自動。アプリは変えず、app.json の `save.sync` で宣言）は [savesync.md](savesync.md)。

## 6. 機器へ入れる（`tools/os_install.py`）

```bash
tools/build_os.sh stopwatch
python3 tools/os_install.py --board stopwatch --port /dev/ttyACM0 --mac <MAC> --backup <16MB の控えの置き場> --yes
# OS だけ入れ直す（置いたアプリを残す）: --keep-ffat
```
- 手順: `fuser` で使用中でないか → MAC の照合（違えば書かない）→ 16MB のバックアップ（あれば読まない）→ otadata を消す → ffat を消す（前の表のアプリの残りを FAT と読み違えないように）→ bootloader・区画表・OS（ota_0）を書く。nvs は触らない。像に `M5OS-SELF:1|<機種>|` が無ければ書かない（別の機種の像を防ぐ）。
- 既定は命令を出すだけ（`--yes` で書く）。`pio run -t upload` は使わない（AGENTS.md 2 章）。同じ機器を触る担い手に予告する。
- 戻すとき: バックアップを `write_flash 0 <控え>` で全部書く。

## 7. OS の自己更新（A/B）

メニュー › アップデート（ランチャーと同じ画面）。`/companion/device/launcher?board=<機種>&kind=m5os` の配信を、空いている面へ書き、sha256 と印（`M5OS-SELF:1|<機種>|`）を確かめてから起動先にして再起動する。新しい OS が一覧まで来たら `esp_ota_mark_app_valid_cancel_rollback`。来なければ bootloader が前の面へ戻す。**ControlDeck 側の `kind=m5os` の配信はまだ無い**（無ければ「配信はありません」）。

## 8. USB シリアルの命令（OS）

| 命令 | 中身 |
|---|---|
| `ver` | 版・reset の理由・内蔵 RAM・直前のアプリの記録（`last=`） |
| `apps` | 置き場の ELF（`flash|sd id 版 大きさ sha256`） |
| `launch <id> [sd|flash]` | 起動（既定は SD にあれば SD） |
| `launch <id> net [keep\|cut]` | 目録をその場で取り、置き場に書かずに ELF を取って起動（Wi-Fi は keep=つないだまま・cut=切って渡す。省くと設定の既定）。シリアルに `[os] net wifi=…ms get=…ms bytes=… sha=ok cache=…` |
| `netopt [keep=0\|1] [cache=0\|1]` | その場起動の設定（Wi-Fi をつないだまま渡す・置き場への写し。既定はどちらも 1）。`OK netopt keep= cache=` |
| `rescan` | 置き場を読み直す |
| `ls`・`put`・`get`・`sha`・`rm`・`mkdir` | ファイル（`tools/sdctl.py`）。CoreS3 は SD、`/ffat/…` は本体の FAT。StopWatch は全部が本体 |
| `save list` | 同期の対象になりうるアプリごと: `save <id> sync= keys= bytes= sha= prev=<rev>:<sha16> copy=`（`END last=` に台帳 `ossy`） |
| `save sync` | 今すぐ同期（ControlDeck との突き合わせ。`RUNNING` → `OK` / `ERR failed`。裏のタスクが動いていれば終わるのを待つ） |
| `save export <id>` | 手元のセーブを束にして `/saves/<id>.cdsv` へ（CoreS3 は SD・StopWatch は本体の FAT）。`OK <path> bytes= keys= sha256=`。PC へは `get /saves/<id>.cdsv` |
| `save import <id> [prev]` | `/saves/<id>.cdsv`（`prev` なら `.prev`）を検査して NVS へ書き戻す。失敗は元へ戻す。前回の記録は変えない（次の同期で ControlDeck へ送られる） |
| `prov`・`touchcal`・`sdsync` ほか | ランチャーと同じ |

起動をくり返して成功率と時間（中央値・最大）・失敗の種類を表にする道具: `tools/launchloop.py --port <口> --app <id> [--where flash|sd|net] --n 20 --ready "<返事>" --ready-cmd "<命令>" --hold 10 --back "t back"`（手順は `--help`）。

## 9. まだのこと

- ControlDeck の目録に `elf` と OS の配信（`kind=m5os`）を足す。各アプリの CI で `*-stopwatch.elf`・`*-cores3.elf` を Release に添える。
- ~~Companion の ELF 化~~（2026-12-14 済み。自分の Wi-Fi の入口・OTA を外した）。
- SD からの読み込みを速くする（今 0.5〜0.7 秒。SD の SPI 20MHz）。
- Wi-Fi のつなぎ直しを速くする（前回のアクセスポイント・チャンネルを覚える）。
- 画面の文言（「ランチャー」「区画」）を OS 向けに直す。

## 10. ライブラリ（アプリに公開する範囲）と置き場の判断（2026-12-12）

- OS は **`os/library.txt` に書いた部品・記号だけ**をアプリに公開する（`tools/gen_keep.py`・`tools/gen_exports.py --only`）。OS が持っていても、書いていない物はアプリから呼べない。アプリはこのライブラリに揃えて作る。
- 前は「OS がリンクする全部」を公開していて、アプリが使わない部品（SPI スレーブ・RMT・タッチパッド・スリープなど）で内蔵 RAM を約 24KB 使っていた。一覧にしてから約 10KB（StopWatch: IRAM −13KB・bss −2KB、flash 4.19→3.94MB、公開 13,400→4,900 記号）。
- 足りない記号が出たら `tools/libcheck.py --board <機種> <app.elf.unstripped>` で置き場の推奨を見る。決まり:
  1. OS が既に持つ（費用 0）で 2 つ以上のアプリが使う → ライブラリ（`sym` を足す）。1 つだけで OS の内部の細部（lwip・netif など）なら公開せず、アプリをライブラリの道に揃える。
  2. 状態（.data/.bss）か IRAM・割り込みを持つ部品 → ライブラリだけ（アプリが写しを持つと二重になる・PSRAM のコードは割り込みで動かない）。内蔵 RAM が増えるので、2 つ以上のアプリが使うときだけ。1 つならアプリを直す。
  3. 状態を持たないコード → 2 つ以上のアプリが使い 16KB 以下ならライブラリ、それ以外はアプリの ELF（`app` の行）。事前ビルドは -fPIC でないので、コードはソースをアプリと一緒に翻訳する。データ（フォント）は `elfapp.py` が切り出す。
  4. 16KB を超えるデータ → 素材（SD・ストリーミング。フォントは VLW）か、2 つ以上のアプリが使うなら OS の flash（ライブラリ）。
- 内蔵 RAM を増やす足し方をしたら、ChaosHead の `bench` で速さと `internal` を確かめる。
- Companion は 0.6.0（2026-12-14）で自分の AP・サーバ・OTA を外し、OS のライブラリだけで動く（OS に足した部品なし）。ChaosWatch は 2026-12-14 に shim を正本へ揃えた。

## 11. 起動と処理の速さ

[perf-checklist.md](perf-checklist.md) の 22 章へ移した（軽量化の文書を 1 本にするため・2026-12-14）。
