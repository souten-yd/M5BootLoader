# M5OS — 常駐の OS が、取ってきた ELF アプリを PSRAM で動かす（試作・2026-12-12）

依頼（利用者・2026-12-12）: 「インストールを基本にすると 16MB に基礎の部分が入る分（ランチャーを含めて 3 つほど）しか入らない。OS で起動し、その中でアプリを起動して OS に戻ってくる形にしたい。ChaosHead などを StopWatch でストリーミングしながら起動できるなら、その方法を取りたい」。

## 1. 結論（実機で確かめたこと）

**StopWatch で、ChaosHead を「インストールせずに」Wi-Fi から取ってそのまま動かせた。** ソースは変えていない（入口の 6 行を足しただけ）。

| 項目 | 今の形（フラッシュに入れる） | M5OS（ELF を PSRAM で実行） |
|---|---|---|
| ChaosHead の大きさ | 2.3MB（ライブラリ込みの像） | **656KB**（ゲームの部分だけ。画面・Wi-Fi・音などは OS のもの） |
| 起動まで | 目録から取って面へ書く（初回） | 取得 5.5 秒（Wi-Fi の接続込み）＋読み込み 99ms。**フラッシュに書かない** |
| 戦闘の速さ（`bench 20`・stage 100） | 17.9fps（描画 35.9ms） | 16.0fps（描画 40.4ms）。約 11% 遅い（3 章） |
| 素材 | Wi-Fi で少しずつ（今のまま） | 同じ（OS が起動の直前に `cdenv` を書くので、アプリは何も変えない） |
| 本数の上限 | 面の空き（13.1MB）で 3〜4 本 | **無い**（ELF は PSRAM に毎回読む。置き場は 4 章） |

小さな試しのアプリ（`apps/hello`）では、PSRAM の上のコードは計算でフラッシュ比 2% 遅いだけ（285ms 対 279ms）、描画は同じ（88.8fps）。2 回目の取得は 41ms・読み込み 2ms・戻った後のメモリの取り残しは 0。

## 2. 仕組み

```
電源 → ランチャー（今のまま。安全の土台）→ M5OS（今は 1 つのアプリとして入る）
M5OS: M5.begin・Wi-Fi・公開の記号の表（約 13,700）を持って待つ
  run <url> → ELF を PSRAM へ取る → elf_loader が再配置（OS の関数へ結ぶ）→ cdenv を書く → app_main(argc, argv)
  app_main が戻る → 後始末（esp_elf_deinit）→ OS の画面へ戻る
```

- **elf_loader**: Espressif の `elf_loader` 2.1.0（Apache-2.0）を `lib/elf_loader/` に写した（中身は変えていない。Kconfig は `library.json` の旗）。S3 は PSRAM のコードを命令のバスから読む（`LOAD_PSRAM`・`CACHE_OFFSET`）。
- **OS が公開する範囲**（`tools/gen_keep.py`）: M5Unified・M5GFX（フォントのデータと HDMI を除く）・Arduino の core とライブラリ（WiFi・HTTPClient・NetworkClientSecure・Preferences・SD・FS・SPI・Wire）・ESP-IDF の基本（FreeRTOS・heap・esp_timer・ringbuf・log・GPIO・I2S・LEDC・SPI・I2C・NVS）・libm・C の標準の関数の一部。OS が自分で使わない関数も、`-Wl,-u` でリンクに残す。
- **フォント**: OS はゴシックの 12・16・20・24 だけを持つ。ほかの大きさ・明朝・efont は、アプリが要る分だけ自分の ELF に切り出して持つ（`tools/elfapp.py` の FALLBACK。`ld -r --gc-sections`）。データだけなので重複しても害が無い。
- **記号の表**（`tools/gen_exports.py`）: 名前の FNV-1a 32 ビットと番地の組を、ハッシュの順に並べる（二分探索）。名前の文字列は持たない（約 360KB 減る）。ハッシュが重なればビルドを止める。表は 2 回目のリンクの `firmware.elf` から作り、3 回目で入れる（`tools/build_os.sh`）。
- **アプリの作り方**（`tools/elfapp.py`）: OS と同じ旗・同じヘッダ（`pio project metadata`）で翻訳し、`-fPIC -fvisibility=hidden -fno-exceptions -fno-rtti`、`-nostdlib -shared -e app_main` でリンクする。**OS が公開していない記号を使っていたら、ビルドで止める**（ハッシュの表は名前を持たないので、この照合が関門）。
- **環境**: OS は起動の直前に、ランチャーと同じ `cdenv`（`src/store.h` の `envstore::publish`）を、そのアプリの id で書く。ChaosHead の素材の取り寄せはこれで動いた（最初は書いておらず「NO MANIFEST ON SERVER」）。

