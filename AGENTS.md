# AGENTS.md（M5BootLoader・M5OS）

**このリポジトリの決まりは、このファイルだけに書く。** 人も AI の担い手も、作業の前にこのファイルを読めば、守ることが全部分かるようにする。ほかの文書（下の 9 章の地図）は仕様と記録で、決まりは書かない。決まりを足す・変えるときはこのファイルを直す（10 章）。

## 1. 今の形（2026-12-12〜）

- **機器は M5OS で動かす**（利用者の決定。ランチャーと古いアプリは消してよい）。OS は `src/` を `-DM5OS` で作る（env `os_stopwatch`・`os_cores3`、`tools/build_os.sh <機種>`）。ランチャーの画面と同じソース。
- **アプリは ELF**。置き場は `/apps/<id>/app.elf`・`app.json`・素材 `/apps/<id>/data/`。CoreS3 は SD が主・本体の FAT が副、StopWatch は本体の FAT（6.8MB）だけ。起動は置き場から PSRAM へ読み、sha256 を確かめて動かす。「戻る」は再起動で OS のホームへ。
- **機種**: StopWatch（丸い AMOLED 466×466・タッチと 2 つのキー・SD なし・PSRAM OPI 8MB）と CoreS3（320×240 の液晶・タッチ・マイクロ SD は画面と同じ SPI・PSRAM QSPI 8MB）。
- 区画（両機種で固定。`partitions/os_*.csv`）:

| 区画 | StopWatch | CoreS3 | 中身 |
|---|---|---|---|
| nvs | 0x9000 / 64KB | 0x9000 / 20KB | Wi-Fi・ControlDeck の登録・各アプリのセーブ。**動かさない・消さない** |
| otadata | 0x19000 | 0xE000 | 起動する OS の面 |
| ota_0 / ota_1 | 4.5MB ×2 | 4.5MB ×2 | OS（A/B。自己更新は空いている面へ） |
| ffat | 0x920000 / 6.8MB | 0x910000 / 6.9MB | アプリの置き場 |

## 2. 機器を触るとき

1. **書く前に確かめる 4 つ。**
   - **どの機器か**: MAC で見分ける（CoreS3 `44:1B:F6:E3:A1:A0`・StopWatch `B8:1F:3F:D1:D4:50`）。口は `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_<MAC>-if00` で指す。`ttyACM` の番号は変わるので、番号を書いた台本を使わない。
   - **誰も使っていないか**: `fuser <口>` が空。
   - **予告**: 同じ機器を使うほかの担い手（別のセッション）へ「いつ・どちらの機器・何を」を先に伝え、使い終わったらすぐ「空いた」と知らせる。相手が使っている間は触らない。2 つの作業が同じ口を開くと、開けない失敗や原因の分からない再起動が出る（2026-12-13 に起きた）。
   - **区画表**: 書く位置は `esptool read_flash 0x8000 0xc00 pt.bin` で今の表を読んで決める。記憶や設計書の配置を信じない。
2. **してはいけないこと**: `pio run -t upload`（区画表と nvs を壊す）。nvs を動かす・消す。区画表を持ち主の許可なく変える。広く `pkill -f "pio run"` する（自分の PID だけ止める）。PC から機器へ書き込む Wi-Fi の口を作る。
3. **区画表・OS を書く前に、全体（16MB）を控える。** OS は `tools/os_install.py --board <機種> --port <口> --mac <MAC> --backup <控え> [--keep-ffat] --yes` で入れる（MAC が違えば書かない・nvs は書かない）。
4. **アプリは `tools/sdctl.py --port <口> push-elf <id> <elf> --name … --version … [--stack 32768] [--flash]` で置く。** `push-app`（ランチャーの像）は M5OS では使わない。セーブの同期の設定は、指定が無ければ機器の上の今の設定を引き継ぐ（`--save-sync`・`--save-exclude k1,k2`・`--no-save-sync`）。
5. **USB シリアルの扱い。**
   - 口を開くと機器が起動し直すことがある。起動が静まる前（約 4 秒）に書くと口が詰まる。道具（`sdctl.py`・`seq.py`）は待ってから書く。
   - 開き直すと OS のホームへ戻る。`launch` と試しの命令は **1 つの台本で**送る: `tools/seq.py <口> "launch <id>" until:60:"<返事>":"<命令>" wait:10 "perf" …`（`until:` は起動の時間の揺れを吸収して送り直す）。
   - 詰まったら、読むだけの操作でリセットする: `esptool --port <口> --after hard_reset read_flash 0x8000 0x20 x.bin`。 `push-elf` の直後の `seq.py` が何も返さずに止まることがある（2026-12-14 に 2 回）。置く前と置いた後の両方で、このリセットを挟む（前でも口が黙っていて push-elf が「応答しない」で失敗した。#25）。
   - Claude の Bash は SIGTERM を止めるので、長い道具は `timeout -s KILL` で囲む。
