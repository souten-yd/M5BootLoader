# AGENTS.md（M5BootLoader）

このリポジトリを読む人と AI の担い手は、最初にこのファイルを読み、作業に合わせて下の文書を**必ず**読みます。

| 作業 | 必ず読む文書 |
|---|---|
| このランチャーで動くアプリ・ゲームを作る・直す | **[docs/app-guide.md](docs/app-guide.md)**（アプリの作り方。両機種を同時に作る・素材の 3 つの道・入れ方・決まり・ひな形） |
| 機器（StopWatch・CoreS3）へ書く | [docs/rules.md](docs/rules.md)（ランチャーを使う決まり） |
| 素材の取り寄せ・目録からの「その場で起動」 | [docs/streaming.md](docs/streaming.md) |
| ランチャー自身を直す | [docs/design.md](docs/design.md) |
| **M5OS**（ランチャーを置き換えた OS。ELF アプリを本体の FAT・SD から PSRAM で動かす）を直す・アプリを ELF にする・機器へ入れる | **[docs/os.md](docs/os.md)** |
| アプリ・ゲームが遅い・速くしたい（新しいアプリは作り始めにも） | **[docs/perf-checklist.md](docs/perf-checklist.md)**（高速化のチェックリスト。測り方・効いた手と効かなかった手の実測・調べた手の評価） |
| セーブを SD・ControlDeck・機器のあいだで同期する | [docs/savesync.md](docs/savesync.md) |

## 決まり（要点。詳しくは上の文書）

- **2026-12-12 から、機器はランチャーではなく M5OS で動かす**（利用者の決定。ランチャーと既存のアプリは消してよい）。OS は `src/` を `-DM5OS` で作る（env `os_stopwatch`・`os_cores3`・`tools/build_os.sh`）。アプリは ELF（`/apps/<id>/app.elf`＋`app.json`）。CoreS3 は SD が主・本体の FAT が副、StopWatch は本体の FAT。詳しくは docs/os.md。
- **M5OS の内蔵 RAM を増やさない**（docs/os.md 3 章）。アプリの画面のフレームバッファが内蔵 RAM に入るかで速さが 10% 以上変わる。4KB 以上の静的な配列は `PSBUF`、アプリは loop のタスクで動かす、公開の範囲に使わない部品を入れない。変えたら ChaosHead の `bench` で確かめる。
- **アプリのセーブは NVS（Preferences）に置く**。OS の入れ替えでも nvs は残る。フラッシュの面・SPIFFS に置くと消える。
- **OS がアプリに見せるのは `os/library.txt` のライブラリだけ**。アプリはこれに揃えて作る。足りない記号は `tools/libcheck.py` の推奨（ライブラリへ・アプリの ELF へ・素材へ・アプリを直す）で決め、内蔵 RAM を増やす足し方は 2 つ以上のアプリが要るときだけ（docs/os.md 10 章）。
- **新しいアプリ・ゲームは、作り始めに docs/perf-checklist.md の「A. 作り始めに決めること」を通す。遅いときは「B. 遅いときの順番」で測って詰まりを決める**（2026-12-12 利用者「チェックリストを記録して今後のアプリの早期解決に」）。
- **チェックリストと決まりそのものを磨く**（2026-12-14 利用者「ノウハウとしてチェックリストに整備し、次の開発で効率化できるよう今後もブラッシュアップする」「チェックリストやルールをブラッシュアップという意図」）。学んだら記録に足すだけでなく、A・B の項目と決まりを書き直す（一般に通じる学びは A・B へ上げる・間違いや足りない所は直す・重複や古い物は消す）。磨く機会は、試した手の結果が出たとき・変更を取り込むとき・Release のとき。記録の章は消さない。全文は perf-checklist.md の末尾「育て方」。
- **速さの変更は実機で測ってから入れる**（docs/os.md 11 章の表のように、前と後の数字を残す）。アプリは -O2・OS は -Os・SD は 40MHz・アプリの起動は deep sleep の再起動。NVS は小さい（CoreS3 20KB）ので、OS も Wi-Fi も余計に書かない。

