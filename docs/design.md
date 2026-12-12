# M5Stack 用ランチャー（最小の BIOS）の設計

> **決まりは [AGENTS.md](../AGENTS.md) だけに書く**（2026-12-14 に統合）。この文書は仕組み・手順の詳細と記録で、決まりは書かない。

> このリポジトリ（M5BootLoader）へ移した設計メモ。経緯の記述は元の文面のまま残し、家の中の場所・個人の発言は取り除いた。ビルドは `pio run -e stopwatch` / `-e cores3`（旧 env 名 `launcher` / `launcher-cores3`）。

状態: 2026-12-05 第 2 版。**第 1 版の設計に加え、ランチャー本体を実装した（ビルドと 16MB の 1 枚の画像の検査まで）。** 決定（2026-12-05）は 12 章に反映済み。**時計への書き込み・USB を開く作業・ライブラリの取得は一切していない**（実機で未確認の事項は 11 章に列挙）。
依頼（2026-12-05）: 時計の「最小 BIOS」のように、ネットワーク接続と USB 書き換えの基盤を先に用意し、その上にコンパニオンのアプリや別のアプリを入れ替えられるようにしたい。

## 1. 結論

- **できる。** ESP32-S3 の標準の仕組み（factory 区画のランチャー＋ ota 区画のアプリ＋ otadata）だけで足りる。ブートローダーの改造は要らない。
- **推す案: 最小のランチャーを自作する（M5Unified ベース・約 1.3MB・試作はビルド済み）。** 既存の bmorcelli/Launcher（MIT）を fork する案は採らない（理由は 2 章）。
- 戻る操作の肝は **「1 回きりの起動」**: アプリは起動の最初に otadata を消し、以後のリセット・クラッシュ・電源の入れ直しは**必ずランチャーへ戻る**。電源キーの 1 クリック（公式の説明ではリセット）で戻れるので、アプリに新しい操作を足さなくてよい。
- USB の ROM 書き込みはランチャーがどうなっても常に使えるので、最悪でも「USB で全部書き直す」で戻せる。出荷時の写し（事前に取っておく全体のバックアップ）を書き戻せば区画表ごと戻るので、そのまま有効。

## 2. 既存のランチャーとの比較（再発明しないための確認）

| 候補 | 対応・ライセンス | アプリの入れ方 | 戻る方法・区画 | StopWatch へ足す手間 | 判定 |
|---|---|---|---|---|---|
| **bmorcelli/Launcher**（M5Launcher） | MIT。2.4k star・更新は 2026-12-03・79 機種 / 9 社。**StopWatch は一覧に無い**（M5 の一覧は Cardputer・StickC・Core2・CoreS3・Tab5・PaperS3・StickS3・DinMeter ほか）。Waveshare の AMOLED 時計（CO5300）は既にある | SD カード・LauncherHub のカタログ（作者の運営する外部サービス）・直 URL（お気に入り）・WebUI・シリアル | 起動の最初にランチャーの画面→何も押さなければアプリ。区画表を**動的に書き換える**（アプリの大きさに合わせて作成・縮小・削除）。ビルドは作者の**自前ビルドの Arduino ライブラリ**（`launcher_keyboot_esp32-arduino-libs`＝名前からブートローダーの手当てと推測。**中身は未確認**）を取得して使う | 板ごとに `platformio.ini`＋`interface.cpp`。だが画面は Arduino_GFX 系の自前ドライバ（M5GFX ではない）。StopWatch は **M5IOE1 で表示の電源を入れ、M5PM1 で電源を管理**する必要があり、M5Unified の初期化が事実上必須。ドライバ・電源・タッチの 3 点を新規に書く。SD が前提の機能が多く、時計には SD が無い | **採らない**（下の理由） |
| Bruce（pr3y/Bruce） | AGPL-3.0。ランチャーではなく**ランチャーに入れる側のアプリ**。StopWatch の port は別の個人リポジトリにある（ライセンス表示なし） | — | — | — | 対象外（上物の候補ではあるが今回は不要） |
| stopwatch-hub（wujin941005） | 一部 FNCL（非商用） | 1 つのイメージに複数アプリを同梱（M5 公式のデモの上） | 入れ替えではなく同梱 | — | 目的（別々に更新・入れ替え）に合わない |
| M5Burner / Easyloader（M5Stack 公式） | 配布物。PC で全体を書く | PC から USB。時計の上では動かない | 全体を上書き（ランチャーが消える旨の注意書きが M5Burner の一覧にある） | — | ランチャーの代わりにならない。ただし「USB での書き換え」の手段として併用 |
| **自作の最小** | こちらのコード（ControlDeck と同じ扱い） | ControlDeck の目録（LAN）・USB（esptool の merge 画像） | factory＋ ota×4。区画表は固定。アプリは otadata を消して「1 回きりの起動」 | 既存の 2 アプリが使っている **M5Unified 0.3.1 がそのまま使える**（画面・タッチ・ボタン・電源）。試作はビルド済み | **推す** |

採らない理由（Launcher の fork）:

1. **画面・電源の層が合わない。** StopWatch は M5Unified/M5GFX が持つ専用の初期化（M5IOE1・M5PM1・CO5300 の QSPI・タッチ 2 種）に依存する（ChaosWatch の HARDWARE 文書で確認済み）。Launcher はそれを使わない設計で、足す作業は「ほぼ新規の移植」になる。fork すると、更新（79 機種の変更）に追従する負担だけが残る。
2. **前提が違う。** SD カード・LauncherHub・動的な区画表の書き換えが中心。ControlDeck には自前の目録と配布があり（下の 7 章）、時計に SD は無い。使わない機能が大半で、区画表の書き換えは最小 BIOS の「壊れにくさ」と逆向き。
3. **取得物の信頼。** ビルドに第三者の事前ビルド済み Arduino ライブラリ（ブートローダー込みと推測）が要る。こちらはコンパニオンと同じ pioarduino 公式の版で固定したい。
4. **得るもの（何十機種の対応・SD の管理）は要らない。** 必要なのは「一覧→入れる→起動→戻る→Wi-Fi の共有」で、試作 1 本が約 250 行で通った。

Launcher から**借りる考え方**: 区画の読み取り（アプリの有無の確認）・インストール前の画像検査・「アプリの版を台帳で持つ」。コードは持ち込まない（MIT なので出典を書けば可能だが、依存が増える）。出典の URL は 12 章。

## 3. ESP32-S3 の仕組み（公式の決まり）

- 起動は ROM → 2 段目ブートローダー（0x0）→ 区画表（0x8000）→ **otadata（2 区画）を読んで起動する app を決める**。otadata が空（どちらも無効）なら **factory** を起動する（factory が無ければ ota_0）。
- アプリから起動先を決めるのは `esp_ota_set_boot_partition(部分)`（otadata に書く）。次の再起動で有効。
- 戻す: otadata を消す（`esp_partition_erase_range`）と、次の起動は factory。**これが「アプリから戻る」の本体**。
- ロールバック（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`）は otadata の「確認待ち」の印で動く。今のコンパニオンは 60 秒で確定する形で使っている。ランチャー入りでは otadata を毎回消すので、**確認はランチャー側の台帳（NVS の `cdlaunch`）で行う**（5 章）。
- **ROM の USB 書き込みは常に使える**（ブートローダー・ランチャー・アプリのどれが壊れても）。StopWatch では「電源ボタンを緑の LED が点滅するまで押し続けて離す」で書き込みモード（公式の説明）。時計は USB 経由で esptool が自動で書き込みモードへ入れた実績がある（2026-12-05 の写し取り）。
- 区画表を変えるときは、Arduino の `pio run -t upload` を使わない。PlatformIO は `boot_app0.bin` を 0xe000 へ書く（今回の試作のビルドで確認: 全体の画像が 0xe000 に boot_app0、0x200000 に firmware を置く表になった）。新しい配置では 0xe000 が nvs の中なので**壊れる**。書き込みはこのリポジトリの `tools/make-factory-image.sh` の 1 枚の画像か、`esptool write_flash` を明示のオフセットで。
- 出典: ESP-IDF の OTA・パーティション表・ブートローダーの説明（12 章）。M5Stack 自身が公式の PlatformIO の中に `m5stack_partitions_16MB_factory_4_apps.csv`（factory＋ ota×4）を同梱している（ota 3MB ×4 ＋ factory ＋ spiffs）＝この形は実績がある。

## 4. 区画表（16MB・試作 `partitions/launcher_16MB.csv`）

| 名前 | 種類 | 場所 | 大きさ | 根拠 |
|---|---|---|---|---|
| nvs | data | 0x009000 | 64KB | 今は 20KB。Wi-Fi・鍵（共通）＋アプリごとの設定＋ランチャーの台帳。移行では今の 20KB をそのまま写せる（4 章末） |
| otadata | data | 0x019000 | 8KB | 起動先。空なら factory |
| launcher | app/factory | 0x020000 | 2.75MB | 実測 2.41MB（M5Unified・Wi-Fi・HTTP/TLS・ポータル・画面込み＝**第 1 版の見積り 1.7MB は誤り**。Wi-Fi と TLS で +1.1MB）。余裕 0.34MB。足りなくなったら storage を削って広げる |
| ota_0〜ota_2 | app | 0x2E0000 / 0x6E0000 / 0xAE0000（4MB ずつ） | 12MB | **コンパニオン 0.5.0（相棒レイン入り）は 3,444,464 B で 3MB に入らず、絵が増える見込みのため 4MB × 3 面にした**（余裕 約 20%）。ChaosWatch は 758,144 B。**3 面 ＝ 2 つのアプリ ＋ 更新用の空き 1 面** |
| storage | data/spiffs | 0xEE0000 | 1.06MB | 予備（今の 2 アプリはどちらも SPIFFS を使わない）。ランチャーを広げる必要が出たらここから削る |
| coredump | data | 0xFF0000 | 64KB | 今と同じ場所（コンパニオンの診断が使う） |

- 4MB 超のアプリは入らない（コンパニオンは 0.5.0 で 3.44MB）。M5 の出荷時のアプリは 4.4MB あり**入らない**（区画に入れるのではなく、写し取りから USB で戻す）。
- 3 面の回し方: ランチャーが「どの面に誰がいるか」を NVS `cdlaunch` の `s0`〜`s2`（`id|版`）で持つ。更新は**空いた面へ書き、sha256 が合ったら台帳（`sN` と起動する面 `A_<id>`）を新しい面へ切り替え**、古い面は「前の版」として残る（次の更新・別のアプリの更新で空きとして使われる）。したがって**「前の版で起動」は古い面が残っている間だけ**。`chooseTarget` の順: 空き面 → 同じアプリの控えの面 → 別のアプリの控えの面（起動する面は壊さない）。3 つ目のアプリは入らない（空きが無くなるため）。
- 移行で NVS の中身を残す: 今の時計の 0x9000〜0xE000（20KB）を読み出して、新しい画像の 0x9000 へそのまま写す（残りは 0xFF＝空のページ。NVS の形式は同じ）。時計から読むのは USB が要るので、移行の当日に行う。

## 5. 起動と戻る

```
電源 ─► ブートローダー ─► otadata が空 ─► launcher（factory）
                                         ├ 一覧から選ぶ ─► 台帳に「試行 n」を書く ─► esp_ota_set_boot_partition(ota_x) ─► 再起動