6. **試しで変えた機器の設定（音を消す・画質など）は、試しの直後に戻す。** 試しの版を置いたら、終わったときに出している版へ戻して知らせる。
7. **困ったとき**: OS がおかしい・起動しない → 控えを `esptool write_flash 0 <控え>` で全部書く。OS だけ入れ直す → `os_install.py --keep-ffat`。アプリが起動しない → OS の `ver` の `last=` と reset の理由を見て、落ちた番地を `tools/elfaddr.py` で引く（5 章）。

## 3. アプリを作るとき

1. **StopWatch と CoreS3 を同時に作る。** 1 つのソースから env で両機種を作り、機種の違いは `Board.h` の 1 か所に集める。片方で仕上げてから移さない。
2. **ELF の約束**（作り方は `docs/os.md` 4 章）。
   - 入口は `apps/<id>/entry.cpp` の `extern "C" int app_main(int, char**)`（`setup()` と `loop()` を呼ぶ）。アプリのソースは変えずに、ネイティブと同じソースで動かす。
   - **使えない物**: 例外・RTTI・`thread_local`（1 つのタスクだけなら `-Dthread_local=` で static に）・`std::atomic`（コアの間の印は `volatile`＋`memw`、取り合いは `portENTER_CRITICAL`）・自分の OTA（`Update`）。
   - **OS が見せるのは `os/library.txt` のライブラリだけ。** 足りない記号はビルドで止まる。置き場は `tools/libcheck.py` の推奨で決める（5 章 2）。
   - **スタック**: 既定 16KB。足りなければ `app.json` の `stack`（`push-elf --stack`）。あふれると `Stack canary` で落ちる。
   - **静的な大きな配列（4KB 以上）を置かない。** ELF では PSRAM に載るが、本体の版では DRAM に入り、溢れてリンクできない（2026-12-13 に 96KB で起きた）。大きな置き場は初めて使うときに `heap_caps_malloc(…, MALLOC_CAP_SPIRAM)` で取り、取れなければ遅い道に落とす。FreeRTOS のタスクの管理の部分（`StaticTask_t`）は内蔵 RAM から取る。
3. **素材は 3 つの道を最初から用意する。** 本体（像に埋める基本の素材）・SD（CoreS3。全部を取り込む）・ストリーミング（ControlDeck から HTTP。StopWatch の主な道）。どれも無いときは基本の素材で止まらずに動く。
   - **道は自動で決まる**（利用者は設定しない）。OS が起動の直前に NVS `cdenv` を書き、アプリは shim の `launcher::assets::begin(id, 表, 数)`・`read(...)` を呼ぶだけ。順は SD → ストリーミング → 本体。
   - **StopWatch は Wi-Fi で少しずつ、CoreS3 は SD に全部**（2026-12-08 利用者）。CoreS3 の SD は、目録の素材の目録（`data-index`）から OS が差分で取り込む（`sdsync <id>`）。`.cdsync/` と `*.part` はアプリが触らない。
   - 機器が話す相手は ControlDeck（LAN）だけ。場面の前にまとめて取り、遊んでいる最中に通信を待たない。取った素材は大きさ・照合の値が合ったときだけ使う。
   - CoreS3 の SD は画面と同じ SPI。SD を触る前に画面の転送を終わらせ（`waitDMA`＋`endWrite`）、`SPI.end()` は呼ばない。SD のファイルは開いたまま持つ（shim の `SdSource::openCached`）。
   - **素材を裏のタスク（loop と別のタスク）で読むのは、shim の `launcher::assets::backgroundSafe()` が true のときだけ**。SD の道か、取った物を SD へ書き戻すとき（CoreS3）は false で、loop の中で区切りながら読む。裏のタスクが SD を読むと、画面の送りを終える処理が loop の SPI の錠を返して FreeRTOS の assert で落ちる（2026-12-13 ChaosDiving 0.9.21〜0.9.22 の CoreS3 で、区の境目で再起動した）。