- **アプリ・ゲームは StopWatch と CoreS3 の両方を同時並行で作る。** 1 つのソースから env で両機種を作り、機種の違いは `Board.h` の 1 か所に集める（2026-12-07 利用者の決定）。
- **素材を届ける 3 つの方法を、最初から用意する**: 本体（像に埋め込む基本の素材）・SD（CoreS3）・ストリーミング（ControlDeck／LAN から HTTP）。どれも使えないときは基本の素材で動き続ける（2026-12-07 利用者の決定）。
- **どの道を使うかは自動（利用者は設定しない）。** ランチャーが起動の直前に環境を NVS `cdenv`（`v`・`board`・`launcher`・`sd`・`net`・`id`・`abase`。鍵は写さない）へ書き、アプリは shim の `launcher::assets::begin(id, 表, 数)` と `launcher::assets::read(...)` を呼ぶだけ。道の順は SD → ストリーミング → 本体（`shim/launcher_plan.h`）。`cdenv` が無い（古いランチャー・単体）ときは、部品が自分で SD と `cdwifi`・`cdctl` を調べて同じ順に落ちる。詳しくは app-guide.md 4.2。
- **StopWatch の IMU は画面に対して 90 度ずれて付いている。** 傾きを使うアプリは `M5.begin()` の直後に `M5.Imu.setAxisOrder(axis_y_pos, axis_x_neg, axis_z_pos)` を StopWatch だけで呼ぶ（CoreS3 は要らない）。詳しくは app-guide.md 2.1（2026-12-07 利用者の指摘・実測）。
- **ホームのアイコン**は、何もしなくても出る（id から決まる色と名前の頭文字）。絵（32×32 の RGB565）や色を渡すなら、SD の `app.json`・目録の `icon`・`color`（app-guide.md 5.1）。
- **目録が `updating:true` を返したら待つ**（ControlDeck が GitHub から取り込み中）。`retry_after` を 2〜10 秒へ丸めて取り直し、最大 120 秒・タッチ／ボタンでやめる・通信の失敗で今の目録を出す。待つ間は経過の行だけ描き直す。判断は `src/catwait.h`（design.md 7.4）。
- ランチャーの画面の文言は `src/strings.h` の 1 か所。直したら `tools/uishot` で全画面を描いて確かめる（font に無い字は □ になる。`uishot --check` が見つける）。
- ランチャーの描く時間は、**実機の `perf`（USB シリアル）で測る**。host（`uishot --bench`）の時間は実機を表さない（2026-12-08 実測: host 28µs の画面が CoreS3 で 135ms）。原因は **PSRAM のスプライトへの書き込みが遅い**こと（320×240 の塗りつぶしだけで 37ms）。CoreS3 は内蔵 RAM の帯 1 本に帯ごとに描き、StopWatch は変わった所だけ描いて送る。CPU は描く間だけ 240MHz、止まっている間は 80MHz（design.md 18.6）。推測で直さず、`perf` の内訳を見てから直す。
- **ランチャー自身は Wi-Fi で更新できる**（メニュー › ランチャーのアップデート・design.md 19 章）。新しい像をアプリの領域の写しへ取り寄せ、写しから起動した新しいランチャーが factory を書く。途中で電源が切れても USB なしで続きを行う。判断は `src/selfupd.h`（host 試験 `test_selfupd` が全段の電源断を試す）。像にはランチャーの印 `CDLAUNCHER-SELF:1|<機種>|<版>|`（`main.cpp` の `kSelfMark`）を必ず残す。消すと Wi-Fi の更新で拒まれる。配信の口は ControlDeck の `GET /api/v1/companion/device/launcher?board=`（19.5）。
- **空きが細切れで入らないときは、アプリを先頭側へ詰め直す**（design.md 13.3）。判断は `src/compact.h`（`planCompact`・電源断の続きの `resume`・host 試験 `test_compact`）。詰め直しは LRU より先（何も消さない）・1 つずつ・記録 `cmv` を先に書く・otadata を消してから写す。自己更新の写しは余裕 0%（アプリの導入は 25%）。
- **StopWatch は Wi-Fi で少しずつ読み込む形、CoreS3 は SD カードに全データを取り込む形**（2026-12-08 利用者の決定）。CoreS3 は、目録からアプリをインストール・アップデートするとき（素材の目録 `data-index` があれば）続けて素材の全部を SD へ取り込む（確認の画面にプログラム + 素材の大きさと見込みの時間）。詳細の「素材を更新」と USB の `sdsync <id> [--dry]` は手で行う入口。起動のとき目録の rev が記録と違えば「更新してから起動／このまま起動」（Wi-Fi が無い・目録が取れないときは何も出さず起動）。StopWatch に SD の同期は入れない。判断は `src/sdsync.h`（host 試験 `test_sdsync`）・実行は `src/sdsyncrun.h`・設計は design.md 20 章。目録は全部を RAM に持たず 1 行ずつ検査・突き合わせる／一時名（`.part`）で書いて改名／**消すのはランチャーが置いたもの（前回の記録にあるもの）だけ**／`last=` のファイルは最後に置く／同期の間はアプリを起動させない。PC から機器へ書き込む Wi-Fi の口は作らない（rules.md）。
- **アプリの詳細は「起動 1 つ・アップデート 1 つ・常に最新だけ」**（2026-12-09 利用者の決定）。起動 = 手元の最新（本体と SD の写しの新しい方）で、通信せず・SD を書かずに起動。アップデート = 最新の版（目録・本体・SD）より古い物だけを新しくする（本体は目録か SD から、CoreS3 は SD の写しも本体の像で書き直す）。古い版へ戻す道（「SD から起動」「前の版で起動」）は作らない。判断は `src/updplan.h`（host 試験 `test_updplan`）・design.md 15 章。
- **予備の Wi-Fi**: NVS `cdwifi` の `ssid2`・`pass2`（ControlDeck が `prov` で登録・無ければ予備なし）。接続の順はランチャーも shim も `shim/launcher_wifi.h`（予備があるときだけスキャンし、見える方から。design.md 21 章）。shim を更新しないアプリは予備を使わない。
- **タッチの補正**（2026-12-09・0.5.3）: メニュー › タッチの補正で 5 点（StopWatch は中心＋半径 170 の上下左右・CoreS3 は中央＋四隅寄り 36px）を押して軸ごとの 1 次の補正を保存する。NVS `cdtouch`（`v`=1・`ax`・`bx`・`ay`・`by`）はランチャーだけが書く。計算は純粋な `src/touchcal.h`（host 試験 `test_touchcal`）・保存は `src/touchstore.h`・ランチャーの入力は `input_*.h` で補正をかける。アプリは `shim/launcher_touch.h` の `launcher::touchFix(x, y)` を座標を使う直前にかける（app-guide.md 2.2）。シリアル `touchcal` / `touchcal clear`。設計は design.md 22 章。
- アプリには `shim/` の `launcher_shim.h`（と素材を使うなら `launcher_assets.h` ほか 4 本）を入れる。自分の OTA を持たない。
- 機器へ書く前に、機器（MAC）・`fuser`・区画表を確かめる。`pio run -t upload` は使わない。nvs は動かさない。区画表を変える前に、全体のバックアップを取る。
- 決まりや作り方が変わったら、app-guide.md とこのファイルを同じ PR で直す（読む人がいつも最新を読めるように）。
- 結論・報告・PR 本文・Release ノートは日本語で書く。