アプリ（ota_x）の setup() の最初: launcher::begin("id","版") ─► otadata を消す ─► 以後どう終わってもランチャーへ
アプリが 30 秒動いた: launcher::confirm() ─► 台帳の ok = 試行 n
```

- **戻る操作は新しく要らない**: 電源キーの 1 クリック（公式: 電源オン / リセット）・電池切れ・クラッシュ・ウォッチドッグ・OTA 後の再起動、すべて「ランチャーへ」。アプリの中から戻る場合は `launcher::back()`（otadata を消して再起動）。
- **自動起動（決定 2026-12-05）**: 電源を入れたとき（リセットの後）は**最後に使ったアプリを自動で起動**する。起動の最初の **1.5 秒の画面**（「○○を起動します」と進み具合）で、**タッチ・A・B のどれか**を押すとランチャーに留まる。留まる条件（自動起動しない）:
  1. 入っているアプリが無い・最後に起動した面が空（`last` が無効）。
  2. **前の起動が確認されていない**（台帳の `try` ≠ `ok`＝アプリが 30 秒動く前に落ちた・電源を切った）。「前の起動は確認できませんでした」と出し、その面のアプリの詳細で「前の版で起動」を使える。
  3. リセット理由が panic・各種ウォッチドッグ・brownout（アプリが異常終了して戻ってきた）。理由を待ち受けに出す。
  4. アプリが `launcher::back()` で自分から戻った（台帳の `stay` の印。読んだら消す。**自動起動のループを防ぐ**）。`back(true)` は更新の頼み（`req`）も付け、戻ってすぐ目録を取って一覧を出す。
  5. メニューの「自動起動: 切」。
  アプリが 30 秒動くまでに電源キーでリセットを繰り返すと 2 に当たってランチャーに留まる（想定の動き）。
- 台帳による巻き戻し: `try`（試行の回数）と `ok`（アプリが確認した回数）が違う状態でランチャーが起動したら「前の起動は確認できませんでした」と出し、同じアプリのもう 1 つの面があれば詳細に「前の版で起動」を出す（自動では起動しない）。起動する面（`A_<id>`）は、入れて成功したとき・選んで起動したとき（前の版で起動を含む）に変わる。入れて成功したら台帳を新しい面へ切り替え、「今すぐ起動／あとで」を聞く（otadata は触らない）。
- アプリが `begin()` を呼ぶ前にクラッシュすると otadata が残り、再起動で同じアプリが起動し続ける。窓は ブートローダー〜setup() の間だけ。ブートローダーの標準のロールバック（確認待ちの印）を併用して、確認が無ければ前の起動先へ戻る形で二重にする（`launcher::begin()` の前に確認待ちの印は付いている）。**最悪は USB（ROM）**。
- ボタンの長押しで戻る案は採らない（ChaosWatch は黄＋青で設定を使っているなど、アプリの操作と競合する）。電源キーのリセットで足りる。電源キーのリセットの挙動は**実機で未確認**（11 章）。

## 6. ランチャーの機能

| 機能 | 内容 | 試作 |
|---|---|---|
| アプリの一覧 | 3 面を読む（先頭 0xE9 とアプリ記述の検査）→ 台帳の名前・版と、目録（ControlDeck）を突き合わせて **入っている（緑）／更新あり（橙）／未導入（灰）／ランチャーの更新が必要（赤）** を出す。4 件ずつのページ（A ボタンでページ送り）。タッチで詳細へ | 実装済み |
| 詳細 | 起動／アップデート（古い物だけ新しく・15 章）／（CoreS3）素材を更新／削除（2 回押し）。電池が条件に満たないときの理由を出す | 実装済み |
| 起動 | 自動起動・選んで起動・前の版で起動（5 章）。試行を台帳へ書く → `esp_ota_set_boot_partition` → 再起動 | 実装済み |
| Wi-Fi の設定・組み付け | **2026-12-06 から USB シリアルの `prov` だけ**（ControlDeck の設定 › コンパニオン機器 › USB でつないで登録が送る。16 章）。機器の上の設定ページ（アクセスポイント `ControlDeck-XXXX`）は廃止し、メニュー › 「設定（Wi-Fi・ControlDeck）」は今の Wi-Fi 名・住所・組み付けの有無を読むだけで出す。NVS `cdwifi`（`ssid`・`pass`。予備は `ssid2`・`pass2`・無ければ空＝予備なし・21 章）・`cdctl`（`url`・`key`・`name`・`tz`）へ保存。**既存の `cdcomp`（0.4.x）に Wi-Fi・住所・鍵があれば最初の起動で読んで取り込む**。移行の間は `cdcomp` にも写しを書く（0.4.x のコンパニオンが読めるように） | 実装済み |
| 目録と入れる | `GET /companion/device/apps`（7.4）。形は `{apps:[{id,name,version,size,sha256,min_launcher,url}]}`（欠けた項目のものは捨てる・最大 8 件）。入れる先は `chooseTarget`（空き面 → 同じアプリの控えの面 → 2 面持つ別のアプリの控えの面。**起動する面は壊さない**）。書き込みは `esp_ota_begin(区画)`（Arduino の `Update` は「次の面」を選べないので使わない）。書きながら sha256・大きさ・Content-Length を照合し、合ったときだけ台帳 `sN` を更新。**失敗・不一致は先頭の 4KB を消して画像を無効にし、台帳の面も空にする**（途中の画像を起動しない）。進み具合を 2% ごとに描く。**電池は充電中か 50% 以上**。`min_launcher` が今の版より新しければ拒否 | 実装済み |
| 待ち受け（時刻） | 6.1 の案 B（決定済み）: HH:MM・日付（曜日つき）・電池・充電中。RTC（RX8130）を読み、**SNTP（ntp.nict.jp・pool.ntp.org）で 1 日 1 回まで**合わせる（失敗したら ControlDeck の `/device/status` の `now`）。時差は `/device/status` の `utc_offset_min`（`cdctl` の `tz`）。留まって起動したときだけ（自動起動で出るときは何もしない）、Wi-Fi は合わせたらすぐ切る。12 秒で暗く・45 秒で消灯。復帰の入力は操作に使わない | 実装済み |
| 診断 | 画面（版・heap・psram・電池・リセット理由・try/ok・各面）・USB のシリアル・**ControlDeck へ（`POST /device/diag`、`kind=launcher`）**。ControlDeck は入れ子 1 段・文字列のみを残すため、面は `"id|版"` の文字列の配列（`slots`）で送り、`ota` 欄に人が読める 1 行（各面の版・直近の入れた結果）を入れる。送るのは目録を取った同じ接続のついで・入れた後・メニューの「診断 › 送る」。**ControlDeck の `diag._KEYS` に `kind`・`slots`・`ledger` を足す必要がある**（足すまでは `ota` 欄だけが残る） | 実装済み（ControlDeck 側は別 PR） |
| USB のシリアル | 115200・1 行 1 コマンド。`ver`（版・リセット理由・heap）・`slots`（各面）・`ledger`（try/ok/last/各面の名乗り）・`wifi`（住所・名前・時差。**パスワードと鍵は出さない**）・`diag`（診断の JSON）・`erase <0-2>`（面を空にする）・`prov {json}`／`prov test`（設定の書き込みと接続の試験。16 章）・`help`。書き込み（ROM）はランチャーに関係なく常に使える | 実装済み |
| 元に戻す | 詳細の「前の版で起動」・「削除」。出荷時の戻しは USB（9 章） | 実装済み |
| ランチャー自身の更新 | factory は A/B を持たない。更新は **USB で書く**（頻度を低く保つ）。将来、自己更新をやるなら ota の空き面へ新しいランチャーを入れ、起動後に自分の factory へ書く 2 段（失敗すると factory が壊れる＝USB 必須）。**当面は USB のみ** | 設計のみ |

### 6.1 ランチャーの待ち受け（時計の画面）— **案 B で実装済み（決定 2026-12-05）**。以下は比較の記録

決定: **コンパニオンのアプリは時計（ウォッチフェイス）の機能を持たない**。AI アシスタントと相棒（キャラクター）が主役。時計としての画面は、ランチャーで入れ替える他のアプリ（ChaosWatch など）と、ランチャー自身の待ち受けに任せる。
影響: 5 章のとおり、電源キーのリセット・電源の入れ直しは**必ずランチャーに戻る**ので、ランチャーの待ち受けが「何もしていないときに最初に見える画面」になる。コンパニオンの今の待ち受け（時刻・要対応・相棒）から時刻の部分を外すので、時刻を見る場所を決める必要がある。

| 案 | 内容 | 良い点 | 悪い点 |
|---|---|---|---|
| A 時刻なし | 一覧（カード 4 つ）だけ。数秒で消灯 | 最小・コードが増えない・電池に優しい | 時計を見るために毎回アプリを起動する。時計の用途が成り立たない |
| **B 最小の時刻（推す）** | 待ち受けに HH:MM と日付・電池だけ（単色・大きな数字）。RTC（RX8130）を読むだけで Wi-Fi は使わない。タッチ・A ボタンで一覧へ。数秒で暗く→消灯（今のコンパニオンと同じ明るさの段階） | 約 40 行・TLS も Wi-Fi も要らない。時計として最低限使える。ランチャーが小さいまま | 見た目は素っ気ない。時刻合わせの手段が要る（下） |
| C 時計の画面（ウォッチフェイス）を持つ | 複数の文字盤・アニメ・複数の表示 | 見栄え | ランチャーが大きくなる（最小の BIOS でなくなる）・factory は USB でしか更新できないので、見た目の更新が重い。**時計の凝った画面は ChaosWatch など「入れ替えるアプリ」の仕事** |

時刻合わせ（B の前提）: RX8130 は VBAT が 10µF のコンデンサで、電池が無いとすぐ時刻が消える（ChaosWatch の HARDWARE 文書）。→ ランチャーが Wi-Fi 接続時に SNTP（または ControlDeck の `/device/status` の時刻）で RTC を合わせる（1 日 1 回まで・Wi-Fi は使ったらすぐ切る）。タイムゾーンは `cdctl` の `tz`（分）で共有（コンパニオンが今 NVS `cdcomp` の `tz` に持つものをここへ寄せる）。RTC が無効（年が 2000 年台前半など）なら「--:--」と「時刻を合わせる」の表示。
消費電力: AMOLED は黒地に細い白文字なら消費が小さい。待ち受けの表示は 12 秒で暗く・45 秒で消灯（今のコンパニオンの既定と同じ）。消灯中も RTC は動く（タッチ・ボタンで復帰）。
自動起動（12 章 3）との関係: 「前回のアプリを自動で起動」の既定をやめて**待ち受けで止まる**のが B と自然に合う（時計としてはランチャーの待ち受け＝いつもの画面）。コンパニオンは一覧から選ぶか、待ち受けのタッチ 1 回で起動できる。
推す: **B**。C はやらない（ランチャーの責務を増やさない）。A は時計の用途を捨てる案で、決定（時計は他に任せる）と合うが、ランチャーが時計の代わりに最低限を担う B のほうが実用的。

画面は円形 466×466。ランチャーの UI は文字が主（大きなカード 4 つ・日本語フォントはコンパニオンと同じ `lgfxJapanGothicP`）。

## 7. アプリ側・ControlDeck 側に要る変更

### 7.1 アプリ側（共通）
1. 区画表: アプリ用に `launcher` の env を足し、`partitions/launcher_16MB.csv` を使う（アプリの単独の env は残す）。**アップロードはこの env から行わない**。
2. `shim/launcher_shim.h`（同梱・約 70 行）を取り込み、`setup()` の最初で `launcher::begin("id", 版)`、30 秒動いたら `launcher::confirm()`。
3. 共通の設定の置き場（NVS の共通の名前空間・**1 回だけ設定**）:
   - `cdwifi`: `ssid`・`pass`（ランチャーが持ち主。アプリは読むだけ。変えるのはランチャー。2026-12-06 からは USB の `prov`）。
   - `cdctl`: `url`（ControlDeck の住所）・`key`（`cdk_…` 機器の鍵）・`name`。組み付け（6 桁）はランチャーかコンパニオンのどちらで行っても共有される。
   - アプリごとの設定は今の名前空間のまま（コンパニオン `cdcomp`・ChaosWatch `chaoswatch`）。

### 7.2 ControlDeck コンパニオン（0.4.x → 0.5）
- `store.h`: Wi-Fi・URL・鍵を `cdwifi`・`cdctl` から読む（無ければ今の `cdcomp` から読む＝0.4.x の時計の設定が残る）。保存は両方へ（ランチャーが無い単独のビルドでも動く）。ポータルの Wi-Fi 入力は「ランチャーで設定してください」の案内へ（ランチャー入りのとき）。
- **自分の OTA を持たない**（ランチャー入りのビルド）: `Update.begin` は `esp_ota_get_next_update_partition` で次の ota 面を選ぶため、3 面の表では**別のアプリの面を上書きしうる**。更新の確認は残し、実際の書き込みは「ランチャーへ戻って入れる」に変える（`launcher::back()`＋ NVS の「更新を頼む」の旗）。60 秒確定のロジックは `launcher::confirm()` に置き換える。
- **時計（ウォッチフェイス）の機能を持たない**（決定 2026-12-05）: 待ち受けの時刻の表示を外し、AI アシスタントと相棒（キャラクター）の画面を主にする。時刻は内部（録音の時刻・診断・`restoreClockFromRtc`）には残す。時計の画面はランチャーの待ち受け（6.1）と ChaosWatch などに任せる。
- 起動の最初に `launcher::begin("companion", FW_VERSION)`。配布は `firmware.bin`（アプリだけ・これまでと同じ）。

### 7.3 ChaosWatch（**読むだけ・変更は別 PR**）
読んで分かったこと: MIT・PlatformIO（pioarduino 55.03.313・`default_16MB.csv`・`qio_opi`・M5Unified/M5GFX 0.3.1）・NVS は名前空間 `chaoswatch` のキー `cfg` の 1 つだけ・**SPIFFS 不使用・Wi-Fi 不使用**・CI はファームを artifact として出すのみ（Release なし）・`firmware.bin` は 758,144 B。
要る変更:
1. `platformio.ini` に launcher 用 env（区画表を共通のものへ・`-DCW_LAUNCHER=1`）。
2. `src/main.cpp` の `setup()` 冒頭に `launcher::begin("chaoswatch", CW_VERSION)`、30 秒後に `confirm()`。ChaosWatch は音声（スピーカー・マイク）を使うので、**戻る前に音を止める**（`M5.Speaker.stop()`）を `launcher::back()` の前に入れる。
3. CI: タグで `firmware.bin` と `manifest.json`（`id`・`version`・`size`・`sha256`）を **GitHub Release の資産**として出す。ControlDeck がそれを取り込む（7.4）。
4. 戻る操作の追加は不要（電源キーのリセット）。設定画面の最下段に「ランチャーへ」を足すと分かりやすい（任意）。
5. 電池・ボタンの競合: なし（ChaosWatch は BtnPWR をほぼ使わない。`cfg.pmic_button = true` は維持）。

### 7.4 ControlDeck 側（`backend/app/companion/`）
- **今の `firmware.py` を一般化する**（再発明しない）。いまは `KIND = "m5-stopwatch"` の 1 本で、置き場は `data/companion/firmware/<kind>.bin`＋`.json`、上限 4MiB・下限 64KiB・版は `x.y.z`・古い版は拒否・管理者だけ・監査つき。ほぼそのまま `kind` を複数（`companion`・`chaoswatch`）にできる構造。
- 口の追加:
  - `GET /companion/device/apps`（機器の鍵）→ `{apps:[{id, name, version, size, sha256, min_launcher, url}]}`。`url` は `/companion/device/apps/{id}/bin`（機器の鍵・監査 `companion.firmware.download` を流用）。
  - 機種ごとの目録（2026-12-06）: ランチャーは自分の機種（`src/boardq.h` の `kBoard`＝`stopwatch`・`cores3`）を目録の要求と bin の取得に `?board=` で付ける。ControlDeck はその機種の bin があるアプリだけを返し、各項目に `board` を入れる。ランチャーは自分の機種と違う項目を捨てる（`board` の無い項目は StopWatch 用＝board を知らない古い ControlDeck の目録。CoreS3 では入れない）。試験は `test/test_boardq.cpp`。
  - 登録: 既存の `PUT /companion/firmware?version=` に `kind` を足す（互換: 省略は従来の `m5-stopwatch`）。
  - **GitHub Release の取り込み**: 管理者が「ChaosWatch の最新を取り込む」（`gh` 相当の取得はサーバー側。Release API の `digest` の sha256 と照合してから置く）。**時計は GitHub と直接話さない**（時計は LAN の ControlDeck だけ。TLS の証明書管理・リダイレクトを時計に持たせない）。
  - 目録の更新待ち（2026-12-09）: 目録を呼ぶと ControlDeck は GitHub 側の更新を行うことがある。その間の返事は `{apps:[…], updating:true, retry_after:<秒>, update:{id,version}?}`（古い ControlDeck は返さない＝updating なし＝従来どおり）。ランチャーは「目録を更新しています」（副題に取り込み中のアプリと版・経過の秒）の画面を出し、`retry_after` を 2〜10 秒へ丸めた間隔（無ければ 3 秒）で同じ目録を取り直し、`updating` が false になったらその目録を出す。**最大 120 秒**で諦めて今ある目録を出し「更新を待てませんでした」を添える・タッチかボタンでもやめて今ある目録を出す・取り直しが通信で失敗したら今ある目録を出して終える（Wi-Fi は待つ間つないだまま）。描き直すのは経過の行だけ（CoreS3 の全画面描画は遅い）。判断は `src/catwait.h`（試験 `test/test_catwait.cpp`）・画面は `draw::catalogWait`（uishot `23_catalog_updating`）。
  - 今の `GET /device/status` の `firmware`（コンパニオン用）は、移行の間は残し、ランチャーが入ったあとはランチャーが `apps` を見る。
- 画面（Settings › アカウント › コンパニオン機器）: 機器ごとの「入っているアプリ（面・版）」と「更新する」。ランチャーが診断で送る。
- 試験: kind ごとの登録・不正な画像の拒否・古い版の拒否・機器の鍵での取得・他の kind へ触れない、を `test_companion.py` に足す（この PR では実装しない）。

## 8. 安全

| 項目 | 方針 |
|---|---|
| 完全性 | 大きさ・sha256 を書きながら照合し、合ったときだけ有効化（今のコンパニオンの OTA と同じ）。画像の先頭 0xE9・`esp_ota_end` の検査。**起動先は入れただけでは変えない** |
| 真正性（署名） | 段階的にする。**第 1 段（この PR の範囲）**: LAN の ControlDeck から機器の鍵（Bearer）で取る＝経路は機器の持ち主の管理下。sha256 は ControlDeck が配る。**第 2 段（推奨・決めてほしい）**: manifest を **Ed25519 で署名**（秘密鍵は ControlDeck の管理者側・公開鍵はランチャーに埋め込み。検証は monocypher 等の 1 ファイルの公開ドメインの実装）。ControlDeck や GitHub の資産が差し替えられても、鍵が無ければ入らない。HTTPS は証明書の固定（ピン留め）が未対応なので、署名のほうが効く。ESP の Secure Boot・フラッシュ暗号化は**使わない**（一度有効化すると戻せず、USB 書き直しが制限される。この用途では過剰） |
| 巻き戻し | A/B の 2 面＋台帳（5 章）。「前の版で起動」。壊れた版を配ったら、より新しい版番号で直した版を登録（今と同じ） |
| 電源断 | 空き面にだけ書く。進行中に切れても、いまの面とランチャーは無傷 |
| ランチャーの壊れ | factory は更新しない（USB のみ）。壊れたら ROM の USB（電源ボタン長押し）で書き直す。ランチャーを触るのは稀にする |
| 電池 | 入れる前に充電中か 50% 以上（実装済み。コンパニオンの通常の更新と同じ）。それ未満は理由を出して拒否 |
| 秘密 | Wi-Fi・鍵は今と同じ平文 NVS（暗号化なし）。ランチャーは鍵を画面・ログへ出さない。ControlDeck の機器の鍵は取り消せる（今と同じ） |

## 9. 移行（今の時計 0.4.x → ランチャー入り。**USB を 1 回だけ**）

> この手順は実機で未実施。実施は持ち主が自分の機器で行う。

1. **事前に写しを取る**: 今の時計の全体の写し（2026-12-05 11:42 のものがある。ランチャー入りへ移す直前にもう 1 回）と、NVS（0x9000〜0xE000）を読み出す。
2. 画像を作る: ランチャーをビルド → `make-factory-image.sh` で 16MB の 1 枚（0x0 ブートローダー・0x8000 区画表・0x20000 ランチャー）。**その上に** (a) 手順 1 で取った NVS を 0x9000 へ、(b) コンパニオン（launcher env でビルドしたもの）を 0x2E0000（ota_0）へ、(c) ChaosWatch を 0x6E0000（ota_1）へ重ねる。otadata（0x19000）は空のまま＝起動はランチャー。**注意: アプリの A/B は 2 面ずつなので、初回は ota_0・ota_1 にそれぞれ別のアプリを置き、入れ替えの更新で ota_2・ota_3 を使う**（A/B の組はランチャーの台帳が持つため、面の番号は問わない）。
3. `esptool write_flash 0 <画像>` を 1 回（書き込みモード: 電源ボタンを緑の LED が点滅するまで押す）→ `verify_flash`。
4. 起動 → ランチャーが「不明のアプリ」を 2 つ見せる → どちらかを起動 → アプリの `begin()` が名乗って台帳に載る。Wi-Fi・鍵は旧 `cdcomp` から引き継がれる。
5. 以降のアプリの更新は ControlDeck から（USB 不要）。**ランチャー自身の更新だけ USB**。
6. 失敗したら（起動しない・画面が出ない）: USB（ROM）で 事前に取った全体の写しを書き戻す（`esptool write_flash 0 <写し>`）。区画表ごと出荷時へ戻る（NVS・storage・coredump は動いた分だけ写しと違うが、元の挙動には影響しない）。

### 9.1 実機での確かめ方（持ち主が行う。コンパニオンが shim 未対応の間）

1. 写しを取る: `esptool read_flash 0 0x1000000 backup-before-launcher.bin`（書き込みモード。全体）と `esptool read_flash 0x9000 0x5000 nvs-old.bin`（Wi-Fi・鍵を残す）。
2. 画像: `make-factory-image.sh -a ota_0=<コンパニオンの firmware.bin> -n nvs-old.bin`（上の 11 章）。
3. 書く: 書き込みモード（電源ボタンを緑の LED が点滅するまで押す）で `esptool write_flash 0 launcher-factory-16MB.bin` → `esptool verify_flash 0 launcher-factory-16MB.bin`。**`pio run -t upload` は使わない**。
4. 起動 → ランチャーの待ち受け（時刻・日付・電池）→ タッチで一覧 →「不明のアプリ」（コンパニオン）→ 起動。シリアルは `slots`・`ledger`・`diag` で確かめる。
5. 目録（ControlDeck の `apps` の口ができてから）: メニュー › 目録を更新 → アプリの詳細で更新する。
6. 戻す: ランチャー入りのまま戻すなら画像を書き直す。**出荷時へ戻すなら事前の全体の写しを書き戻す**（10 章）。コンパニオンが ランチャーへ戻らなくなった場合（otadata が ota_0 を指す）は、書き込みモードで `esptool erase_region 0x19000 0x2000` で otadata を消せばランチャーが起動する。

## 10. 出荷時の写しでの戻し方

- 写し: 出荷時の全体の写し（0x0〜0x1000000。書き込む前に自分で取り、sha256 を控えておく）。元の区画表は nvs 0x9000(16KB)・otadata 0xd000・phy_init 0xf000・ota_0 0x20000(4.9MB・中身は 4.39MB の M5 のデモ)・ota_1 0x510000(空)・storage 0xa00000(4MB)・coredump 0xe00000。**factory 区画は無い**（出荷時は ota_0 が既に動いている）。
- 戻し: 写しの sha256 を確かめてから全体を書き、照合する。区画表も書き戻すので、ランチャー入りの配置から**完全に元の配置へ戻る**。ランチャー経由の戻しは作らない（M5 のデモは 3MB の面に入らないため。要るなら ota を 2 本・各 5MB の別の表を作る手もあるが、利用の見込みが薄く、今は採らない）。

## 11. 試作の状態と、実機で未確認の事項

実装（版 0.2.0 の時点の記録）:
- ビルド: `pio run -e stopwatch`（M5Unified 0.3.1 / M5GFX 0.3.1 / ArduinoJson 7.4.2 を取得する。取得できない環境は README の「開発」）。**firmware.bin は 2,411,808 B（factory 2.75MB の 85%）**・RAM 59KB（18%）。第 1 版の試作は 1.26MB だったが、Wi-Fi・HTTP/TLS・ポータル・画面で 2.4MB になった。
- ファイル: `src/main.cpp`（画面・操作・起動・シリアル）・`src/ctl.{h,cpp}`（ControlDeck の API）・`src/installer.h`（入れる処理）・`src/store.h`（設定と台帳）・`shim/launcher_shim.h`（アプリ側の `begin/confirm/back`）。
- 画像: `tools/make-factory-image.sh`（下の「16MB の 1 枚の作り方」）。書き込みはしていない。
- 検査済み（実機なし）: ビルド成功・区画表のデコード（`gen_esp32part.py`）・画像の各区画の内容（ランチャーとコンパニオンのバイト一致・他の面と otadata・nvs が空）・`esptool image_info`。
- **画面・タッチ・Wi-Fi・入れる処理は実機で動かしていない**（ControlDeck 側の `apps` の口もまだ無い。形は 7.4 のとおり）。

16MB の 1 枚の作り方（書き込みはしない）:
```
pio run -e stopwatch
PYTHON=~/.platformio/penv/bin/python bash tools/make-factory-image.sh \
  -b .pio/build/stopwatch -a ota_0=<コンパニオンの firmware.bin> [-a ota_1=<ChaosWatch の firmware.bin>] [-n <旧 NVS の 0x9000〜0xE000>] \
  -o out/launcher-factory-16MB.bin
