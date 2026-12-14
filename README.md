# M5BootLoader

> **このランチャーで動くアプリ・ゲームを作るときは、まず [docs/app-guide.md](docs/app-guide.md) を読んでください**（両機種を同時に作る・素材の 3 つの道・入れ方・決まり）。**決まりは [AGENTS.md](AGENTS.md) だけに書いてある。** 2026-12-12 から機器は M5OS（[docs/os.md](docs/os.md)）で動く。

M5Stack 用の小さなランチャー（最小の BIOS）。フラッシュの factory 区画に常駐し、ota 区画に入れた複数のアプリを一覧から選んで起動・入れ替え・削除できます。アプリがリセットされるとランチャーへ戻ります（「1 回きりの起動」）。

## 対応機種

| 機種 | PlatformIO の env | ランチャーを書く場所 | 画面・操作 |
|---|---|---|---|
| M5Stack StopWatch | `stopwatch` | 0x20000 | タッチと 2 つのスイッチ |
| M5Stack CoreS3 | `cores3` | 0x10000 | タッチ（下の帯に 前・次・決定・戻る）・マイクロ SD |

## できること

- 一覧からアプリを選んで起動。直前に使ったアプリの自動起動（1.5 秒の画面で止められる）
- Wi-Fi 経由でアプリの目録を取り、入れる・更新する・削除する（sha256 を確かめる）。目録の取得先は「ControlDeck 互換の目録 API」（`/api/v1/companion/device/apps` など）
- CoreS3: マイクロ SD の `/apps/<id>/app.bin`（と `app.json`）から入れて起動。SD が正本で、面が足りなければ古いものから空ける（LRU）。SD へは USB シリアル（`tools/sdctl.py`）で書く（design.md 15 章）
- Wi-Fi・ControlDeck の住所・鍵は USB シリアルの `prov` で書く（ControlDeck の 設定 › コンパニオン機器 › USB でつないで登録が送る）。機器の上の設定ページ・Wi-Fi 転送・USB ストレージは 2026-12-06 に廃止（design.md 16 章）
- アプリの区画を中身の大きさに合わせて持つ（区画表をランチャーが書き換える）
- アプリ側は `shim/launcher_shim.h` を入れ、`setup()` の最初で `launcher::begin("<id>", VERSION)` を呼ぶだけ。リセットでランチャーへ戻れる

設計の詳細は [docs/design.md](docs/design.md)。**入れる・書く・直すときの決まりは [AGENTS.md](AGENTS.md)**。

## 入れ方（概要）

[Releases](../../releases) の bin を `esptool` で書きます。**書く前に機器の全体のバックアップを取ってください**（`esptool read_flash 0 0x1000000 backup.bin`）。

- StopWatch（初回）: `launcher-stopwatch-factory-16MB.bin` を 0x0 へ（区画表ごと。全体が消える）。更新は `launcher-stopwatch.bin` を 0x20000 へ。
- CoreS3: 区画表の作り直しとアプリの再配置が要ります。`tools/cores3_install.py` が手順（esptool の命令）を出します。更新は `launcher-cores3.bin` を 0x10000 へ。
- 各ファイルの sha256 は Release の `*.sha256`。
- `pio run -t upload` は使わないでください（boot_app0 が nvs の位置へ書かれ、設定が壊れます）。
- 出荷時へ戻すには、事前に取った全体のバックアップを `write_flash 0` で書き戻します。

## 開発

ビルドは [pioarduino](https://github.com/pioarduino/platform-espressif32)（platform 55.03.313 に固定）の PlatformIO core で行います。

```
pip install "https://github.com/pioarduino/platformio-core/archive/refs/tags/v6.2.0.post1.zip"
pio run -e stopwatch      # StopWatch
pio run -e cores3         # CoreS3
```

画面を host で描く（実機なし。全画面を PNG に。M5GFX は `pio run` で入った `.pio/libdeps` のものを使う）:

```
cmake -S tools/uishot -B build/uishot && cmake --build build/uishot -j
build/uishot/uishot /tmp/shots        # after_stopwatch_*.png・after_cores3_*.png
build/uishot/uishot --check           # 丸い画面の外に描いていないか・文言に font に無い字が無いか（ctest の uishot_check と同じ）
```

host の単体試験（区画表・画面配置・ホームのアイコン・SD の決まり・CoreS3 の配置の道具）:

```
pio pkg install -e stopwatch      # gen_esp32part.py を使う試験のため（GEN_ESP32PART で場所を指定してもよい）
cmake -S test -B build/test && cmake --build build/test && ctest --test-dir build/test --output-on-failure
```

### 取得できない環境でビルドする

ライブラリ（M5Unified 0.3.1・M5GFX 0.3.1・ArduinoJson 7.4.2）を取得できない環境では、手元だけの `local.ini` を置きます。`platformio.ini` が `extra_configs = local*.ini` で読み、`local.ini` は `.gitignore` 対象なのでコミットされません。別のプロジェクトの `.pio/libdeps` を借りる例:

```ini
[env:stopwatch-offline]
extends = env:stopwatch
lib_deps =
lib_extra_dirs = /path/to/other-project/.pio/libdeps/<env>   ; M5Unified・M5GFX・ArduinoJson が入っている所

[env:cores3-offline]
extends = env:cores3
lib_deps =
lib_extra_dirs = /path/to/other-project/.pio/libdeps/<env>
```

```
pio run -e stopwatch-offline
pio run -e cores3-offline
```

platform とツールチェーンは共有の `~/.platformio` に入っている必要があります（取得済みなら通信は不要）。

### CI

`.github/workflows/build.yml`: push（main）・PR で host の試験と 2 機種の `pio run`、bin がランチャーの区画（0x2C0000）に収まることの確認。タグ `v*` では Release に `launcher-stopwatch.bin`・`launcher-cores3.bin`・StopWatch の工場の像・sha256・書き込みの手順を載せます（タグは `platformio.ini` の `LAUNCHER_VERSION` と一致させる）。

## ライセンス

未定（公開後に追加します）。