### 2.1 アプリ側の約束（今の試作）
- 入口は `extern "C" int app_main(int argc, char **argv)`（`argv[1]` は機種）。戻れば OS へ戻る。
- `M5.begin()`・Wi-Fi は OS が済ませている（呼んでも動いた: ChaosHead は自分の `setup` で呼んでいる）。
- 例外・RTTI は使えない（Arduino の libstdc++ が no-rtti の版）。
- ELF の中の記号は隠す（`-fvisibility=hidden`）。OS と同じ名前の大域の記号は、OS の方に結ばれるため。

## 3. 遅さの内訳と直し方（次の段）

ChaosHead の `bench` の内訳（ネイティブ → ELF）: 描画 35.9 → 40.4ms（背景 3.5 → 6.1ms・部隊 30.7 → 32.1ms）、画面へ送る 11.5 → 13.2ms。
- **背景が遅いのは主にメモリ**: ELF 版では内蔵 RAM の空きが OS に食われ（起動時 291KB → 207KB。公開のために残した部品の静的な領域）、ChaosHead が内蔵 RAM の背景のキャッシュを取れていない（戦闘中の内蔵の空き: ネイティブ 12KB＝キャッシュを取った・ELF 135KB＝取れていない）。→ 公開の範囲から使わない部品の静的な領域を外す、OS の Wi-Fi・音の領域を PSRAM へ寄せる。
- **コードの取り出し**: PSRAM の上のコードは、フラッシュのコードとキャッシュを取り合う。重い関数は ELF の中でも IRAM に置けない（elf_loader の制約）。差が残るなら、描画の核を OS 側の公開の関数（フラッシュの上）へ移す。
- loop のスタックの余り: ELF 版 2.7KB（ネイティブ 3.6KB）。OS の loop の中で動くため。OS がアプリ用に大きなスタックのタスクを作って、その中で `app_main` を呼ぶ。

## 4. これからの段（案）

| 段 | 中身 | 決めること |
|---|---|---|
| A 試作（済） | OS・elf_loader・公開の表・アプリの作り方・StopWatch で hello と ChaosHead | — |
| B 速さとメモリ | 3 章の 3 つ。目標はネイティブの 95% 以上 | 内蔵 RAM の空き・fps |
| C OS を本体に | ランチャーと OS を 1 つにする（OS が待ち受け・一覧・Wi-Fi・更新を持つ）。アプリの領域の大半を ELF と素材の置き場（ファイルシステム）にする。今の「フラッシュに入れるアプリ」は小さな領域に残す（コンパニオンなど・移行の間） | 区画表の作り直し（全体のバックアップ・持ち主の許可） |
| D 取得の道 | ELF の置き場をキャッシュにする（2 回目からは Wi-Fi 不要）。GitHub の Release から直に取る（`releases/latest/download/manifest.json`・API の回数制限なし）。登録は ControlDeck。TLS は証明書を検証する | 署名（Ed25519）を入れる時期 |
| E アプリの移植 | ChaosHead・SplashBox・ChaosWatch などを ELF の env で作る（各リポジトリの CI で `*-stopwatch.elf`・`*-cores3.elf` を Release に添える） | OS の API の版（OS を更新したら作り直しが要る。版を名乗り、合わない ELF は起動しない） |
| F CoreS3 | 同じ OS を CoreS3（QSPI の PSRAM で遅め）で測る | fps |

## 5. 試し方（開発者向け）

```bash
tools/build_os.sh stopwatch                       # OS（3 回リンク）→ .pio/build/os_stopwatch/firmware.bin
python3 tools/elfapp.py --env os_stopwatch --out .pio/elfapp/hello-stopwatch.elf apps/hello/hello.cpp
# ChaosHead（ソースは別のリポジトリ）
python3 tools/elfapp.py --env os_stopwatch --out .pio/elfapp/chaoshead-stopwatch.elf \
  -D CHAOS_LAUNCHER=1 -D CHAOS_STOPWATCH=1 --flag=-std=gnu++17 --flag=-O2 -I <ChaosHead>/ChaosHead \
  apps/chaoshead/entry.cpp <ChaosHead>/ChaosHead/RuntimeApp.cpp
```
- 機器へは rules.md の「開発中の差し替え」で、既にある面を**丸ごと控えてから** OS を書き、otadata をその面へ一度だけ向けて起動する（OS が起動の最初に消すので残らない）。終わったら控えで戻し、`read_flash` で一致を確かめる。
- OS のシリアル: `seturl <url>`・`run [<url> [id]]`・`bench`・`sym <名前>`・`mem`・`back`。ELF は LAN の HTTP で配る（試作は http だけ）。

### 5.1 2026-12-12 の実機の記録（StopWatch）
- コンパニオンの面（ota_0）を控え（配信の像と sha256 一致）→ OS を書く → 試験 → 控えで戻して一致を確認・ChaosHead の面（ota_2）も同じ。台帳（`cdlaunch`）の名乗りは、コンパニオンを一度起動して元に戻した。
- NVS に `m5os`（`url`）の名前空間が残る（試験の URL。害は無い）。