```
0x0 ブートローダー・0x8000 区画表・0x20000 ランチャー（factory）・0x2E0000 ota_0・0x6E0000 ota_1・0xAE0000 ota_2 にアプリ・0x9000 に NVS（任意）。otadata は空のまま＝起動はランチャー。**コンパニオンがまだ shim 未対応のときは「起動はするがランチャーへ戻らない」**（otadata が ota_0 を指したまま。戻すには USB で otadata を消すか、画像を書き直す）。


実機でしか確かめられない事項（次の段階で確かめる）:
1. **電源キーの 1 クリックが本当にリセット（再起動）になるか**。公式の説明は「1 クリックで電源オン / リセット」。M5PM1 の動作で、電源が一度切れる場合も otadata は残るので結果は同じ（ランチャーへ戻る）。長押しの挙動は公式に記載なし。
2. otadata を消して再起動 → factory が起動すること（ESP-IDF の決まり通りのはずだが、StopWatch の Arduino 版ブートローダーで確認）。
3. 4MB の面を 0x6E0000・0xAE0000（ota_1・ota_2）に置いて起動できること（M5 公式の表と同じ形なので問題ない見込み）。
4. アプリが `M5.begin` の前に `launcher::begin` を呼んでも、PSRAM・フラッシュの書き込み（otadata の消去）が支障ないこと。消去は 8KB（2 セクタ）。毎回の起動で 1 回＝1 日数回で寿命の問題はない。
5. 移行後も `cdcomp` の Wi-Fi・鍵が読めること（NVS の 20KB を 64KB へ写す手順）。
6. ChaosWatch が 4MB の面から動くこと（アプリは表に依存しない。音・マイクは確認要）。
7. **画面（円形 466×466・Japanese フォント）・タッチ・A/B ボタンの動き**、1.5 秒の画面で留まれること、消灯・減光からの復帰。
8. ~~Wi-Fi・ポータル・組み付け~~（設定ページは 2026-12-06 に廃止。USB の `prov` に置き換え・16 章）。
9. **入れる処理**（実際の 2.4MB の書き込みの時間・電池の減り・Wi-Fi の安定。`WiFi.setSleep(false)` の効果）。
10. **自動起動と台帳**（30 秒の確認までの `try/ok`・panic で戻った場合のリセット理由）。
11. CPU を 80MHz にしたときの Wi-Fi・TLS・画面の描画の速さ（不足なら 240MHz に戻す）。
12. ランチャーの待機中の消費電力（消灯中も `loop` は回っている。必要なら light sleep を検討）。

## 12. 決定（2026-12-05）と残り

決定:
1. **自作の最小で進める**（bmorcelli/Launcher は採らない）。
2. **安全は第 1 段**（sha256 と ControlDeck の機器の鍵）。Ed25519 は後。**ランチャー自身の更新は USB のみ**。アプリの Wi-Fi 更新はランチャーが行う。
3. **電源を入れたとき（リセットの後）は最後に使ったアプリを自動で起動**。ランチャーに留まる操作は 5 章（1.5 秒の画面で A・B・タッチ・アプリが入っていない・前回が未確認・異常終了）。
4. **コンパニオンのアプリは時計の機能を持たない**。ランチャーの待ち受けは「時刻・日付・電池」（6.1 の案 B）＋アプリの一覧。
5. コンパニオン自身の OTA はランチャーへ移す（7.2。コンパニオン側の変更は別 PR）。

残り（次の PR の順）: ② ControlDeck の `apps` の口（kind の一般化・診断の `_KEYS` に `kind`・`slots`・`ledger`）③ コンパニオン・ChaosWatch の取り込み（`launcher::begin/confirm/back`・コンパニオンの Wi-Fi・鍵を `cdwifi`・`cdctl` から読む）④ 移行（実機）⑤ 第 2 段の署名（Ed25519）。


## 13. 出典

- bmorcelli/Launcher（MIT・README・wiki「How Launcher works」「Functionalities explained」「Supported devices」「Obtaining binaries to launch」）: https://github.com/bmorcelli/Launcher ・ https://github.com/bmorcelli/Launcher/wiki
- Launcher のビルド設定（自前ビルドのライブラリ・区画表 `custom_16Mb.csv`）: https://github.com/bmorcelli/Launcher/blob/main/platformio.ini ・ https://github.com/bmorcelli/myLibBuilder
- Bruce（AGPL-3.0・Launcher と併用）: https://github.com/pr3y/Bruce
- M5Stack StopWatch の公式（ボタン・書き込みモード・PlatformIO の設定・電源ボタン）: https://docs.m5stack.com/en/core/StopWatch
- M5Stack の同梱の区画表（factory ＋ ota×4）: arduino-esp32 の `tools/partitions/m5stack_partitions_16MB_factory_4_apps.csv`（pioarduino 55.03.313 に同梱・手元で確認）
- ESP-IDF の OTA・パーティション表（otadata が空なら factory・`esp_ota_set_boot_partition`・ロールバック）: https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-reference/system/ota.html ・ https://docs.espressif.com/projects/esp-idf/en/stable/esp32s3/api-guides/partition-tables.html
- StopWatch 向けの他の事例（stopwatch-hub）: https://github.com/wujin941005/stopwatch-hub
- ChaosWatch（README・HARDWARE 文書・platformio.ini・CI・NVS の使い方を読んだ）


## 13. v2（2026-12-06）: ボタン式の操作と、自由なアプリの容量

依頼: 最初のローダーを作り直し、タッチしやすいボタン式にする・スイッチでも移動選択できる・アプリの容量は固定でなく自由に入る分なら入れられるようにする。

### 13.1 操作
- 全画面が「大きい行（高さ 64px）を縦に並べたリスト」。3 行＋固定の「戻る」。フォーカスの行は太い黄色の枠。多いときは縦に送る（指のなぞり・スイッチの移動）。
- 黄（BtnA）短押し＝次（端で先頭へ）／長押し 0.6 秒＝前（離す前に効き、押しっぱなしで 0.35 秒ごとに繰り返す）。青（BtnB）短押し＝決定／長押し＝戻る。BtnPWR は使わない。早見は画面の下の端。
- タップ: 離したときに確定・少し動いても長めでも可・最も近い行（当たりは 18px 広げる）。タップした行はその場で決定。縦に 48px 動かすとなぞりで送る。削除は確認の画面（既定のフォーカスは「やめる」）。
- 減光・消灯の扱いは従来どおり（消灯から起こした入力は操作にしない）。
- 配置と入力の判定は機種に依らない純粋な部品（`src/ui.h`・host 試験 `test/test_ui.cpp`）。画面の形は `ui::Board`、機種ごとの設定は `src/board.h`、StopWatch の入力の読み取りは `src/input_m5.h` の 1 か所。

### 13.2 アプリの領域
- 固定: nvs・otadata・launcher（0x20000、0x2C0000）・coredump。アプリの領域は **0x2E0000〜0xFF0000**。storage（spiffs 0xEE0000）は、ランチャー・コンパニオン・ChaosWatch の誰も使っていないので領域に含めた（表から外す）。
- 区画は 64KB 境界。大きさ＝(bin ＋ 25%) を 64KB へ切り上げ。名前は offset の順に ota_0…（最大 16）。表は MD5 の行つき（ESP-IDF の形式。`gen_esp32part.py` と 1 バイト単位で同じことを host 試験で確認）。
- 入れる: 空きの first-fit。今の区画に入る更新はその場。入らない更新は別の空きへ書き、成功してから古い区画を外す。入らないときは「あと何 MB・何を削除すれば入るか」を出す。
- 台帳は区画の開始位置で引く（`p<offset>`・`O_<id>`・`lastoff`）。旧版のアプリが書く `sN` は、ランチャーが起動のたびに今の表の ota_N として読み取って開始位置の名乗りへ移す。
- 表の書き換え: RAM で作って検査 → 電池 50% 以上か充電中 → 0x8000 の 4KB を消して書き、読み戻して一致（だめなら 3 回まで）→ otadata を消す → 再起動。危ない領域の保護は書く間だけ `esp_flash_set_dangerous_write_protection(false)`（`CONFIG_SPI_FLASH_DANGEROUS_WRITE_ABORTS=y` のため）。
- 移し替え（初回）: 入っているアプリは動かさず、区画を中身＋余裕へ縮め、空の区画は外す（冪等）。
- 空きが細切れで入らないときは、アプリを下へ寄せて連続の空きを作る（詰め直し・実装済み）。13.3。

### 13.3 詰め直し（コンパクション・実装済み・2026-12-09）
**きっかけ**: StopWatch の実機（ota_0 1152K・ota_1 4224K・ota_2 1152K・ota_3 2752K・ota_4 2496K。末尾 0xE60000）で、ランチャー 0.5.0 の自己更新（2,504,512 B）が「3.0MB 必要・連続の空き 1.6MB・合計 2.8MB」で断られた。合計は足りるが細切れ。区画は既に可変（bin + 25%）なので、足りないのは詰め直し。

**判断**（`src/compact.h` の `planCompact`・`src/instplan.h` の `decide`・host 試験 `test_compact`）:
- `decide` の順: 中身の無い面を空きに数える → それでも入らず、合計なら足りる（`fragmented`）なら詰め直しの計画（`Decision::moves`・動かした後の表 `afterMoves`）→ それでも駄目なら SD の LRU（CoreS3）→ 駄目なら「何を削除すると入るか」。**何も消さずに済む詰め直しが LRU より先**。
- `planCompact(Layout, need)`: アプリを offset の小さい順に、各アプリを「直前の空きの先頭」へ下げる。区画の大きさは変えず、上へは動かさない（名前・番号 ota_N の順も変わらない）。領域の中の固定の区画は動かさず、その後ろから詰める。必要な連続の空きができた時点で止める（余分に動かさない）。動かさずに入るなら moves は空・合計が足りなければ失敗。各移動は `{from, to, size}`（to < from・64KB 境界）。
- 関門 `instplan::safe`: 移動の書く範囲（to〜to+size）を 1 つずつ、その時点の表に対して調べる（固定の区画・領域の外・ほかの残す面と重ならないこと。移す自分の旧区画との重なりは可）。入れるアプリの書く範囲は、動かした後の表に対して調べる。

**実行**（`compact.h` の `runMove` / `resume`・実機の入口は `main.cpp` の `runCompaction`・`compactResumeOnBoot`）。移動は 1 つずつ。1 つの移動:
1. otadata を消す（次の起動は必ずランチャー＝ factory。途中で電源が切れても、移しかけのアプリが起動されない）。
2. NVS `cdlaunch` の `cmv` に記録を書く（`1|from|to|size|len|done|sha256` の 16 進。len = 画像の長さ・sha256 = 写す前に from を読んで数えた先頭 len バイト・done = 写し終えたバイト数）。**写す前に書く**。
3. 4KB ずつ from → to へ写す（読む → to を消す → 書く → 読み戻して一致）。done は 64KB ごとに記録する。写すのは len を 64KB へ切り上げた分だけ（区画の残りは空のまま）。to < from で 64KB 境界なので、書く位置は、まだ読んでいない元の範囲に届かない（届くのは既に写した部分だけ）。重なる移動（to + size > from）でも元を壊さず、電源断の後は done から続ければよい。
4. 写し終えたら、to の先頭 len バイトの sha256 を記録と照合する。
5. 表の from を to に変えて書く（`commitTable`。表の書き換えは今の更新と同じ手順・読み戻して一致）。
6. 台帳を写す（冪等）: `O_<id>`（値が from のもの）・`lastoff`・`h`・`u`・`w`（確認済み）・最後に `p`（`p<from>` から id を引くので最後）。値の型ごと写して旧キーを消す。
7. 記録を消す。

**電源が切れたら**（起動の最初・画面を作った直後・自己更新の続きより前に `resume`）:
| 切れた所 | 次の起動 |
|---|---|
| 1 の後・2 の前 | 記録なし。表は元のまま（otadata だけ消えている）。何も起きない |
| 2 の後〜3（done の途中） | 表で app が from にある → otadata を消して done から続け、4〜7 |
| 4 の後・5 の前（表を書いている間を除く） | 同上（done が最後まで進んでいるので 4 から） |
| 5 の後・6 の途中 | 表で app が to にある → 6 をやり直し（冪等）・7 |
| 6 の後・7 の前 | 同上 |
| from にも to にも無い記録 | 記録を消す（シリアルに出す） |
表を書いている数十 ms の間は、アプリの導入と同じ危険（USB で全体のバックアップを戻す。23 章）。続きが終わったら、結果の画面を出して再起動する。

**複数の移動**: 1 つ終わるたびに表を書く。全部を終えてから元の目的へ進む。途中で切れても、表はそこまでの移動を反映した正しい形で、アプリは全部無事。もう一度行うと、残りだけを計画し直す。
**再起動する**（理由）: 区画の一覧（`esp_partition`）は起動のときの表のままで、書き換えた後は古い。アプリの導入・自己更新はその一覧（`slots`）で台帳・名前を引くので、続けるなら読み直しが要る。表を書いた後は今の `applyTable` と同じく再起動し、結果の画面（「空きをまとめました。もう一度インストールしてください」）を出す。再度の操作では入る。
**始める前の関門**: `instplan::safe` ・電池（アプリの導入と同じ。50% 以上か充電中）。画面は進み具合（「アプリを詰め直しています」・何個目・名前）。シリアル: `[compact] move 0x…->0x… size …`・`compact plan`（計画だけ）・`compact run`（今の空きを全部まとめる＝手で試す）。
**試験**（`test/test_compact.cpp`）: 実際の StopWatch の表（2 つ動かして 2.44MB の連続の空き）・乱数の表 6000 通り（to < from・64KB 境界・重ならない・領域の中・need の連続ができる・できた時点で止める）・偽のフラッシュ（NOR の模型）と偽の台帳で、全ての操作の前・後・途中（消去・書き込みの半分）で電源が切れても記録から続けて終わること、重なる移動でも像が壊れないこと、otadata が有効なまま書かないこと。
**まだ無いこと**: SD の LRU と詰め直しの組み合わせ（空けた後に詰め直せば入る場合）。合計が足りなければ今までどおり LRU・削除の候補。

#### 13.3.1 実機の結果（2026-12-09・StopWatch）
- 前の状態: ota_0（空・1152K）・companion 0x400000・chaoswatch 0x820000・splashbox 0x940000・chaoshead 0xBF0000。空きは合計 2.75MB・連続 1.6MB。ランチャー 0.5.0 の Wi-Fi の自己更新（写し 2.44MB・余裕 0%）は、そのままでは入らない。
- 試験の版で `selfupdate run --force` → 詰め直し 4 件（10.9MB の区画・写したのは画像の長さの分）→ 自己更新の写しを 0xD40000 に置いて、ランチャーを Wi-Fi で更新できた（何も消していない）。
- 途中のリセット（USB で CPU をリセット）を 2 回入れた: ① 2 件目の移動の始め（done 0）② 重なる移動（splashbox 0x940000→0x820000・大きさ 0x2B0000）の途中（done 0x150000）。どちらも次の起動の `resume` が続きから写し、表と台帳を直して終えた。
- 移した 4 本の画像は、詰め直しの前に取った 16MB の控えと 1 バイトも違わない。台帳（`p<off>`・`lastoff`）も新しい位置に写っていた。
- 1 件ずつの移動の後に再起動する作りなので、続きの後（`resume`）は残りの移動を行わない。残りは次の操作（もう一度のインストール・更新）で行う。2.4MB の移動は約 16 秒。

### 13.4 中身の無い面と、書く前の関門（2026-12-08・ランチャー 0.4.1）

- 実機（CoreS3）で起きたこと: 中身の無い ota_1（0x480000・0x2B0000。`slots` で valid=0）が表に残っていて、空きは区画の間のすき間しか数えなかった（`free total=2752512 largest=2097152`）。2,000,992 バイトのアプリ（余裕 25% で 0x270000 要る）が「no space」になった。`erase N` の後も同じだった。LRU の候補にも入らなかった（候補は中身のある面だけ）。
- 直し: 入れる場所は `src/instplan.h` の `decide` の 1 か所で決める。
  1. **中身の無い面（画像ではない区画。valid=0）は空きとして数える。** 新しい区画を作るとき、その面は表から外れて空きへ戻る（同じ書き換えで行う。表だけを片づけるための再起動はしない）。
  2. それでも入らなければ、SD に元がある別のアプリを古い順に空ける（`applru.h`。今までと同じ）。
  3. 場所が決まらなければ、何も書かない。
- 画面の「空き」・診断・`pt` の `free` も同じ数え方にした。`pt` は `free total=… largest=… (gaps total=… largest=… empty_parts=N)` と、すき間だけの値も出す。`ERR no space for <id>` には `need`・`free total`・`largest` が付く。
- valid=1 で img=0 の面（記述は読めるが、画像の長さを求められない）は、自動では空きにしない（見出しが特殊なアプリを消さないため）。画面の「削除」で外す。
- **書く前の関門**（`instplan::safe`）: 書く範囲が、残す面（別のアプリ・同じアプリの古い面）・固定の区画・領域の外に 1 バイトでも重なるなら書かない（`install refused`）。重なってよいのは、その場で更新する自分の面・中身の無い面・空けると決めた面だけ。書く先はシリアルに `[plan] <id> write 0x…+0x… (in place|new partition)` と出す。
- 同じとき「失敗の後、同じ id の古い面（ota_3）が valid=1 img=0 になった」という報告があった。コードを読んだ範囲では、場所が決まらないときにフラッシュへ書く道は無い（書くのは `installer::Writer`・`installer::invalidate`・`applyTable`・`readSeed` の 4 つで、どれも「no space」の道では呼ばれない）。原因は特定できていない。関門と書く先の記録は、次に起きたときに切り分けるためのもの。
- host 試験: `test/test_instplan.cpp`（実機と同じ形の表・入らないときは書かない・関門・乱数の表 4000 通りで「残す面に重ならない」）。

## 14. CoreS3 版（2026-12-06）: タッチの帯・マイクロ SD の保管庫・戻る仕組み・PC からの最初の配置

依頼: StopWatch 用ランチャー v2 と同じ操作感で M5Stack CoreS3 用のランチャーを作る。画面・機種の違いは `ui::Board`（`kCoreS3`）と `board.h`（`-DBOARD_CORES3`）に分けてあり、区画表の部品（`ptable.h`）は機種に依らない。StopWatch の env（`stopwatch`）の動きは変えていない。

### 14.1 操作（320×240）
- 上から: 見出し（〜24px・20px の字）・その下の 1 行（y=30・info か通知）・**行 48px × 3（間 2px・y 40〜188）**・**下の帯 44px（y 196〜240）**。固定の「戻る」の行は無い（帯の戻る）。
- 帯の 4 ボタン「前・次・決定・戻る」（幅 74px・間 4px・画面の下の端）。StopWatch のスイッチと同じ順序の操作: 黄の短押し＝次 / 長押し＝前 → **次・前**、青の短押し＝決定 / 長押し＝戻る → **決定・戻る**。
  - 前・次は**押した瞬間**に効き、押し続けると 0.5 秒後から 0.15 秒ごとに繰り返す。決定・戻るは**離したとき**に、指がそのボタンの上に残っていれば効く（ずらせば取り消せる）。押している間は黄色に変わる（`reader.pressedBtn`）。
  - 帯の当たりは上へ 4px 広げる。行の当たり（4px 広げる）とは重ならない（host 試験 `test_cores3_ui`）。
- 行を直接タップ → その場で決定（行は押した場所で当て、離したときに確定。1.2 秒未満・動き 24px 以内）。縦に 24px を超えて動かすとなぞり（40px で 1 行送る）。
- 減光（12 秒）・消灯（45 秒）の扱いは StopWatch と同じ。消灯から起こした押下は操作にしない（離すまで握りつぶす）。減光中の押下は操作に使う。
- 電源ボタン（長押しで電源が切れる）と M5Unified の仮想ボタン BtnA/B/C は使わない。
- 確認の画面（削除）は「やめる」を先頭の行にして、既定のフォーカスを置く（固定の行が無いため）。

### 14.2 区画表（`partitions/launcher_cores3.csv`）
```
nvs      data nvs      0x009000 0x005000   ← 今のまま（各アプリの設定。位置と中身は変えない）
otadata  data ota      0x00e000 0x002000   ← 今のまま
launcher app  factory  0x010000 0x2C0000   ← 新規（2.75MB。bin 2.48MB・余り 394KB）
（アプリの領域 0x2D0000〜0xFF0000 = 13.1MB。ランチャーが ota_N を切り出して書き換える）
coredump data coredump 0xFF0000 0x10000  ← 今のまま
```
`board.h` の `kArea = {0x2D0000, 0xFF0000}`。最初の置き方は PC の道具（14.6）が決める（今の 3 面の像を 64KB 境界で詰める）。v1 の表の移し替え（`maybeMigrate`）は CoreS3 では行わない（`kMigrateV1 = false`）。

### 14.3 マイクロ SD の保管庫
- 置き方: `/apps/<id>/app.bin` と `/apps/<id>/app.json`（`{"name":"…","version":"…","sha256":"…"}`・sha256 は任意）。`<id>` は小文字・数字・`-`・`_`（12 文字まで。台帳のキー `O_<id>` が 15 文字に収まる）。`name`・`version` が無い・app.bin が 64KB 未満の項目は出さない（`src/sdcat.h`）。
- 一覧: SD にあるアプリは「SD  v1.0  未導入」と出る。本体に入っているものには行の最後に「SD v…」が付く。**SD が無い・読めないときは SD の行は出ない**（アプリの一覧を開くとき、カードが入っていたときだけ読み直す。後から入れたら メニュー › SD を読み直す）。
- 詳細の先頭の「**SD から入れて起動**」: ① SD の app.bin を PSRAM へ全部読み、sha256 を数える（宣言があれば app.json と照合。違えば**フラッシュに触る前に**失敗するので、今の区画を壊さない）② 本体に同じ id の像があれば、その先頭（app.bin の大きさ分）の sha256 と比べ、**同じなら写さずに起動** ③ 無い・違えば、区画表の部品（`planInstall`: 入る更新はその場・入らなければ別の空きへ書いてから古い区画を外す・入らなければ「あと何 MB」）で空きへ写し、起動。
- 写す手順・検証・失敗の後始末は Wi-Fi の導入と同じ部品（`installer::Writer`: 先頭 4KB を最後に書く・sha256 照合・読み戻し照合・画像の見出しの検査・失敗したら先頭を消す）。Wi-Fi 側（`installer::install`）も同じ `Writer` を通る。
- SD は画面と同じ SPI バス（SCK36・MOSI37・CS4。CoreS3 は画面の D/C が GPIO35 ＝ SD の MISO）。**SD を触る区間は「SD を読んでいます」の 1 画面だけを出して画面を更新しない**。読み終えたら `SD.end()`・`SPI.end()`・`M5.Display.init()` で画面の SPI を取り戻す。フラッシュへ写す段は SD を使わない（PSRAM から書く）ので、進み具合を画面に出せる。
- 像は PSRAM（8MB）へ全部読むので、像が約 7MB を超えると入れられない（「メモリが足りません」）。
- 遊んでいる間のアプリのデータは、アプリ自身が SD から読む。ランチャーは関与しない。
- ControlDeck の目録（Wi-Fi）での導入・更新・診断の送信は StopWatch と同じ（`ctl.cpp` はそのまま）。
- 実機での未確認: SD と画面の SPI の取り合い（`M5.Display.init()` で取り戻す前提）。症状が出たらシリアルの `sd` で一覧を確かめ、14.8 の手順 5 を見る。

### 14.4 アプリからランチャーへ戻る仕組み（調べた結果と決定）
前提（確認した事実）:
- 今の CoreS3 のブートローダーは出荷のコンパニオンのもの（バックアップの 0x0〜0x3B00・arduino-lib-builder のビルド。同じ出荷のアプリの記述が ESP-IDF v4.4.7。ブートローダーのログの文字列は削られていて、rollback の設定は文字列からは読めない）。**このランチャーの配置では書き換えない**。
- ESP-IDF の `otadata` が空なら factory を起動する（`bootloader_utility.c` の `bootloader_utility_get_selected_boot_partition`: `Defaulting to factory image`）。

(a) **RTC 保持メモリで「1 回だけ起動」**: **今のブートローダーでは使えない。作り直したブートローダーが要る。**
  - 根拠（ESP-IDF 5.5.x。手元の写し `components/bootloader_support/src/`。pioarduino 55.03.313 の esp-idf は release/v5.5 a45de8ccca1 で同じ系列）: `bootloader_common_update_rtc_retain_mem()` は起動のたびに「いま起動する区画」と `reboot_counter` を書く（`bootloader_utility.c:510・512`、`bootloader_common_loader.c:242〜258`）。この RTC の区画を**読んで使うのは `bootloader_utility_load_boot_image_from_deep_sleep()` だけで、リセット理由が DEEP_SLEEP のときの高速起動**（`bootloader_utility.c:518〜526`）。`reboot_counter` は誰も選択に使わない（`esp_image_format.h:51` の記述は「電源が切れるまで残る」だけ）。つまり「次の 1 回だけ」を頼む入口が無い。
  - pioarduino 55.03.313 の sdkconfig（`framework-arduinoespressif32-libs/esp32s3/sdkconfig`）: `CONFIG_BOOTLOADER_RESERVE_RTC_MEM=y`（486 行）・`CONFIG_BOOTLOADER_RESERVE_RTC_SIZE=0x10`（484）・`# CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC is not set`（485）・`CONFIG_BOOTLOADER_SKIP_VALIDATE_IN_DEEP_SLEEP=y`（481）。RTC の領域はあるが、**カスタム領域（アプリが書く・ブートローダーが読む）は無効**で、ブートローダー側に読む処理も無い。
  - 実現するには、ブートローダーの `bootloader_components/` に「リセット理由が SW 再起動（launcher の `esp_restart`）で、RTC のカスタム領域の合言葉が合うときだけ otadata の区画を起動し、合言葉を消す。それ以外（電源・リセットボタン・WDT・panic）は factory」を実装する必要がある。