4. **shim を入れる**（`shim/` の `launcher_shim.h`・`launcher_assets.h` と、それが読む `launcher_env.h`・`launcher_chain.h`・`launcher_plan.h`・`launcher_wifi.h`、タッチの補正を使うなら `launcher_touch.h`、設定を開く物理ボタンは `launcher_keys.h`）。 **shim の正本はこのリポジトリの `shim/`。アプリへは毎回まるごと写し、アプリの側で直さない**（直すときは正本を直してから写す。ELF のビルド `build_apps.sh` はアプリの `shim/` を使うので、写し忘れると正本の直しが効かない。2026-12-14 に ChaosDiving の写しが古く、予備の Wi-Fi が入っていなかった）。`setup()` の最初で `launcher::begin("<id>", 版)`、戻る操作は `launcher::back()`（音を鳴らすアプリは前に音を止める）。座標を使う直前に `launcher::touchFix(x, y)`。
5. **セーブは NVS（Preferences）の名前空間＝id に置く。** OS の入れ替えでも残る。フラッシュの面・SPIFFS には置かない。
   - **機器のあいだの同期は OS がする**（ホームが出て 2.5 秒後に 1 回。自動起動・USB の `launch` ではホームを通らないので走らない。自動起動の前の同期は入れない＝2026-12-14 利用者）。同期するアプリは `app.json` に `"save": {"sync": true, "exclude": [機器ごとの鍵]}`。音量・画質・タッチの補正など機器ごとに違ってよい鍵は必ず `exclude` に入れる。
   - 初めて同期を入れるときは、両方の機器のセーブを比べ、進んでいる方を先に送る（手元に中身があると、それが最新になる）。送る前に両方を `save export <id>` で PC に控える。
6. **id** は小文字・数字・`-`・`_` で 12 文字まで。版は `x.y.z`。Wi-Fi・ControlDeck の住所・鍵（NVS `cdwifi`・`cdctl`）は読むだけにし、書き換えない・ログに出さない。
7. **StopWatch の IMU は画面に対して 90 度ずれている。** 傾きを使うアプリは `M5.begin()` の直後に StopWatch だけ `M5.Imu.setAxisOrder(axis_y_pos, axis_x_neg, axis_z_pos)`。
8. **ホームのアイコン**は何もしなくても出る（id の色と頭文字）。絵は `app.json` の `icon`（32×32・RGB565・LE・base64）と `color`。四隅には大事なものを置かない（状態の印が重なる）。
9. **画質を選べるようにする**（2026-12-14 利用者「ゲームのように画質を選べるとよい」）。重い層はプリセット（高・中・軽）＋カスタム（項目ごと）で切れる形に作り、設定は機器ごとの NVS に置いて同期から外す。見た目が変わる変更は、PC で比べる絵を作って利用者に選んでもらってから入れる。
10. **設定の画面を必ず持ち、物理ボタンで開けるようにする**（2026-12-14 利用者）。CoreS3 は電源ボタンの短押し、StopWatch は 2 つのキーの同時の長押し（0.8 秒）。判定は shim の `launcher::settingsKey()`（`launcher_keys.h`）を `launcher::update()`（`M5.update()` の代わり。11 の仮想のボタンを入れる）の後に毎ループ 1 回呼ぶだけにし、アプリごとに作らない。設定には少なくとも音と画質（9）を置く。
    - 2 つのキーを同時に押している間（`launcher::settingsKeysHeld()`）は、単独のキーの操作を動かさない（単独のキーは離したときに動かすと、長押しの途中の押し始めで画面が動かない）。
    - **遊びの最中（潜水・対戦など）は、遊びを一時停止して開き、閉じたら続きから動かす**（2026-12-14 利用者は潜水中にも開ける前提で使っている）。止めている間は時間・空気などを進めない。音はその場で効かせ、作り直しの要る設定（画質など）は「次の〜から」と画面に出して遊びの中では替えない。遊びの素材を手放している場面では、設定の画面が使う素材を開くときに読む（小さく保つ）。
    - 遊びの中で音を替えるときは、スピーカーを止める命令（`M5.Speaker.stop()`）を呼ばない。音を流す仕組みごと止まり、再開後に音が途切れてコマが遅くなった（2026-12-13）。音量だけ替える。
    - StopWatch で 2 つのキーが同時に押されたら、遊びのキーの操作（長押しで始まる物も）を取り消し、両方を離すまで遊びへ渡さない（B の長押しの「帰る」が長押しの途中で始まっていた。2026-12-13）。
    - CoreS3 の電源の短押しは、ほかに使わない。OS のホームと OS の画面は短押しに何も割り当てない（アプリの設定のために空けておく）。AXP2101 の既定では、短押しは知らせ（IRQ）だけで、画面を消す・眠る・電源を切るは起きない。電源断は長押し（約 6 秒）のまま。M5Unified は `pmic_button`（既定で有効）のとき、短押しを `BtnPWR` のクリックとして渡す。
    - StopWatch の潜水などの遊びの操作（キーを押した瞬間に動く物）は、離したときの形に変えない。遊びの画面でも 2 キーの長押しは見て、一時停止して開く（上の 2 つの取り消しと組にする）。