(b) **shim を持つアプリだけ戻れる（今のブートローダーのまま）**: 戻れる。`launcher::begin()` が起動の最初に otadata を消すので、以後のどんな終わり方（電源・リセット・クラッシュ・WDT）でも factory ＝ ランチャー。StopWatch で実機検証済みの仕組みと同じ。
(c) **そのほか**を調べた:
  1. **ブートローダーの rollback（`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`）**: 新しい起動先（状態 NEW）を PENDING_VERIFY にし、確認が無いまま次のリセットなら ABORTED にして factory へ戻す（`bootloader_utility.c:396〜405・446〜452`）。shim が要らない案に見えるが、**Arduino のアプリは自分で確認してしまう**: `esp32-hal-misc.c:242〜330` の `initArduino()` が PENDING_VERIFY なら `esp_ota_mark_app_valid_cancel_rollback()` を setup() の前に呼ぶ（`verifyRollbackLater()` の既定は false）。pioarduino の sdkconfig は `CONFIG_APP_ROLLBACK_ENABLE=y`（4528 行）。ソースの無いコンパニオンの像にも `recovery: image confirmed; rollback cancelled`・`OTA verification failed! Start rollback…`（`CONFIG_APP_ROLLBACK_ENABLE` のときだけ入る文字列）がある（バックアップを検索して確認）。つまり**効かない**。しかも今のブートローダーの rollback の有無は不明。
  2. **GPIO で factory に戻す（`CONFIG_BOOTLOADER_FACTORY_RESET`・`APP_TEST`）**: 今の sdkconfig では未設定（475・476 行）。CoreS3 には使える GPIO のスイッチが無く（電源ボタンは AXP2101）、作り直したブートローダーが要る。
  3. **ランチャーが像を直接読み込んで飛ぶ（otadata を使わない）**: ブートローダーの `load_image` と同じ MMU・セグメント展開を、動いているランチャーの中から再実装することになる（自分の IRAM/DRAM と重なる）。危険が大きく、採らない。
  4. **PC から otadata を消す**: 常に効く最後の手段（USB・14.8 の手順）。
**決定: (b)**（今のブートローダーのままできる範囲で最良）。加えて、起動の前に「戻れるか」を判定する:
  - `shim/launcher_shim.h` を用意した（API は旧 StopWatch 版と同じ。StopWatch・CoreS3 の共通の 1 本にまとめた。`begin()` が otadata を消す）。差は、像の中に**目印 `CDLAUNCHER-SHIM:1`** が残ること。ランチャーは起動の前に像を読んで目印を探し（`scanShim`）、詳細の「起動」の行に「ランチャーへ戻れる」/「戻れない（USB で戻す）」を出す。
  - 目印の無いアプリ（ソースの無いコンパニオン・古い shim のアプリ）は、起動の前に**「戻れないアプリです。戻すには USB が必要です」の確認の画面**（既定は「やめる」）を挟む。「それでも起動」を選ぶと、その区画では二度と聞かない（台帳 `w<offset>`）。入れ直すと聞き直す。
  - ChaosWatch（CoreS3）・SplashBox のソースは `shim/launcher_shim.h` を写して `launcher::begin("<id>", VERSION)` を setup() の最初で呼ぶ（古い shim でも戻れるが目印が無いので警告が出る）。
(a) をやる場合の手順と危険（**実装しない**）: ① `bootloader_components/` で `bootloader_utility_get_selected_boot_partition` の前に上の合言葉の判定を入れた bootloader を IDF 5.5 でビルド（`CONFIG_BOOTLOADER_CUSTOM_RESERVE_RTC=y`）② `esptool write_flash 0x0 bootloader.bin`（**0x0 を書く**）③ ランチャーは起動の直前に RTC のカスタム領域へ合言葉を書いてから otadata と `esp_restart()`。危険: 書き込みの途中で電源が落ちると起動不能（USB の ROM ダウンロードモードでしか戻せない。出荷のブートローダーを 0x0 に書き戻す）。ブートローダーは 32KB（0x8000 の区画表の手前）までで、今の 0x3B00 より大きくなるが収まる。フラッシュのモード（出荷は DIO・80MHz）を合わせないと起動しない。ブートローダーを変えると、ランチャーもアプリも「USB で戻す」しか逃げ道が無い期間ができる。

### 14.5 コンパニオン自身の OTA の危険
区画表が変わるので、コンパニオン（ソース無し）が自分で OTA（`esp_ota_get_next_update_partition`）をすると、**次の ota 区画（別のアプリ）を上書きする**。コンパニオンの更新は ControlDeck の目録（ランチャー）経由だけにする。

### 14.6 PC 側の最初の配置の道具（`tools/cores3_install.py`）
今の CoreS3 には factory が無く、ランチャー自身の移し替えはできないので、PC から USB で配置し直す。**道具は計画だけ出し、書き込まない**（シリアルポートを開くコードが無い。`--dry-run` が既定で唯一の動き）。
- 入力: 実機の全体のバックアップ（16MB）。今の表は `--preset cores3-3apps`（実機の表）・`--table`（CSV か 4KB の bin）・省略時はバックアップの 0x8000。
- 像の切り出し: 各 app 区画の先頭から `image.h` と同じ規則で長さを求める。像でない（空の）区画は置かない。
- 新しい表: nvs・otadata・coredump は今の位置・大きさのまま。launcher（factory）を 0x10000 に 0x2C0000（`--launcher-size`）。アプリは 0x2D0000 から **64KB 境界で詰めて**置く。大きさは `(像 + 25%)` を 64KB へ切り上げ（`ptable::sizeFor` と同じ）、かつ像の後ろに 4KB（名乗りの種）。名前は ota_0… に振り直す。表は ptable と同じ規則（MD5 の行つき）で、`--verify-gen` で `gen_esp32part.py` とバイト単位で突き合わせる（host 試験でも確認）。
- 64KB 境界ならどこでも動く根拠: ESP32 のアプリの像は位置に依らない。セグメントは仮想アドレスで持ち、ブートローダーが区画の先頭から MMU（64KB ページ）で IROM/DROM を写す。`elf2image` は「ファイル内の位置 mod 64KB ＝ 仮想アドレス mod 64KB」に並べるので、区画の先頭が 64KB 境界ならどの境界でも同じ写し方になる。`gen_esp32part.py` も app 区画に 0x10000 の境界を強制する。像の SHA-256・検査値は中身だけにかかり位置を含まない（フラッシュ暗号・セキュアブートは使っていない）。例外は、アプリが区画の絶対位置を直書きしている場合（ソースの無いコンパニオンは実機で起動して確かめる）。
- 台帳への名乗り: nvs には書かない。各アプリの区画の最後の 4KB に `CDID1|<id>|<版>\n` の種（`seed_<面>.bin`）を置き、ランチャーが最初の起動で台帳に名乗りが無い区画のこの 4KB を読んで `p<offset>` に写し、読んだら消す（`readSeed`）。`--app app0=companion:0.3.0` で指定する（`--preset cores3-3apps` は companion・splashbox・chaoswatch を版 0 で）。Arduino のアプリは `esp_app_desc` の名前・版が全部同じ値（版は IDF の版）なので、像からの推定はできない。アプリが `begin()` を呼べば、種が無くても同じ名乗りが自動で揃う。
- 出力: 用意するファイル（`--out`）と esptool の命令の一覧（読む → otadata を消す → アプリの領域を消す → 書く（アプリ → 種 → ランチャー → 区画表の順）→ 戻す）。nvs には書かない・otadata は消す命令だけ。

### 14.7 host 試験
`test_cores3_ui`（320×240 の配置）・`test_cores3_tool`（道具の表と配置: 今の 3 面の表の合成バックアップから、重なりなし・64KB 境界・範囲・ptable.h と作り直して同一・gen_esp32part.py と一致・像が 1 バイトも変わらない）・`test_sdcat`（SD の決まり）・既存の `test_ptable`・`test_ui`。実行: `cmake -S test -B build/test && cmake --build build/test && ctest --test-dir build/test --output-on-failure`。

### 14.8 実機で確かめる手順（USB は持ち主が扱う）
1. 全体のバックアップを新しく取る（今の 3 面。道具の入力）: `esptool --chip esp32s3 -p <PORT> -b 921600 read_flash 0 0x1000000 cores3-now.bin`。
2. `python3 tools/cores3_install.py --backup cores3-now.bin --preset cores3-3apps --launcher .pio/build/cores3/firmware.bin --out OUT --port <PORT> --verify-gen`。表・配置・命令を読む。
3. 道具が出した命令を上から実行（otadata を消す → アプリの領域を消す → 書く。区画表は最後）。
4. 起動 → ランチャー。一覧にコンパニオン・SplashBox・ChaosWatch が名乗りつきで出ること。タッチの帯・行のタップ・なぞり・減光を確かめる。
5. SD: `/apps/<id>/app.bin`・`app.json` を置く。メニュー › SD を読み直す → 一覧に SD の行。入れて起動 → 同じなら写さずに起動・違えば写す。写した後・SD を抜いた後も画面が更新されること（SPI の取り合い）。シリアル（115200）の `sd`・`slots`・`ledger`・`pt` が使える。
6. 戻る: ChaosWatch・SplashBox（新しい shim）→ リセットでランチャーへ戻ること。コンパニオン → 「戻れないアプリです」の確認が出て、起動後は USB の手順（otadata を消す）でしか戻れないこと。
戻し方: `esptool … write_flash 0 cores3-now.bin`（手順 1 のバックアップ全体）。ランチャーが動かないだけなら `esptool … erase_region 0xe000 0x2000`（otadata を消す＝ factory）。USB の書き込みモードは CoreS3 のリセットボタンの長押し。

## 15. CoreS3 の SD を正本にする（2026-12-06）: SD への書き込み 3 経路・LRU・更新あり

依頼: 「SD に USB や Wi-Fi から書き込めるようにして、そこからアプリを読み込む形にしたい。アプリをいっぱい増やしたい」「USB より Wi-Fi が速ければ併用して高速化」。14 章の SD の保管庫（`/apps/<id>/`）はそのまま土台にする。

### 15.1 SD が正本・面はキャッシュ
- アプリは `/apps/<id>/app.bin` と `app.json`（`{"name","version","sha256"}` に任意の `"description"`（1 行）と `"icon"`（32×32 の RGB565 をリトルエンディアンで 2048 バイト並べ、base64。ちょうど 2048 バイトでなければ無視）。
- 一覧（アプリ）に左にアイコン（無ければ頭文字）・名前・状態を出す。状態: **面にある**（緑）／**SD だけ**（水色）／**更新あり**（橙。SD の版が面の版と違う＝新しい）／目録の更新あり（Wi-Fi の目録・従来どおり）。
- 更新あり: 面に入れたときの sha256 を台帳 `h<offset>` に残し、SD の sha256 と比べる（`sdcat::needsUpdate`。どちらかが無ければ版の文字列で SD の方が新しいときだけ）。**起動の操作（一覧から・電源投入の自動起動）で SD の新しい版を入れ替えてから起動**する。
- 選ぶと、同じ sha256 の像が面にあれば写さず起動、無ければ SD から面へ入れる（14.3 のとおり。sha256 を照合してからフラッシュに触る）。
- **面が足りないとき（LRU）**: 台帳 `u<offset>`（起動・入れたときの通し番号 `seq`）で最後に使った順を持ち、**SD に元があるアプリの区画だけ**を古い順に、入る所まで最小限空ける（`src/applru.h`・host 試験 `test_applru`）。SD に元が無い（ソースの無いコンパニオンなど）アプリは動かさない。空けた名前は結果の画面に出す。区画表の作り直しは既存の `ptable`（64KB 境界・最大 16 面・md5 行）のまま、nvs・otadata・ランチャー・coredump は動かさない。台帳の既存のキー（`p<offset>`・`O_<id>`・`lastoff`・`pend`・`res`）は互換のまま、`h<offset>`・`u<offset>`・`seq` を足した。
- 注意: 空ける区画のうち、新しい像の書き先に重なるものは書き始めで壊れる（失敗しても元の表のまま・SD から戻せる）。

- **詳細は「起動 1 つ・アップデート 1 つ・常に最新だけ」（2026-12-09・0.5.2・利用者の決定）**: 目録から新しい版（例 ChaosHead 0.4.2）を入れても SD の写しは古いまま残り、`needsUpdate` が sha の違いだけで「SD の新しい版」と見たため、「起動」も「SD から起動」も SD の古い版（0.4.0）で区画を上書きし、素材（0.4.2）と合わずに止まった（実機 CoreS3）。古い版へ戻す道は要らないので、詳細は次の 2 つだけにした（「SD から起動」「前の版で起動」は詳細から外した。USB シリアルの `boot`/`install` は残す）。判断は純粋な関数 `src/updplan.h`（host 試験 `test_updplan`・版 4 通り×3 つの置き場×カード有無×sha 同異の全組み合わせで「古い版へ戻す結果が出ない」を確かめる）。版の比べ方は `sdcat::cmpVer`、同じ版で sha が違うときは SD を新しいとみなす（作り直し）。`sdcat::needsUpdate` は SD の版が古ければ入れ替えない。
  - **起動** = 手元にある最新で起動（通信しない）。SD の写しが新しい（`needsUpdate`）か、本体に無く SD にだけある → SD から本体へ写して起動（`sdBoot`）。それ以外は本体をそのまま起動。**SD の写しが古くても起動では SD を書かない**（起動を遅くしない）。電源投入の自動起動も同じ決まり。
  - **アップデート** = 最新の版 L（目録・本体・SD の写しのうち最新）より古い物だけを新しくする。(a) 本体が古い・無い: L が目録なら目録から入れる（`runInstall`。CoreS3 は続けて素材の同期を尋ねる）。L が SD なら SD から本体へ写す（起動はしない）。目録と SD が同じ版なら通信しない SD を使う。(b) CoreS3 で SD の写しが L より古い・無い（カードが入っているときだけ）: **本体の像を SD の `/apps/<id>/app.bin` へ書き、`app.json` の `version`・`sha256` を書き直す**（`name`・`description`・`icon`・`color` は残す）。(a) の後に (b) が要るときは続けて行う（目録から入れた直後に SD の写しも新しくする。**入れるのに失敗したら SD は触らない**）。何も古くなければ押せず「最新版です」（素材の同期が要るときだけは押せて、素材を取り込む）。
  - **SD の写しの書き方**（`writeSdCopy`）: 空きを確かめる（像 + 256KB）→ `app.bin.part` へ 16KB ずつ本体から読んで書き、sha256 を数える（描画は 0.5 秒ごと・SD のロックの外）→ 読み戻して sha256 を照合 → `app.json.part` を書く → `app.bin` → `app.json` の順に改名。失敗（空き不足・書き損じ・照合の不一致）は一時名を消して元の SD の中身を変えず、結果の画面に理由を出す。成功したら台帳の sha256（`h<offset>`）を同じ値にそろえる（次から「SD が新しい」と見ない）。区画表を書き直して再起動する入れ方のときは、台帳 `wsd` に印を残し、再起動後に SD の写しを書く。改名の間で電源が切れても、版の古い `app.json` は「本体が新しい」と読まれ、古い写しで本体を上書きしない。
  - 見出しの 2 行目は「新しい版 v…（目録／SD）」（本体より新しい版があるとき）か「最新です」。目録をまだ読んでいないときは「配信されていません」ではなく「目録未取得」。

### 15.2 USB の方式の調べ（実装の前の調査）— **USB ストレージは 2026-12-06 に廃止（16 章）。調べの記録として残す**
MSC（USB ストレージ）は TinyUSB で USB-OTG を使う。今のランチャーとアプリは `ARDUINO_USB_MODE=1`（USB-Serial-JTAG の CDC。書き込み・シリアルが使える）。同じ USB の口で、ESP32-S3 は **PHY を USB-Serial-JTAG と USB-OTG のどちらかへ切り替える**。調べたこと:
- 手元の arduino-esp32 3.3.13（`~/.platformio/packages/framework-arduinoespressif32`）: `cores/esp32/main.cpp:113` は `!ARDUINO_USB_MODE` のときだけ起動で TinyUSB を始める。つまり `USB_MODE=1` でも、`USB.begin()` を呼べば実行中に OTG へ切り替わる（`USBMSC.h` は `CONFIG_TINYUSB_MSC_ENABLED` が条件で、pioarduino の esp32s3 の sdkconfig は `=y`）。`esp32-hal-tinyusb.c:590` の `usb_switch_to_cdc_jtag()`（OTG を止めて RTC_CNTL_USB_CONF の PHY 選択を戻し、バスをリセットして JTAG へ戻す）は **static で、`RESTART_BOOTLOADER` の再起動の前にだけ呼ばれる**（同 :700-703）。
- 出典（Web・読むだけ）: ① esp-idf#9826 の再現（https://github.com/johnboiles/esp32-tinyusb-reset-bug）: TinyUSB を使った後は **再起動しても USB-Serial-JTAG が戻らない**。直すには TinyUSB を外して PHY を作り直す（`usb_new_phy(.controller = USB_PHY_CTRL_SERIAL_JTAG)`）。② arduino-esp32#10857（https://github.com/espressif/arduino-esp32/issues/10857）: `USB.begin()` の後は `ESP.restart()` では USB が戻らず、電源の入れ直しかリセットが要る。回避は `usb_switch_to_cdc_jtag()` を再起動の前に呼ぶこと。メンテナーは 3.3.1 以降で直ったと言うが、報告者の確認は無いまま閉じている。③ esp32.com のスレッド（https://esp32.com/viewtopic.php?p=96332 ほか）は、MSC を初期化すると口が OTG になり JTAG は見えなくなる、という説明（本文は閲覧側の制限で全部は読めず、検索結果の要約）。④ M5Stack（https://docs.m5stack.com/en/core/cores3）: CoreS3 の書き込みモードは**リセットボタンを緑の LED が点くまで長押し**。CoreS3 の資料の build_flags は `ARDUINO_USB_MODE=1`。
- 3 つの案の判断:
  1. **(i) ランチャーを OTG で作る**（`USB_MODE=0`）: アプリ（JTAG の CDC）を起動したとき PHY が OTG のまま残る危険がある（上の ①②。RTC 側の選択は再起動で戻らない）。アプリの USB が全部壊れるので**採らない**。
  2. **(ii) OTG のランチャーで esptool の自動リセット**: OTG の CDC は DTR/RTS で書き込みモードへ入れない。書き込みは毎回リセット長押しになる。**採らない**。
  3. **(iii) 採用**: ランチャーは JTAG のまま。メニューの「USB ストレージ」を選んだ間**だけ**実行中に `USB.begin()` で OTG へ切り替え（別のファームではなく同じ像の中のモード）、終了（PC の取り外し・画面の戻る）で `usb_switch_to_cdc_jtag()` と同じ手順（`usbmsc.h` の `finishAndRestart`。static で呼べないので写した）で PHY を戻して再起動する。普段は今までと同じ JTAG なので、書き込み・シリアル・アプリは影響を受けない。
- **未確認（実機で確かめる）**: 終了後に USB-Serial-JTAG が戻るか（戻らないときの逃げ道はリセットの長押し。電源が入り直り、RTC の選択も初期に戻る見込み）、Windows・macOS・Linux での認識、SD の書き込み速度、取り外し（イジェクト）の検知。**USB ストレージを使わなくても Wi-Fi・USB シリアルで足りる**ので、使う前に確認の画面を挟んである。

### 15.3 USB シリアルの転送命令（`src/sdremote.h`）
1 行の命令（115200・改行区切り）。パスは `xfer::okPath`（`..`・`\`・`//`・制御文字・`.tmp` 終わりを拒否・120 文字まで・SD の外へ出ない）。
| 命令 | 応答 |
|---|---|
| `caps` | `OK xfer 1 block=16384 window=2` |
| `ls [-r] <dir>` | `D <path>` / `F <path> <size>` の行 → `END`（無ければ `ERR notdir`） |
| `put <path> <size> <crc32>` | `READY <block> <window>` → PC は block バイトずつ流す（**応答を待たず window 個まで先送り**）。1 ブロック書くごとに `.` → 全部届いたら CRC32 を照合し `.tmp` を置き換え → `OK <size> <crc32>`（失敗は `ERR path|size|sd|open|timeout|write|crc|rename`） |
| `get <path>` | `DATA <size>` + 生のバイト列 + `\nOK <crc32>` |
| `sha <path>` | `OK <size> <sha256>` |
| `rm <path>` | `OK`（フォルダは中身ごと） |
| `mkdir <path>` | `OK` |
| `install <id>` | SD から面へ入れる（`INSTALLING` → `OK installed …` / `ERR …`。区画表を作り直すときは再起動する） |
| `boot <id>` | `OK booting` → 起動 |
- 速さの工夫: ブロック 16KB（ChaosHead の sdput は 4KB・応答待ち・CRC はビット演算で約 180KB/s だった）・窓 2・CRC32 は 256 要素の表引き・受信リングを 24KB（`Serial.setRxBufferSize`）・put の間は CPU を 240MHz・SD へは 16KB ずつまとめて書く。
- 既存の `help|slots|pt|ledger|wifi|sd|diag|erase` はそのまま。

### 15.4 Wi-Fi 転送（`src/sdweb.cpp`・`sdweb_page.h`）— **2026-12-06 に廃止（16 章）。以下は記録**
メニューの「Wi-Fi 転送」（Wi-Fi は既存の設定を使う）。画面に住所（`http://<IP>/`）と**6 桁の暗証番号**（起動ごとの乱数）・今の転送・受け取った件数を出す。別のタスクの HTTP サーバー（ポート 80）で、**この間も USB シリアルの命令が使える（併用）**。画面と SD は同じ SPI バスなので `sdlock.h` のロックで直列にする（SD はブロックごとに取って放す）。
- 認証: ヘッダ `X-PIN`（ブラウザのダウンロードだけ `?pin=`）。5 回違うと 60 秒受け付けない。`GET /` と `GET /api/ping` だけ暗証番号なし。
- API: `GET /api/ls?path=` `GET /api/apps` `PUT /api/sd/<path>`（Content-Length 必須・任意の `X-CRC32`・`.tmp` → 照合 → 置き換え・受信は 16KB ずつ溜めてまとめて書く）`GET /api/sd/<path>` `DELETE /api/sd/<path>` `POST /api/mkdir?path=` `POST /api/register/<id>?name=&version=&description=`（機器が `/apps/<id>/app.bin` の sha256 を数えて `app.json` を作る・更新する。icon は残す）。curl: `curl -H "X-PIN: 123456" -T app.bin http://<IP>/api/sd/apps/demo/app.bin`。
- ブラウザ用の 1 ページ: 一覧・移動・アップロード（複数・フォルダごと）・削除・フォルダ作成・アプリの登録（bin を選ぶと送って `register`）。
- 終了（戻る）でサーバーを止め、Wi-Fi を切り、SD を読み直す。

### 15.5 PC 側の道具 `tools/sdctl.py`
USB シリアルだけで使う（`--port`・省略時は Espressif の USB が 1 つだけならそれ。中継の `socket://…` も可。pyserial が要る。USB を開くとき DTR/RTS を動かさない）。Wi-Fi の経路（`--via`・`--host`・`--pin`・併用）は 2026-12-06 に外した（16 章）。
- `ls [-r] <dir>`・`put <local> <sd>`・`get`・`sha`・`rm`・`mkdir`・`apps`・`install <id>`・`boot <id>`。
- `push-app <id> <firmware.bin> --name N --version V [--description D] [--icon icon.png] [--install]`: `app.bin` を送ってから sha256 入りの `app.json` を置く（`--install` は面へ入れるところまで）。
- `sync <手元のフォルダ> <SD のフォルダ> [--delete-extra] [--verify] [--dry-run] [--last 相対パス…]`: SD 側の `<SD のフォルダ>/.sha256sum`（sha256 の台帳）と一覧のサイズで差分だけ送る。例: ChaosHead の素材は `sdctl.py sync .runtime/sd/ChaosHead /ChaosHead`。アプリのデータの置き場は SD の中のアプリ自身のフォルダ（ランチャーは関与しない）。
- `bench [--size N]`: put・get を MB/s で出す（`/.bench/` に置いて消す）。

### 15.6 host 試験・ビルド
`test_xfer`（パスの検査・CRC32・put の引数。URL・HTTP・暗証番号の試験は 2026-12-06 に機能と一緒に外した）・`test_applru`（LRU の選び方）・`test_sdcat`（更新あり・アイコン・版の比較）を追加。`pio run -e cores3 -e stopwatch` は両方通る。

### 15.7 実機で確かめる手順（USB は持ち主が扱う）
1. 書き込みは cores3_install.py の手順のまま（`-t upload` はしない）。ランチャー面 0x2C0000 に収まる（firmware.bin はビルドの出力を見る）。
2. SD に `/apps/<id>/app.bin`・`app.json` を置く（`sdctl.py push-app`）。一覧に「SD だけ」→ 入れて起動 → 「面にある」。SD の版を変えて再度 push → 「更新あり」→ 起動で入れ替わる。
3. 面を埋めて、SD 元ありのアプリを入れる → 一番古いものが空く（結果の画面に名前）。コンパニオンは空かない。
4. USB シリアル: `sdctl.py bench --port …`・`sync`。

### 15.8 実機での確認（CoreS3・2026-12-06）
Wi-Fi 転送・併用・USB ストレージの行は、16 章で廃止する前の記録。
書いたのはランチャーの面（0x10000）だけ。区画表・nvs・アプリの面は変えていない（書く前に 16MB 全体を控えた）。
| 確かめたこと | 結果 |
|---|---|
| 起動・SD の認識・4 つの面の名乗り | 可（`slots` に companion・splashbox・chaoswatch・chaoshead、`sd` に apps=1） |
| USB シリアルの put/get（64KB・2MB・4MB、CRC と中身の一致） | 可。put 約 0.24 MB/s、get 約 0.20 MB/s（USB-Serial-JTAG の上限に近い） |
| `push-app` → 一覧に SD のアプリ（版・sha256） | 可 |
| `install`: 同じ像は写さない／違う像は面へ入れ替え | 可（`installed (same)`／`installed … (in place)`、面の img と ver が変わった） |
| 電源投入の自動起動での入れ替え・LRU で面を空ける | 未（LRU は host 試験だけ。空きが 7MB あり、実機で埋める試験はしていない） |
| Wi-Fi 転送（4MB） | 可。put 約 0.52〜0.54 MB/s・get 約 0.61〜0.66 MB/s（USB の約 2.2 倍） |
| USB と Wi-Fi の併用 | 動くが遅い: 合計 0.36〜0.38 MB/s（Wi-Fi 単独より遅い。同じ SD と SPI バスを取り合うため）。`--via auto` は試し送りで Wi-Fi 単独を選んだ |
| `sync --via auto --verify`（12 ファイル 12.6MB） | 可。Wi-Fi で 0.46 MB/s・失敗 0。2 回目は差分 0 件 |
| USB ストレージ | 未（終了後に USB が戻らないときはリセットの長押しが要るため、持ち主の手元で確かめる） |