11. **試しの命令を最初から持つ**: USB シリアルで場面へ飛ぶ・測る・戻る（例 ChaosDiving の `t dive`・`t end`・`t back`・`perf`・`t prof`・`t heapmap`）。実機の試験はこれで回す。
    - **物理ボタンとタップも USB から押せるようにする**（2026-12-14 利用者）。shim の `launcher::update()` を `M5.update()` の代わりに呼び、`launcher::vkeyPress(1=A|2=B|4=PWR, ms)`・`launcher::vtap(x, y)` を命令から呼ぶ（例 `t key a|b|ab|pwr [ms]`・`t tap x y`）。タッチを読む所は `launcher::vtapTake` を先に見る。本物の押しと同じ道を通るので、ボタンの不具合を利用者に触ってもらわずに再現できる。
    - **押した後の画面を確かめる命令も持つ**: 今の画面の id と開いている物を返す `t ui`、いま送ってある面を PC へ送る `t shot`（`tools/shot2png.py <記録> <png>` で絵にする）。状態だけ開いて描かれていない、という型を捕まえる。半分の細かさの面から送るときに合わせて作る画面（StopWatch の潜水）は、写しに古い絵が残って見えることがある。

## 4. 軽量化（速さとメモリ）

- **軽量化のことは [docs/perf-checklist.md](docs/perf-checklist.md) の 1 本に全部ある**（チェックリスト・決まり・試した手・記録・育て方）。アプリの作り始め、遅いとき、OS を直すときに読む。速さの話をほかの文書に書かない（2026-12-14 利用者「軽量化は一本のドキュメントとして統合して」）。

## 5. OS を直すとき

1. **内蔵 RAM・ライブラリ・ビルドの旗・NVS は、アプリの速さに効く。** 直す前に perf-checklist の「E. OS を直すとき」を通す。
2. **ライブラリ（`os/library.txt`）に足すのは、2 つ以上のアプリが使うときだけ**（状態・IRAM を持つ部品は内蔵 RAM が増える）。1 つのアプリだけならアプリの ELF へ入れるか、アプリを直す。16KB を超えるデータは素材へ。
3. **画面の文言は `src/strings.h` の 1 か所。** 直したら `tools/uishot --check` で全画面を描いて確かめる（font に無い字は □）。
4. **OS の像には印 `M5OS-SELF:1|<機種>|` を残す**（消すと自己更新と `os_install.py` が拒む）。
5. **目録の取り込み待ち**（`updating:true`）は `retry_after` を 2〜10 秒に丸めて最大 120 秒待ち、操作でやめられる（`src/catwait.h`）。予備の Wi-Fi（`cdwifi` の `ssid2`・`pass2`）の順は `shim/launcher_wifi.h`。タッチの補正（NVS `cdtouch`）を書くのは OS だけ。
6. 落ちたとき: OS は実行の直前に `[os] elf entry=0x…` を出す。アプリの番地は `tools/elfaddr.py <app.elf.unstripped> <entry> "<Backtrace>"`、OS の番地は `addr2line -e .pio/build/os_<機種>/firmware.elf`。

## 6. ビルドの環境