実機で見た注意:
- **Wi-Fi 転送を始めると USB の口がつなぎ直される**（ttyACM の番号が変わることがある）。開いていた口は切れるので、USB と併用するときは中継（口を開いたまま保つもの）を開き直す。`sdctl.py --port socket://…` は中継経由で使える。原因は未特定（Wi-Fi の開始か CPU の速さの切り替えの近く）。
- **USB の口を開くと再起動することがあり、Wi-Fi 転送の画面が終わる**。併用は「中継で口を開いておく → Wi-Fi 転送を始める → 中継を開き直す」の順にする。

実機で見つけて直したこと:
- **受信の入れ物が先送りより小さかった**: `kRxBuffer` が 24KB（kBlock×(kWindow−1)＋余裕）で、窓 2（32KB）の 2 つ目がこぼれ、put が `ERR timeout`。kBlock×kWindow＋8KB にした。
- **PC 側の get が 10 秒で打ち切っていた**: 約 0.2MB/s なので 2MB を超えると欠ける。途切れ（10 秒）で打ち切るようにした。
- **起動中に書くと USB の口が詰まる**: CoreS3 は口を開くと再起動することがあり（`rst:0x15 USB_UART_CHIP_RESET`）、起動の終わり（約 4 秒）より前に書くと、以後の書き込みがすべて時間切れになり、機器のリセット（esptool の hard-reset）まで戻らない。`sdctl.py` は起動の出力が静まるまで（再起動の記録から 5 秒・何も出ないときも 5 秒）書かない。

## 16. 機器の上の設定・Wi-Fi 転送・USB ストレージの廃止（2026-12-06）

利用者の依頼（2026-12-06）: 「ランチャーは Wi-Fi とか USB 設定とかのファイル転送機能、設定は今回不要になると思うので、不要であれば消して」。同じ日に ControlDeck に「USB でつないで登録」（`backend/app/companion/usb.py`。ランチャーへ USB シリアルで `prov {json}`・`prov test` を送り、Wi-Fi・住所・鍵を書く）ができたため、機器の上で設定・転送する道は要らなくなった。

### 16.1 消したもの
| 消したもの | 代わり |
|---|---|
| キャプティブの設定ページ（`src/portal.{h,cpp}`・メニューの「Wi-Fi・組み付け」・アクセスポイント）と、6 桁の番号での組み付け（`ctl::pair`） | ControlDeck の 設定 › コンパニオン機器 › USB でつないで登録（`prov`）。メニューの「設定（Wi-Fi・ControlDeck）」は案内と、今の Wi-Fi 名・住所・組み付けの有無を**読むだけ**で出す |
| Wi-Fi 転送（`src/sdweb.{h,cpp}`・`sdweb_page.h`・メニュー・HTTP の部品 `xfer::urlDecode` など・暗証番号） | USB シリアルの SD 転送（`sdremote.h`・`sdctl.py`） |
| USB ストレージ（`src/usbmsc.h`・メニュー・確認の画面・`sdstore::unmount`） | 同上 |
| `tools/sdctl.py` の Wi-Fi 経路（`--via`・`--host`・`--pin`・`--http-port`・併用の自動選択） | USB だけ |

### 16.2 残したもの（理由）
- USB シリアルの命令（`ver`・`slots`・`pt`・`ledger`・`wifi`・`sd`・`diag`・`erase`・`install`・`boot`・`prov`・`prov test`）と SD への USB シリアル転送（`sdremote.h`＋`sdctl.py`）: ControlDeck の登録と、開発の道具が使う。
- Wi-Fi での目録の取得・アプリの入れる／更新・時刻合わせ・診断の送信: ControlDeck からアプリを落とすのに要る（Wi-Fi の設定値は `prov` で入る）。
- SD のライブラリ（CoreS3）・`sdlock.h`（今は主のループだけが SD に触るが、ロックは安く、別のタスクを足しても壊れないように残す）。

### 16.3 失うもの
- SD への書き込みの速さ: Wi-Fi 転送は USB の約 2.2 倍（15.8: 約 0.53 MB/s 対 約 0.24 MB/s）だった。大きな素材（例: ChaosHead の 90MB）を送るときは時間がかかる（USB で約 6〜7 分）。要るようになったら、機器の上の HTTP ではなく ControlDeck から配る形で考える。
- PC につながない設定（スマホだけで Wi-Fi を入れる）: できなくなった。設定は ControlDeck の PC へ USB でつなぐ。ControlDeck を使わない人は、シリアルの端末から `prov {"ssid":"…","pass":"…","url":"…","key":"…"}` を打てばよい。


### 16.4 大きさの変化（`pio run` の表示・firmware.bin）
| env | Flash（使用） | RAM（静的） | firmware.bin |
|---|---|---|---|
| cores3 | 2,553,163 → 2,415,431 B（−137,732） | 133,804 → 100,292 B（−33,512） | 2,599,168 → 2,455,584 B（−143,584） |
| stopwatch | 2,431,431 → 2,387,883 B（−43,548） | 79,720 → 79,112 B（−608） | 2,474,896 → 2,427,376 B（−47,520） |

StopWatch は Wi-Fi 転送・USB ストレージを持っていなかったので、減ったのは設定ページの分だけ。

## 17. 目録からの「その場で起動」と素材の取り寄せ（計画・2026-12-07）

StopWatch と CoreS3 で共通の「正本（目録・SD）と面（キャッシュ）」の形、目録からその場で起動する流れ、素材を取り寄せる shim の口は [streaming.md](streaming.md) に書いた。ランチャーは `bootSlot()` で起動の直前に NVS `cdenv`（環境）を書く（`store.h` の `envstore::publish`。app-guide.md 4.2）。

## 18. アイコン式のホームと文言の表（2026-12-07・ランチャー 0.4.0）

依頼: 「味気ないから、アイコン表示に。Watch と CoreS3 向けに UI/UX をかっこよく、使いやすく。『もどれます』のような怪しい日本語を直す」。
**変えたのは画面と操作だけ**。区画表の書き換え・電池の条件・照合・LRU・NVS（`cdlaunch`・`cdenv`）・shim との約束・USB シリアルの応答は変えていない。13.1・14.1 の「アプリの一覧（行のリスト）」は、この章のホームに置き換わった（詳細・メニュー・診断・確認・結果は行のリストのまま。配置の数値も同じ）。

### 18.1 部品の分け方

| ファイル | 役目 | host 試験 |
|---|---|---|
| `src/draw.h` | 描く層。`lgfx::LGFX_Sprite` へ描くだけで、機器の状態は読まない（`View`・`Status`・`Home` を受け取る） | `tools/uishot --check`（ctest `uishot_check`） |
| `src/ui.h` | 配置と当たり判定（行のリスト・帯に加えて、カルーセル `carousel*`・格子 `grid*`・なぞりの向き） | `test_ui`・`test_cores3_ui`・`test_home` |
| `src/icon.h` | アイコンの色（id → 12 色の見本）・頭文字・状態の印 | `test_icon` |
| `src/strings.h` | 画面の文言の表（1 か所）。`%s`・`%d` は main.cpp の `tf()` で埋める | `uishot --check`（font に無い字） |
| `src/main.cpp` | 機器の状態を集めて `View` を作る・画面の流れ・入力の処理 | — |
| `tools/uishot` | `draw.h` を M5GFX のスプライトで host で動かし、全画面を PNG にする（実機と同じ font・同じ描画） | — |

### 18.2 StopWatch（466×466 の丸）

- 流れ: **時計（待ち受け）→ ホーム（カルーセル）→ 詳細・メニュー**。時計は従来どおり（時刻・日付・電池）で、縁の輪が電池の残り。
- ホーム: 選択中のアプリが中央で大きく（直径 128）、左右の隣（76）・その外（48）が小さく下がって並ぶ。下に名前（28px）と状態の 1 行（20px）、位置の印。最後のタイルは歯車（メニュー）。上に時刻と電池。
- 選択を動かすと 170ms で滑る（ease-out。動きの途中も入力を受け、続きから滑る）。端では回り込む（回り込みは滑らせない）。
- 決定（開く）のとき、短く振動する（`M5.Power.setVibration` を 18ms。待つ処理の前に必ず止める。無い個体では何もしない）。
- 下の端の手がかりは、スイッチの色の丸と役目（「● 次へ ● 開く」「長押し ● 前へ ● 時計」）。

| 操作 | 時計 | ホーム | 詳細・メニューなど |
|---|---|---|---|
| 黄 短押し | 次の行 | 次のアプリ | 次の行 |
| 黄 長押し（繰り返す） | 前の行 | 前のアプリ | 前の行 |
| 青 短押し | 決定 | 開く（アプリ → 詳細・歯車 → メニュー） | 決定 |
| 青 長押し | — | 時計へ | 戻る |
| タップ | 行 → 決定・それ以外 → ホーム | 中央のアイコン・名前 → 開く／隣のアイコン → そこへ動く／上の時刻 → 時計へ | 行 → 決定 |
| なぞり | — | 横（縦でも）64px で 1 つ送る | 縦 64px で 1 行送る |

### 18.3 CoreS3（320×240）

- 流れ: **ホーム（格子）→ 詳細・メニュー**。時計の面は無くした（最初の画面がホーム。時刻・日付・電池は上の帯。`board::kHasClockFace`）。
- ホーム: 上の帯 26px・**3 列 × 2 行の格子（タイルの当たり 104×90）**・下の帯 34px（ページの印と前後の三角。1 ページなら空きの表示）。アイコンは 56px の角丸、下に名前（16px）。最後のタイルは歯車（メニュー）。
- ホームには下の 4 つのボタンの帯は無い（`reader.barOn = false`）。詳細・メニューなどは従来どおり、行のリスト＋帯（前へ・次へ・決定・戻る）。
- 起こしたとき（消灯からの復帰）にホームなら、SD を読み直す（以前は時計 → 一覧のときに読んでいた）。

| 操作 | ホーム | 詳細・メニューなど |
|---|---|---|
| タップ | アイコン → 開く（押した手応えを 1 コマ出す）／下の帯の左右 → 前後のページ | 行 → 決定／帯のボタン |
| なぞり | 横（縦でも）で 1 ページ送る（1 回のなぞりで 1 ページ） | 縦 40px で 1 行送る |

### 18.4 アイコンと状態の印

- 絵（32×32 の RGB565）があれば引き伸ばして角を丸める。無ければ、id から決まる色のグラデーションに名前の頭文字。出どころの順: SD の `app.json` の `icon`／`color` → 目録の `icon`／`color`（どちらも任意。作り方は app-guide.md 5.1）。
- 大きい頭文字は 28px の字をなめらかに引き伸ばして描く（40px 以上の日本語 font は 1 つ 300KB 以上あり、像に入れない）。
- 印（四隅）: 右上 = 橙の上矢印（アップデートあり）／赤の「!」（前回の起動に失敗・ランチャーの更新が必要）、右下 = 下矢印（未インストール。色も沈める）、左下 = 「SD」（SD カードにある）、左上 = 緑の三角（前回起動した）。
- 目録の絵は取り直すまで RAM にだけある（NVS には置かない）。目録を取っていない間、SD に無いアプリは色と頭文字で出る。

### 18.5 文言

- `src/strings.h` の 1 か所。決まり: 短く・ふつうの言い方・「です／ます」でそろえる・内部の語（面・区画・目録・組み付け・住所）を出さない（インストール・アップデート・アプリ一覧・登録・アドレス）。
- `›` は `lgfxJapanGothicP` に無く、実機で □ になっていた（設定の案内・空のときの案内）。`>` に直し、`uishot --check` が font に無い字を見つけるようにした。
- 小さい画面で行が切れる文は、短い形を別に持つ（`…ShortFmt`）。折り返しは、句読点を行の頭に置かない・英数字の語の途中で折らない。

### 18.6 大きさと描く時間

- 像（firmware.bin）: StopWatch 2,463,168 バイト・CoreS3 2,489,744 バイト（上限 2,883,584）。font は増やしていない。
- **host の時間は実機の時間を表さない。** 2026-12-08 の CoreS3 実測で、host では 28µs のホームが実機では compose 135ms・push 31ms だった（4800 倍）。**描く時間は必ず実機の `perf` で測る。** `uishot --bench` は時間の代わりに「1 コマの仕事の量」を出す（前後の比べ用）。
- **実測で分かった原因（CoreS3・80MHz）: PSRAM のスプライトへの書き込みそのものが遅い。** 320×240 の塗りつぶしだけで 37ms（約 4MB/s）、56px のアイコン 1 つを作り置きから写すだけで 5ms（直に描くのと同じ）、16px の 1 行に 9ms。font を flash からたどる時間は主因ではなかった（RAM の font 9.3ms・flash の font 10.4ms）。最初の見立て（font）は外れで、font の作り置きだけを入れた版はほぼ速くならなかった（compose 123〜128ms）。
- 対策（`src/main.cpp`・`src/draw.h`・`src/fastfont.h`）:
  - **CoreS3 は、内蔵 RAM の帯 1 本に帯ごとに描く**（`board::kStripRender`・`paint`）。内蔵 RAM に全画面（150KB）は置けないので、320×80（51KB）の帯を 1 本だけ持ち、画面を上から 3 本に分けて「同じ描画をもう一度走らせて → 送る」。`cv` は全画面の大きさのまま、切り抜きを帯に合わせ、メモリの先頭を帯の分だけずらす（帯の外へは切り抜きで書かれない）。一部だけ直すとき（押した手応え・分の変わり目・選択の移動・下の帯・進み具合）も、その範囲を含む帯だけ同じように描いて送る。前の絵は持たない。帯を確保できなければ、PSRAM の全画面のスプライトへ落ちる。
  - **StopWatch は、PSRAM の全画面のスプライトのまま、変わった所だけ描いて送る**（466×466 は帯では回数が多い。実測してから決める）。ホームの滑りの途中はアイコンの帯だけ（`draw::Part`・`renderHome`）、分の変わり目は上の帯だけ、一覧・時計の選択の移動は 2 行だけ（`renderMove`）、進み具合・自動起動の前の画面は輪の伸びた分と数字だけ（`draw::Dirty`）。スプライトに別の画面が載っているとき・知らせを消した直後は、必ず全部描く（`draw::shown()`・`fullNext`）。
  - **描く間だけ CPU を 240MHz に上げ、終わったら 80MHz に戻す**（`cpuFast`・`cpuSlow`。2026-12-08 司令塔の判断）。上げるのは描画の入口、戻すのは `loop()` の先頭（滑りの途中は戻さない）と `showProgress` の終わり（その後の Wi-Fi・書き込みは 80MHz）。止まっている間は 80MHz。
  - アイコンは 1 回だけ小さなスプライトへ描いて持つ（`draw::cachedTile`。PSRAM）。カルーセルは 3 段（128・76・48）で持ち、手の空いたコマで先に作る（`draw::warmCarousel`）。
  - font は使った字だけ内蔵 RAM に写す（`fastfont.h`。全画面を描いた後で約 35KB・上限 約 45KB・空きが 64KB を切ったら増やさない）。主因ではなかったが、flash をたどらない分は軽い。
  - 輪は自前で描く（`draw::ring`。行ごとの横線・伸びた分だけ描ける）。
  - `uishot --check` が 1 画素ずつ確かめる: 帯ごとに描いた絵＝全画面へ 1 回で描いた絵（帯の外へ書いていないことも）／部分だけ描いたコマ＝全部描いたコマ／RAM の font ＝元の font。
- CoreS3 は全画面を送るだけで 31ms かかる（SPI の速さ）。全部描き直すコマは 31ms ＋ 描く時間（3 本分）になる。
- `perf`（USB シリアル）の読み方（240MHz に上げて測る）:
  - `perf screen=… compose_us push_us frame_us cpu_mhz strip`: 全部描き直すコマ。compose = 描くだけ・push = 送るだけ・frame = 実際の 1 コマ（`render`）。strip = 帯の行数（0 は全画面のスプライト）。
  - `perf cpu up_us down_us compose_80mhz_us`: 80⇔240MHz の切り替えの時間と、80MHz のままで描いたときの compose。
  - `perf parts fill_us icon_cached_us icon_direct_us text_ram_us text_flash_us text_width_us`: 内訳（帯ごとの方式では帯 1 本の中で測る）。
  - `perf work …`: 1 コマの字の数・flash をたどった回数・アイコンを描き直した数（温まった後は 0）・RAM の使用量・内蔵 RAM の空き。
  - `perf slide`（StopWatch のホーム）・`perf press`（CoreS3 のホーム）・`perf minute`・`perf move`（一覧・時計）・`perf progress`: 部分だけ描き直すコマ（実際の描画の関数を呼ぶ）。操作の途中の 1 コマの時間はこちら。

### 18.7 実機で確かめること

`perf`（時計・ホーム・詳細）／カルーセルの滑り（引っかかり・コマ数）／振動の強さと長さ／丸の縁の輪と字の重なり／格子のタップの当たりと横のなぞり／SD の絵の色（RGB565 のバイト順）／減光・消灯からの復帰／インストール・削除・SD から起動が以前と同じに動くこと。


## 19. ランチャー自身の Wi-Fi 更新（自己更新・2026-12-08）

利用者の依頼「M5BootLoader は Wi-Fi で更新できるようにならないか？」。これまでランチャー（factory の面。StopWatch 0x20000・CoreS3 0x10000・大きさ 0x2C0000）の更新は USB の esptool だけだった。
部品: 判断は `src/selfupd.h`（純粋・host 試験 `test/test_selfupd.cpp`）、flash・otadata・NVS を触る側は `src/main.cpp` の「ランチャー自身のアップデート」、配信の取得は `src/ctl.cpp` の `fetchLauncher`。

### 19.1 方式（写しを経由する）

動いているランチャーは自分の面（factory）を消せない（実行中のコードを消すことになる。ESP-IDF も走っている面への書き込みを危ない書き込みとして止める）。そこで、新しいランチャーをいったんアプリの領域に置き、**そこから起動した新しいランチャーが factory を書く**。

1. **取り寄せ（factory で動く）**: 新しい像を「写しの面」へ取り寄せる。写しの面の場所は、**アプリの導入と同じ `instplan::decide`（id は空・今の面なし）と書く前の関門 `instplan::safe`** で決める（別の決め方を持たない）: 中身の無い面は空きとして数える → 足りなければ（CoreS3）SD に元があるアプリを最後に使った順の古い方から外す → それでも入らなければ「次のどれかを削除すると入ります」の画面（`noSpaceText`）で利用者に選んでもらう。写しは必ず新しい区画。**余裕は 0%**（写しは一時の物なので、bin を 64KB へ切り上げるだけ。`instplan::decide` の `pct`。アプリの導入は 25% のまま）。細切れで入らなければ、先にアプリを詰め直す（13.3。終わったら再起動して、もう一度アップデートを行ってもらう）。外したアプリは更新の後に自動では戻さない（SD から入れ直せる）。結果の画面に外したアプリを出す（NVS `sue`）。取り寄せ・書き込み・sha256 の照合はアプリの導入と同じ `installer::install`（Content-Length の確認・先頭 4KB を最後に書く・読み戻しの照合・見出しの検査・15 秒の受信の時間切れ）。さらに像を照合する（19.3）。足した区画なら区画表に載せて再起動する（アプリの導入と同じ `applyTable`）。
2. **切り替え（factory で動く）**: 写しをもう一度照合し、`esp_ota_set_boot_partition` で起動先を写しにして再起動する（Trial）。
3. **書き込み（写しで動く）**: 新しいランチャーが写しから起動できたら（= 新しい版がこの機器で動くと分かったら）、bootloader に「この像は正常」と知らせ（`esp_ota_mark_app_valid_cancel_rollback`）、factory を消して写しから写し、読み戻して sha256 を照合する（Copy。`installer::Writer` を使う＝先頭 4KB を最後に書くので、書きかけの factory は bootloader の検査で起動されない）。
4. **戻す（写しで動く → factory で動く）**: 記録を Clean にして otadata を消して再起動する。新しい factory が写しを無効にし（先頭 4KB を消す）、足した区画なら区画表から外して再起動する。借りた面は空へ戻すだけ（表は書かない）。結果の画面を出す。

再起動は 4 回（表に載せる・写しへ・factory へ・表から外す）。

2026-12-08 の CoreS3 の実機の試験で、最初の版（空の面を借りるか、すき間に置くだけ）は、アプリで埋まった機器（空き 4.2MB・連続 2MB）で写しを置けず、何も書かずに終わった。導入の直し（0.4.1・`instplan.h`）と同じ部品へ寄せた。

**比べた案**:
- ESP-IDF の bootloader の機能（工場出荷へ戻す GPIO・test の面）: 出荷の bootloader は機能の有無が分からず、bootloader を書き換えると「USB で戻す」しか逃げ道が無い期間ができる（14.4 と同じ理由で採らない）。
- 2 面のランチャー（factory を 2 つ）: ESP-IDF の factory は 1 つ。shim のアプリは otadata を消して factory へ戻るので、戻り先は factory でなければならない。区画表の固定の区画を動かす必要もある。採らない。
- 古いランチャーの写しを経由して新しい像を factory へ直に書く: 新しい版が一度も起動しないまま factory に入る。新しい版を先に写しで起動して確かめる今の方式の方が安全。

### 19.2 記録と、電源が切れたときの続き

記録は NVS `cdlaunch` の `su`（`1|段|写しの開始位置|大きさ|面の大きさ|足した区画か|切り替えの回数|写しの起動の回数|失敗か|sha256|新しい版|前の版`）。**動く前に書く**。起動のたびに `selfupd::early`（setup の最初・画面の部品より前）と `selfupd::decide`（画面を用意した後・区画を読む前）が、記録と「今どこで動いているか（factory・写し）」「写しが表にあって照合が合うか」「factory がもう新しい版か（sha256）」「電池」から続きを決める。

| 電源が切れた所 | 次の起動 | 続き |
|---|---|---|
| 取り寄せの途中・照合の後で表を書く前 | factory（古い版） | 写しは空きにあるだけ → 記録を消して「途中で止まったため、取りやめました」。外したアプリ・中身の無い面は、書き始めた時点で中身が消えている（中身の無い面として残り、次の導入で空きに数えられる。SD から入れ直せる） |
| 区画表を書いている間（数十 ms） | — | **アプリの導入と同じ危険**（表の 4KB を消して書く間）。USB で全体のバックアップを戻す（23 章） |
| 表に載せた後・切り替える前 | factory | 写しを照合し直して切り替える |
| 切り替えた後・写しが「正常」と知らせる前 | 写し（ロールバックのある bootloader なら factory） | 写し: 起動の回数を数えて続ける。factory へ戻った: 切り替えをやり直す（3 回まで。越えたら中止して片づける） |
| factory を消して書いている途中 | 写し（otadata は写しを指したまま） | **factory を最初から書き直す**（何度でも。中止しない） |
| factory を書いて照合した後・記録を Clean にする前 | 写し | もう一度書いて照合する（同じ結果） |
| Clean にした後・otadata を消す前 | 写し | otadata を消して factory へ |
| factory（新しい版）が片づける途中 | factory | 写しを無効にし、表から外す（何度でも同じ結果） |

**新しい版が起動の途中で落ちる**（Trial の間）: 写しは setup の最初で起動の回数を数え、3 回を越えたら otadata を消して factory（無傷）へ戻し、中止して片づける（`kMaxBoots`）。bootloader がロールバックに対応していれば（pioarduino 55.03 の bootloader は `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`）、「正常」と知らせる前の再起動は bootloader が factory へ戻す。ランチャーは `verifyRollbackLater()` を true にして、Arduino の自動の「正常」を止め、写しで動くときだけ自分で知らせる。
**残る危険**: (1) 区画表を書く数十 ms（アプリの導入・削除と同じ）。(2) ロールバックの無い bootloader で、新しい版が setup に入る前（静的な初期化）に落ちる場合は、写しで起動し続ける（factory は無傷なので、USB で otadata を消せば戻る。23 章）。配信する像は先に別の機器で起動を確かめること。

**電池**: 始めるときはアプリの導入と同じ（充電中か 50% 以上）。factory で切り替える前にも確かめ、足りなければ中止する（factory は無傷）。写しで factory を書く前に足りなければ、「充電してください」の画面で待つ（factory が書きかけかもしれないので、アプリは起動しない）。

### 19.3 照合

- 目録の項目（取り寄せる前）: 版・sha256（64 桁）・大きさがある／`board` があれば自分の機種／64KB 以上で factory の面（0x2C0000）に入る／今の版より新しい（USB シリアルの `--force` だけが同じ版・古い版を許す）。
- 取り寄せた像: 大きさと sha256 が目録と一致／見出しの長さが大きさの中に収まる／末尾に SHA-256 が付いている（bootloader が書きかけを見分けられる）／chip_id が ESP32-S3／**ランチャーの印** `CDLAUNCHER-SELF:1|<機種>|<版>|` があり、機種が自分と同じ・版が目録の版と同じ。アプリの像・別の機種のランチャーは拒む。
- 印はこの版（0.4.0 の次）から像に入る。印の無い古いランチャーへは Wi-Fi では戻せない（USB で書く）。

### 19.4 画面と操作

- メニューの「ランチャーのアップデート」: 新しい版があれば「vX があります」（確認の画面へ。既定は「キャンセル」）、無ければ選ぶと配信を確かめる。勝手には更新しない。
- アプリ一覧の更新（メニュー・アプリからの「更新を頼む」）のついでに、同じ接続で配信を確かめる。新しい版があれば、ホームのメニューのアイコンに更新の印と「ランチャーのアップデートあり」を出す。
- 写しの面はホームにも診断の区画の一覧にも出さない（`scanSlots` が記録のある間は飛ばす）。

### 19.5 ControlDeck 側の口

- `GET /api/v1/companion/device/launcher?board=stopwatch|cores3`（Bearer の機器の鍵）→ `{"version":"0.4.1","size":N,"sha256":"…","url":"/api/v1/companion/device/launcher/firmware?board=…","board":"stopwatch"}`（`board` は任意）。無ければ 404（配信なし）。
- firmware の口は 200 と Content-Length を返す（チャンクは不可。アプリの bin と同じ）。Range は今は使わない（あってよい）。url は絶対・`/api/…`・`/companion/…` のどれでもよく、`board=` が無ければランチャーが付ける。url が空なら `/companion/device/launcher/firmware` を使う。

### 19.6 USB シリアルの命令（実機の試験用）

- `selfupdate status`: 今の版・印・動いている面・factory・記録・配信・止める段。
- `selfupdate check`: ControlDeck の配信を確かめる。
- `selfupdate set <url> <size> <sha256> <version>`: 配信を手で与える（ControlDeck の口ができる前の試験。url は http の絶対の住所）。
- `selfupdate run [--force] [--stop-after download|trial|half|copied|clean]`: 更新を始める。失敗すると `ERR selfupdate failed: <結果の画面の文> (need=… free=… largest=…)`（空きの数字は場所が決まらないとき）。`--stop-after` は、その段で後始末をせずに再起動する（電源断の代わり。1 回だけ・NVS の `sus`）。download = 写しへ取り寄せて照合した直後／trial = 写しが起動した直後（「正常」と知らせる前）／half = factory を半分書いたところ／copied = factory を書いて照合した直後／clean = 記録を Clean にした直後。

### 19.7 実機で確かめること（司令塔）

1. 写しの面で今のランチャーが正しく動くこと（区画表を読む・台帳・Wi-Fi・画面）。写しでは `selfUpdateOnBoot` が続きを行い、ホーム・アプリの起動へは進まない。
2. 各 `--stop-after` の後、USB なしで最後まで進み、`selfupdate status` が `record none`・`ver` が新しい版・`pt` に写しの区画が残っていないこと。
3. 機器の bootloader がロールバックに対応するか: `--stop-after trial` の後、factory へ戻って切り替えをやり直す（シリアルの `[self] resume phase=trial … tries=2`）なら対応、写しが続けて起動する（`boots=2`）なら非対応。

## 20. SD の素材を Wi-Fi で差分更新する（2026-12-08・ランチャー 0.5.0・CoreS3 だけ）

利用者の決定（2026-12-08）: **StopWatch は Wi-Fi で少しずつ読み込む形（アプリが HTTP で取る）。CoreS3 は SD カードに全データを取り込む形。** StopWatch には SD の同期を入れない（`board::kHasSd`）。
16 章（2026-12-06）で外した「PC からの Wi-Fi 転送」とは別のものです。これは**ランチャーが自分から ControlDeck へ取りに行く**（機器の鍵つきの GET だけ。待ち受けるサーバーも、PC から書き込む口も作らない）。

### 20.1 通信（ControlDeck の `/api/v1/companion/device/apps/<id>/`）
- `data-index`（機器の鍵・`If-None-Match: <rev>`・一致なら 304・素材の無いアプリは 404）。text/plain:
  `CDIDX1 count=<件数> bytes=<合計> rev=<16 桁 hex> root=<SD の置き場> [last=<a,b,…>] [key=value…]`、続けて 1 行 1 件 `<size> <crc32 8 桁 hex 小文字> <相対パス>`（パスの昇順）。**知らない key=value は無視する**（先へ広げるため）。返事の ETag は引用符つき（rev と同じ値）。
- `last=` は最後に置くパス（並べた順）。**ほかの全部を置き終えてから**置く（アプリが新旧の混じった素材を読まないように。chaoshead は voice/index.bin → voice/catalog.json → manifest.json → manifest.bin）。本文に失敗が残るうちは last を置かない。
- `data/<相対パス>`（Content-Length つき）。毎分 600 件の枠（目録の口も同じ）。429 は `Retry-After`（秒・最大 120 秒まで）を待って続ける（取り直しの回数に数えない）。
- 実データ: chaoshead は 4,218 件・532MB・本文 約 197KB。