- pioarduino の platform 55.03.313（arduino-esp32 3.3.13）に固定する。別の版を使うプロジェクトは `platformio.ini` に `core_dir = ~/.platformio-<名前>` を書いて置き場を分ける（分けないと共有の framework を上書きする。2026-12-06 に起きた）。

## 7. 変更を取り込むとき・Release

1. **担当と取り込む側を分ける。** 担当はブランチで作り、取り込む側が差分を読み、次を全部通してから入れる。チーム内のレビューの合格だけでは入れない。
   - **本体の版（`pio run -e cores3-launcher`・`stopwatch-launcher`）と ELF（`tools/build_apps.sh <id> <src> cores3|stopwatch <出力先>`）の両方のビルド**（片方だけでは溢れに気づけない）。
   - アプリの試験（ctest など）と ASan。2 つのコアにまたがる変更は TSan。
   - 絵を変えない変更は、PC の描画と前の版のバイト一致。
   - 両機種の実機で、起動 → 遊ぶ → 場面の往復（例: 潜水 → 港を数回）→ 戻る。
2. **形式を変えた素材は、本体と一緒に配る**（古い本体が読めない束を先に配らない）。
3. **`build_apps.sh` の出力先は必ず自分の場所を渡す**（既定の `.pio/elfapp` はほかの担い手と共有）。
4. 実機の目でしか分からない物（ちらつき・横の筋）は、利用者に見てもらう項目として報告に書く。
5. 結論・報告・PR 本文・Release ノートは日本語で書く。

## 8. ControlDeck との口

- 目録 `GET /api/v1/companion/device/apps`（各アプリの `elf: {url, sha256, size}`・`icon`・`color`）、素材 `…/apps/<id>/data-index`・`data/<path>`、OS の配信 `…/device/launcher?board=<機種>&kind=m5os`、セーブ `…/device/saves`。鍵は ControlDeck の住所へだけ送る。
- 機器の登録は USB の `prov {"ssid","pass","url","key","name"}`（ControlDeck の「USB でつないで登録」が送る）。返事にパスワードと鍵を含めない。

## 9. 文書の地図（仕様と記録。決まりはここに書かない）

| 文書 | 中身 |
|---|---|
| [docs/os.md](docs/os.md) | M5OS の仕組み（区画・置き場・起動の流れ・公開の記号・フォント）、ELF の作り方・入れ方、USB の命令 |
| [docs/app-guide.md](docs/app-guide.md) | アプリのひな形（`platformio.ini`・`Board.h`・`setup()`）、機種の違いの表、素材の道の仕組み、アイコンの作り方 |
| [docs/perf-checklist.md](docs/perf-checklist.md) | **軽量化の全部**（チェックリスト A〜E・速さの決まり・試した手・測った記録・育て方）。速さの話はここだけ |
| [docs/savesync.md](docs/savesync.md) | セーブの同期の仕組み（束の形・ControlDeck の口・判断の表）と実機の記録 |
| [docs/streaming.md](docs/streaming.md) | 目録からの起動と素材の取り寄せの設計と調べたこと |
| [docs/design.md](docs/design.md) | ランチャー時代の設計（OS が引き継いだ画面・SD の同期・自己更新・タッチの補正の仕様を含む）と記録 |

## 10. 決まりの磨き方

利用者の指示（2026-12-12・2026-12-14）: 「チェックリストを記録して今後のアプリの早期解決に」「ノウハウとしてチェックリストに整備し、次の開発で効率化できるよう今後もブラッシュアップする」「チェックリストやルールをブラッシュアップという意図」「決まりは再度整理し、複数を参照しなくても済むように統廃合する」。

- **決まりはこのファイルだけに置く。** ほかの文書に決まりを見つけたら、ここへ移して元から消す（元には仕組みと記録だけを残す）。
- **学んだら、その場でこのファイルを書き直す**（軽量化は perf-checklist の育て方に従う）。 下に足すだけで終わらせない。別の作業でも通じる学びは決まりに上げ、間違い・不足は直し、重複・古い物（今の形に合わない物）は消す。短く、作業の順に並べる。守りにくい・役に立たなかった決まりは書き直す。
- **磨く機会**: 試した手の結果が出たとき、変更を取り込むとき（この決まりで防げたはずの手戻りがあれば足す）、Release のとき（全体を通して読み、次の作業で最初に役立つ形に組み直す）。
- **各文書の記録の節は消さない。** 評価が覆ったら「訂正」と書く。