### 20.2 部品（`src/sdsync.h` が純粋な判断・`src/sdsyncrun.h` が実行）
- **全部を RAM に持たない。** 目録は届いたそばから 1 行ずつ検査して SD の `<root>/.cdsync/<id>.new.tmp` へ書く（見出し・行の形・パスの安全・昇順・件数・合計。1 つでも違えば捨てる）。前回の記録（`.idx`）と新しい目録（`.new`）は、どちらも昇順なので **1 行ずつ読んで突き合わせる**（`mergeDiff`・行の流れ）。host 試験 `test_sdsync`（98 件）が行の切り方を変えても同じ結果になること・4,218 件が線形で終わることを確かめる。
- **パスの安全**: 空・先頭 `/`・`\`・`..`・`.`・空の部品・末尾 `/`・制御文字・FAT の禁止文字・160 文字超・先頭が `.cdsync` のもの・`.part` で終わるものを拒む。root も同じ検査（`/` か `/` で始まる 60 文字まで）。
- **差分**: 前回の記録と同じ（size・crc）= 何もしない／記録にあるが違う = 取る／記録に無い = **SD を調べる**（同じ大きさのファイルがあれば crc32 を計算し、同じなら取らない。SD を読む時間 ＜ Wi-Fi で取る時間）／記録にあって新しい目録に無い = 消す。

### 20.3 記録と作業のファイル（`<root>/.cdsync/`）
| ファイル | 中身 |
|---|---|
| `<id>.idx` | **記録**。前回までに当て終えた目録そのもの（= ランチャーが置いたファイルの一覧）。見出しの rev が「当て終えた rev」。 |
| `<id>.new` | 届いて検査し終えた新しい目録。全部を当て終えたら `.idx` へ rename（これが「完了したら rev を書く」）。 |
| `<id>.work` | 見出し（`CDWORK1 rev= files= bytes= body= dels= delbytes= root=`）と、取るファイルの行（本文を昇順 → last を並べた順）。 |
| `<id>.pos` | 何件目まで済んだか（追記・最後の行が有効）。電源断・Wi-Fi 切れ・中止のあと、**同じ rev ならこの続きから**行う（目録を受け取り直さず、SD も調べ直さない）。 |
| `<id>.del` | 消すものの行。 |
| `<id>.fail` | 取れなかった行（あれば）。 |
台帳（NVS）にも `sy_<id>`（最後に当て終えた rev）と `sa_<id>`（更新あり = 目録の合計バイト）を覚える（ホームの印と起動の前の確認が、通信せずに使う）。

### 20.4 取り方・失敗・消す規則
- 1 件ずつ `<path>.part` へ書き、crc32 を計算しながら書き、大きさと crc が一致したら元を消して rename。**不一致・時間切れ・HTTP の失敗は 2 回まで取り直し**、だめならその件を失敗として続ける（最後に件数を出す）。失敗があるうちは記録を更新しない（次回は失敗した件と last から取り直す）。
- Wi-Fi が切れたら止める（次回は続きから）。画面にタッチで中止（続きから再開できる）。SD の空き（`totalBytes - usedBytes`）が「取る合計 + 4MB」に満たなければ**始めない**（理由を出す）。
- **消すのは、ランチャーが置いたファイルだけ**: 前回の記録（`.idx`）にあって新しい目録に無いものだけ。記録に無いファイル（利用者が手で置いたもの）には触らない。root が変わったときは、前の root の下は消さない。消した後の空のフォルダは root まで片づける。消すのは本文と last を置き終えた後。
- 同期の間はアプリを起動させない（ホームへ戻るのは、終わってから・止めてから）。

### 20.5 入口
- USB シリアル: `sdsync <id> [--dry]`（`--dry` は差分の件数と大きさだけ。作業の一覧は残るので、続けて実行すると SD を調べ直さない）・`sdsync status`。進み具合は 2 秒ごとに `PROGRESS …`。終わりは `OK …` / `ERR …`。
- 画面（CoreS3）: ① アプリの詳細の「素材を更新」（手で行う入口）→ 確認（件数・大きさ・見込みの時間）→ 進み具合（中止できる）→ 結果。② **目録からのインストール／アップデート**で、そのアプリに data-index があれば確認の画面でプログラムと素材の大きさと見込みの時間を出し、続けて素材を全部取り込む（**素材を先に・アプリを後に**: アプリの導入は区画表を書いて再起動することがあり、続きを覚えるより単純なため）。③ **起動の前**: 台帳に「更新あり」の印があれば「更新してから起動／このまま起動」を出す（通信しない。更新を選んで Wi-Fi・目録が取れないときは、何も出さずにそのまま起動する）。自動起動（待ち受けの 1.5 秒）では聞かない。
- 「更新あり」の印: 目録の rev が記録と違うアプリのアイコンに、控えめな青い丸の下向き矢印（`icon::kSync`）。**確かめるのは Wi-Fi がつながっているとき（アプリ一覧の更新・1 日 1 回の時刻合わせのついで）だけで、目録が取れなければ何もしない。** 描くときは NVS を読まない（RAM に覚える）ので、ホームの描画の速さは変わらない（18 章）。

### 20.6 実機で確かめること（司令塔）
1. 実機の SD・実際の ControlDeck での取り込み（chaoshead）。速さ（実測してから見込みの定数 `kEstBytesPerSec`・`kFileWeightBytes` を直す）。
2. 進み具合の画面を、SD のファイルを開いたまま描いても止まらないか（画面と同じ SPI バス。4.3）。止まるなら `sdsyncrun.h` の描画を件の切れ目だけにする。
3. 途中の電源断・Wi-Fi 断・中止の後の続き、失敗した件の取り直し、429、空き不足。


### 20.7 実機の結果（2026-12-09・CoreS3・chaoshead）
- **直した不具合**: 受け取った目録を `.new` へ改名する直前の `cleanWork()` が `.new.tmp` を消していた。そのため毎回「SD に書けません」で止まった（host 試験は SD を模していないので見えない）。`.new.tmp` は `cleanWork()` で消さない。
- **試しの実行（`--dry`）**: 目録 4,220 件・619MB。手で入れた古い中身と比べて、取るのは 2,424 件・504MB、消すのは 0 件。SD の crc を数えて比べる速さは、約 1MB/秒。
- **取り込み**: 約 240KB/秒（Wi-Fi で取り、SD へ書く）。504MB で約 32 分。進み具合を描いても、取り込みは止まらなかった（20.6 の 2）。
- **途中のリセット**: 271 件目で USB のリセットをかけた。リセットの後、SD が `Card Failed`（cmd 0x00）で付かなくなった。CPU のリセットでは SD の電源が切れないので、書き込みの途中のカードが SPI の初期化に応じないままになる。本当の電源断なら起きない。WDT・panic で落ちたときは同じことが起きうる。
  - 次の手: 付けるのに失敗したら、CS を上げたまま 80 クロック以上を送ってから、もう一度付ける（SD の仕様の電源投入の手順）。それでも付かないなら、画面に「電源を入れ直してください」と出す。
- 続きからの再開は、まだ確かめていない（SD が付かないため）。
- **続きの前に SD が変わったとき**: 作業の一覧は、作ったときの SD に対する差分。その後に PC で書き直すと、一覧に残る物がもう同じでも取り直していた。取る前に、大きさが同じなら crc を比べ、合えば取らずに済んだことにする（`runWork`。大きさの違う物はすぐ分かるので、遅くならない）。
- **中止は 2 回のタッチ**: 照合（`--dry`・同期の前半）は約 10 分かかり、途中で中止すると最初からになる。実機で利用者の 1 回のタッチが照合を止めた（2026-12-09）。1 回目は案内を「もう一度タッチで中止（3 秒以内）」に変えるだけで、3 秒以内の 2 回目で中止する（`syncCb`）。

## 21. 予備の Wi-Fi 接続先（セカンダリ）

利用者の依頼: ControlDeck で登録するときに、プライマリに加えて 2 つめの接続先も登録し、プライマリが見つからずセカンダリが見つかればセカンダリへつなぐ。

- **NVS**: `cdwifi` に `ssid2`・`pass2` を足した（`ssid`・`pass` はプライマリのまま。無ければ空＝予備なし。旧版と互換）。`Cfg` に `ssid2`・`pass2`、`store::load/save` で読み書き。`cdcomp`（0.4.x の写し）には足さない。
- **USB の `prov`**: 任意の `"ssid2"`・`"pass2"`。キーが無ければ今の値のまま。`"ssid2":""` で予備ごと消す（`pass2` も）。`ssid2` があって `pass2` が無いときは `pass2` を空にする（古い接続先の鍵を新しい接続先へ残さない。`ssid`／`pass` は独立で、`ssid` だけ渡すと `pass` は残る点だけが違う）。返事の JSON に `"ssid2"`（無ければ ""）を足した。パスワードは返さない。
- **順序**（純粋な関数 `shim/launcher_wifi.h` の `launcher::wifi::order`・host 試験 `test_wifipick`）: 予備なし → 今のまま（スキャンしない・すぐ `WiFi.begin`）。予備あり → `WiFi.scanNetworks()` で見える SSID を調べ、プライマリが見える → プライマリ（失敗し、セカンダリが見えていればセカンダリ）／セカンダリだけ見える → セカンダリだけ／どちらも見えない（隠し SSID・スキャン失敗）→ プライマリ → セカンダリ。終わったら `WiFi.scanDelete()`。どちらにつながったかは Serial に 1 行（`wifi: primary|secondary`。SSID・パスワードは出さない）。
- **使う所**: ランチャーの `ctl::wifiConnect` と、アプリの shim（`launcher_assets.h` の `HttpSource::online()`。`launcher_env.h` の `readNet` が `ssid2`・`pass2` を読む）。`setScanMethod`（全チャンネル）・`setSortMethod`（強い AP）はそのまま。
- **時間切れ**: 試行ごとに今の値をそのまま使う（ランチャー 20 秒・アプリの shim 10 秒）。割らない理由: パスワード違い・鍵の交換の時間切れは 15 秒前後かかるので、割ると本当はつながる接続を落とす。長くなるのは「両方が見えていて、プライマリが失敗した」ときだけ（最悪でランチャー 40 秒・shim 20 秒＋スキャン数秒。見えない側は試さないので普通の失敗は伸びない）。shim は失敗後 30 秒は再試行しない既存の待ちのまま。
- **画面**: メニュー › 設定（接続の設定）に「予備の Wi-Fi」（無ければ「なし」）。入力の UI は無い（登録は ControlDeck から USB）。
- **`prov test`** は `ctl::wifiConnect` を通るので予備も使う（失敗時の診断はプライマリの値）。

## 22. タッチの補正（2026-12-09・ランチャー 0.5.3）

利用者「StopWatch の画面下部のタッチ位置が悪い気がする」。画面の端でずれやすいので、ランチャーに補正を入れ、アプリも同じ値を使えるようにした。

- **目標点（5 つ）**: StopWatch（丸 466×466）は中心 (233,233) と、中心から半径 170 の上下左右 (233,63)・(233,403)・(63,233)・(403,233)。CoreS3（320×240）は中央 (160,120) と四隅寄り (36,36)・(284,36)・(36,204)・(284,204)。
- **計算**（`src/touchcal.h` の `solve`・試験 `test/test_touchcal.cpp`）: 軸ごとに x' = ax*x + bx, y' = ay*y + by を最小二乗で求める。不採用（理由を返す）: 叩いた点が目標から 100px 超（叩き損ね）・倍率が 0.8〜1.25 の外・補正がどの点でも 60px 超動かす・分散 0／点が足りない。補正の前後の平均誤差（目標との距離の平均）を返す。`apply` は補正なしなら何も変えず、かけたら画面の範囲 [0,幅-1]×[0,高さ-1] へ丸める。
- **保存**: NVS 名前空間 `cdtouch`（`v` u8=1・`ax`・`bx`・`ay`・`by` float）。値を先に書き `v` を最後に書く。無ければ補正なし（恒等）。他の名前空間には触れない（`src/touchstore.h`）。
- **画面**: メニュー › 「タッチの補正」（今の状態を副題に）→「補正を始める」「初期値に戻す」。目標を 1 つずつ出し（十字と丸・`draw::touchTarget`）、指を離した時点の生の座標を集める（この間は補正をかけない）。5 つ終わると補正の前後のずれと「保存する／やり直す／やめる」。不採用のときは理由と「やり直す」。やめる: StopWatch は黄・青どちらかのボタン、CoreS3 は画面の下の「やめる」枠、どちらも 60 秒触らないとき。
- **ランチャー自身**: `input_cores3.h`・`input_m5.h` が `M5.Touch.getDetail()` の写しの座標に補正をかける。起動の `setup` で NVS から読む。
- **アプリ**: `shim/launcher_touch.h`（読み取り専用）の `launcher::touchCal()`・`launcher::touchFix(x, y)`（app-guide.md 2.2）。
- **シリアル**: `touchcal`（今の値）・`touchcal clear`（消す）。
- 実機の検証は未了（今回は host 試験・pio ビルド・uishot のみ）。補正の途中画面は PSRAM の全面描画を 5 回だけ行う（帯ごとの `paint`）。

## 23. ランチャー時代の機器の扱い（旧 docs/rules.md・記録）

2026-12-14 に決まりを AGENTS.md へ統合したとき、ランチャー（M5OS より前）に固有の手順と戻し方をここへ移した。M5OS の機器には使わない（M5OS の決まりと戻し方は AGENTS.md 2 章）。

人と AI の担い手が、ランチャー入りの機器（StopWatch・CoreS3）へアプリを入れる・書く・直すときに守る決まりです。理由と仕組みは [design.md](design.md)（5 章・14 章）にあります。

### 1. いちばん大事な 5 つ

1. **`pio run -t upload` は使わない。** 区画表（0x8000）をアプリの既定のものへ書き戻してランチャーの配置を壊し、boot_app0 を 0xe000 へ書きます（StopWatch ではそこが nvs の中＝全アプリの設定が壊れる。CoreS3 では otadata）。ランチャー入りの env（`*-launcher`）には特に使いません。
2. **書く前に、機器・使っている人・区画表を確かめる**（2 章）。USB の機器は 1 台とは限りません。
3. **nvs（0x9000）は動かさない・消さない。** 全アプリの設定とランチャーの台帳（`cdlaunch`）があります。
4. **区画表を変える前に、全体（16MB）をバックアップする。** 区画表を変えるのは持ち主が許可したときだけです。
5. **アプリには shim を入れる**（4 章）。shim が無いアプリは、起動すると USB で直すまでランチャーへ戻れません。

### 2. 書く前に確かめること

| 確かめること | やり方 |
|---|---|
| どの機器か | `udevadm info -q property -n /dev/ttyACMx \| grep ID_SERIAL` の MAC で見分ける。`ttyACM0` が同じ機器とは限らない |
| 誰も使っていないか | `fuser -v /dev/ttyACMx` が空であること。シリアルのログを開いた別の作業があると、esptool が失敗し、相手の機器も再起動する |
| ほかの担い手への予告 | 同じ機器を触る作業（別のセッション・別のリポジトリ）があれば、書く前に「いつ・どの位置へ・何を」を伝える |
| 今の区画表 | `esptool read_flash 0x8000 0xc00 pt.bin` を読んで、書く面の位置と大きさを確かめる。設計書や記憶の配置を信じない（ランチャーが区画表を書き換える） |
| 面に収まるか | `firmware.bin` の大きさ ≤ 面の大きさ |
| shim の目印 | `grep -ac "CDLAUNCHER-SHIM:1" firmware.bin` が 1 以上 |

### 3. アプリの入れ方

上から順に選びます。

1. **ランチャーから入れる**（Wi-Fi の目録・CoreS3 はマイクロ SD。SD へは `tools/sdctl.py push-app --port …` で置く。素材は ControlDeck から Wi-Fi でも更新できる: 下の節）。sha256 の照合と後始末をランチャーが行うので、いちばん安全です。
   - SD の置き方: `/apps/<id>/app.bin` と `/apps/<id>/app.json`（`{"name":"…","version":"…","sha256":"…"}`）。`<id>` は小文字・数字・`-`・`_` で 12 文字まで。
2. **USB で、すでにある面へ app だけを書く**（開発中の差し替え）。
   - 書く前に、その面の今の中身を `read_flash <開始> <大きさ> 控え.bin` で控える。
   - `esptool write_flash <面の開始> firmware.bin`。区画表・nvs・otadata・ほかの面には書かない。
   - 面の後ろの 4KB にある名乗りの種（`CDID1|<id>|<版>`）は、app だけを書くなら残ります。
3. **区画表を作り直す**（ランチャーを入れる・面を増やす）。全体のバックアップを取ってから、`tools/cores3_install.py` が出す命令で行います。持ち主の許可が要ります。

### 4. アプリ側に入れること

- `shim/launcher_shim.h` をアプリへ写す。**目印を volatile で読む版**（2026-12-06 以降）を使う。古い版は、リンクで目印が消え、「戻れないアプリ」と判定される。
- `setup()` の最初で `launcher::begin("<id>", 版)`。これで otadata が消え、以後のリセットはランチャーへ戻る。台帳（`cdlaunch` の `p<開始位置>`）に名乗りと版も書く。
- 30 秒ほど動いたら `launcher::confirm()`（正常に起動できたと知らせる）。
- 「戻る」の操作は `launcher::back()`。音を鳴らすアプリは、その前に `M5.Speaker.stop()`。
- ランチャー入りのビルドは env を分け、`-D<APP>_LAUNCHER=1` のような旗で shim を入れる。単体で書く env はそのまま残す。
- **自分の OTA（`Update`）を持たない。** 次の ota 面を選ぶ仕組みが、別のアプリの面を上書きします。更新は「ランチャーへ戻って入れる」にする。
- アプリのデータ（絵・音など）は、アプリ自身が SD から読む。ランチャーは関わらない。

### 5. 書いた後に確かめること

- シリアル（115200）でランチャーの `slots` を打ち、面の `img=` が書いた大きさ、`id=` が正しいアプリであること。
- 一度起動して動くこと。リセットでランチャーへ戻り、`slots` の `ver=` がアプリの版に変わっていること（`begin()` が台帳を書き直した印）。
  - 画面で選べないときは、otadata をその面へ向けて一度だけ起動してもよい。otadata の項目は `seq`（`(seq-1) % 面の数` が ota の番号）、CRC は `zlib.crc32(seq の 4 バイト, 0xFFFFFFFF)`。書く前に本物の otadata でこの計算が合うことを確かめる。shim の入ったアプリなら起動の最初に消えるので、残らない。
- 終わったら、予告した相手に「済んだ・ポートを空けた」と伝える。

### 6. 困ったとき

| 症状 | 直し方 |
|---|---|
| アプリからランチャーへ戻れない（shim 無しのアプリを起動した） | `esptool erase_region <otadata の位置> 0x2000`（otadata を消す＝ランチャーが起動）。位置は **CoreS3 が 0xe000、StopWatch が 0x19000**。esptool がつながらなければ書き込みモード（CoreS3 はリセットボタンの長押し）にしてから |
| アプリが壊れた | 控えた面を `write_flash <開始> 控え.bin` で戻す |
| 全体がおかしい | 全体のバックアップを `write_flash 0 backup.bin` で戻す |
| ランチャーのアップデートの途中で止まった（同じ画面のまま・再起動を繰り返す） | まず充電して数分待つ（写しで動いている間は、充電されると続きを行う）。USB で状態を見るなら `selfupdate status`（記録の段・動いている面）。それでも戻らないとき: **factory がまだ古いまま（段が staged・trial・abort）なら** `esptool erase_region <otadata の位置> 0x2000` で otadata を消す（factory の古いランチャーが起動し、記録を見て片づける）。**段が copy（factory が書きかけ）なら otadata を消さない**（書きかけの factory は起動できない）。そのときは `esptool write_flash <factory の位置> launcher.bin`（StopWatch 0x20000・CoreS3 0x10000）で factory を書き直してから otadata を消す |

機種ごとの固定の位置（ランチャーは区画表を書き換えても、これらは動かしません。`partitions/` と同じ）:

| 機種 | nvs | otadata | ランチャー（factory） | アプリを置く範囲 |
|---|---|---|---|---|
| StopWatch | 0x9000（64KB） | 0x19000 | 0x20000 | 0x2E0000〜 |
| CoreS3 | 0x9000（20KB） | 0xe000 | 0x10000 | 0x2D0000〜0xFF0000 |

### 6.1 ランチャー自身のアップデート（Wi-Fi・2026-12-08）

- ランチャーは メニュー › ランチャーのアップデート で Wi-Fi から更新できる（design.md 19 章）。USB の esptool で factory に書く方法も残る。
- Wi-Fi の更新は、写しの面をアプリの領域に一時に置く（場所の決め方はアプリの導入と同じ）。足りなければ CoreS3 は SD に元があるアプリを古い順に外し（自動では戻さない。SD から入れ直す）、それでも足りなければ画面の案内のアプリを削除してから行う。
- 途中は数回再起動する。電源を切らない。電源が切れても、次の起動で続きを行う（USB は要らない）。区画表を書く数十 ms だけは、アプリの導入と同じく USB で戻す必要がある。
- 配信する像は、先に 1 台で USB から書いて起動を確かめたものにする。

### 7. ビルドの環境

- pioarduino の platform 55.03.313（arduino-esp32 3.3.13）に固定します。共有の `~/.platformio` を使う他のプロジェクトも同じ版です。
- 別の版の platform（例: `espressif32@6.x` の Arduino 2.x）を使うプロジェクトは、`platformio.ini` の `[platformio]` に `core_dir = ~/.platformio-<名前>` を書いて、置き場を分けます。分けないと共有の framework を上書きし、ほかのプロジェクトのビルドが壊れます（2026-12-06 に起きた）。
- ほかの担い手のビルドを `pkill -f "pio run"` のように広く止めない。自分の PID だけを止めます。

### 機器の上の設定・PC からの Wi-Fi 転送・USB ストレージは無い（2026-12-06）
ControlDeck の USB 登録（下の prov）に置き換えたため、ランチャーから消しました（利用者の依頼・design.md 16 章）。設定は USB の `prov`、PC から SD への書き込みは USB シリアル（`tools/sdctl.py --port …`）だけです。`sdctl.py` の `--via`・`--host`・`--pin` はもうありません。**PC から機器へ書き込む Wi-Fi の口（待ち受けるサーバー）は作りません。**

### これとは別: ControlDeck からの取り寄せ（2026-12-08・ランチャー 0.5.0）
CoreS3 は、機器の鍵つきの GET で **ControlDeck から素材を SD へ取りに行く**（`sdsync`・詳細の「素材を更新」・インストールのとき・起動の前。design.md 20 章）。機器が待ち受けることはなく、PC から書き込む口でもありません。置くのはランチャーが目録で照合した（size・crc32）ファイルだけで、消すのも前回の記録に載るものだけ。利用者が手で置いたファイルには触りません。USB の `sdctl.py` は引き続き使えます。

### USB シリアルの口を開いた直後に書かない（CoreS3・2026-12-06）
CoreS3 は口を開くと再起動することがあります。起動が終わる前（約 4 秒）に命令を書くと、USB の口が詰まり、その後の書き込みがすべて時間切れになります（機器のリセットまで戻りません）。道具は開いてから起動の出力が静まるまで待ってから書きます（`tools/sdctl.py` はそうしてある）。詰まったら `esptool --after hard-reset read_flash 0x8000 0x20 x.bin` のような読むだけの操作でリセットしてから使い直します。


### USB からの設定の書き込み（prov・2026-12-06）
ControlDeck の設定画面（コンパニオン機器 › USB でつないで登録）が、USB の機器へ `prov {"ssid","pass","url","key","name"}` を送り、`prov test` で Wi-Fi と目録に届くかを確かめます。
- ランチャーは、PC が USB から再起動させたとき（reset 理由 `usb`）に 10 秒、命令を待ってから自動起動します。1 行でも届けばランチャーに留まります。
- `prov` の返事はパスワードと鍵を含みません。`prov test` は `{"ok":0,"stage":"wifi","status":…,"reason":…}` のように段と理由を返します（reason 15 はパスワード違いに多い）。
- 送る側も、口を開いたら起動の出力が静まるまで待ってから書きます（上の節と同じ理由）。
