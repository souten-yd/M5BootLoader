# セーブの同期（SD と ControlDeck・機器のあいだで自動）

> **決まりは [AGENTS.md](../AGENTS.md) だけに書く**（2026-12-14 に統合）。この文書は仕組み・手順の詳細と記録で、決まりは書かない。

利用者の依頼（2026-12-12）: 「セーブデータは SD や ControlDeck に送れるようにし、機器間で自動同期したい」。

## 1. 考え方

- **アプリは何も変えない**。アプリは今どおり Preferences（NVS の名前空間＝アプリの id）にセーブを書く。
- **同期は OS がする**。アプリが動いていないとき（OS のホーム）に、アプリの名前空間を丸ごと 1 つの束（CDSV）にし、ControlDeck と突き合わせる。アプリの内蔵 RAM を Wi-Fi に取られない（ChaosDiving は描く面を内蔵 RAM に置くので、潜水中に Wi-Fi を起こせない）。
- **同期するアプリは app.json で宣言する**: `"save": {"sync": true, "exclude": ["mute", "vol"]}`。exclude は機器ごとに違ってよい鍵（音量・画面の向き・タッチの補正など）。宣言の無いアプリは同期しない。
- **持ち主ごと**: ControlDeck は機器の鍵から持ち主を決め、同じ持ち主の機器（StopWatch・CoreS3）が同じセーブを共有する。
- **何も失わない**: ControlDeck は版ごとの履歴（直近 10 版）を残す。食い違い（両方で遊んだ）は「後から同期した方を最新にし、前の版は履歴に残す」。画面から前の版へ戻せる。
- **SD**: CoreS3 は同期のたびに `/saves/<id>.cdsv`（前の物は `.prev`）を書く。ControlDeck に届かないときの控えで、USB の `save export|import <id>` でも出し入れできる。

## 2. 束の形 CDSV（バイナリ・リトルエンディアン）

```
"CDSV"  u8 ver=1  u8 reserved=0  u16 count
count 回: u8 type  u8 keylen  key[keylen]  u32 vlen  value[vlen]
```
- type: 1=u8 2=i8 3=u16 4=i16 5=u32 6=i32 7=u64 8=i64 9=str（終わりの 0 を含めない） 10=blob。数は value に幅どおりのバイト（vlen は 1/2/4/8）。
- 鍵の文字の順（strcmp）に並べる。同じ中身なら同じバイト列になり、sha256 が同じになる（変わったかの判断に使う）。
- exclude の鍵は入れない。大きさの上限 64KB（NVS が小さいので十分）。

## 3. ControlDeck の口（機器の鍵・`/api/v1/companion`）

| 口 | 中身 |
|---|---|
| `GET /device/saves` | 持ち主のセーブの一覧 `{"saves":[{"app","rev","sha256","size","updated_at","device"}]}` |
| `GET /device/saves/{app}/data` | 最新の束。見出し `X-Save-Rev`・`X-Sha256` |
| `PUT /device/saves/{app}?base_rev=N` | 本文は束（`application/octet-stream`・64KB まで）、見出し `X-Sha256`。今の rev が N なら保存して rev+1 を返す `{"rev"}`。違えば 409 `{"rev","sha256"}`。中身が今の最新と同じ sha なら何もせず今の rev を返す。`force=1` は base_rev を問わず最新にする（食い違いのとき） |

- 置き場は `data/companion/saves/<user_id>/<app>/`（`<rev>.cdsv` と `meta.json`）。直近 10 版を残して古いものから消す。app は `[a-z0-9_-]{1,32}`、束は先頭の "CDSV" と大きさ・sha256 を確かめる。
- 利用者の画面向け（ログインした持ち主）: `GET /saves`（一覧と各版）・`GET /saves/{app}/{rev}`（取り出し）・`POST /saves/{app}/{rev}/restore`（その版を新しい最新にする）。
- 監査に記録する（`companion.save.put`・`restore`）。

## 4. OS の判断（`src/savesync.h`。純粋な関数・host 試験 `test_savesync`）

OS の NVS `ossave` に、アプリごとの前回の同期 `"<rev>:<sha256 の先頭 16 字>"` を置く（鍵はアプリの id。15 字まで）。

| 手元が変わった（今の sha ≠ 前回） | ControlDeck が変わった（rev ≠ 前回） | すること |
|---|---|---|
| いいえ | いいえ | 何もしない |
| はい | いいえ | PUT base_rev=前回の rev。409 なら下の「両方」 |
| いいえ | はい | GET して sha を確かめ、名前空間へ書き戻す（exclude 以外の鍵を消してから書く）。前回 = (rev, 書いた後の sha) |
| はい | はい | 手元を PUT force=1（ControlDeck の前の版は履歴に残る）。台帳 `osl` に「食い違い」を残す |
| 前回が無い（初めて） | ControlDeck に有る | 手元が空（鍵 0）なら取ってくる。手元に中身があれば「両方」と同じ（手元を最新にする） |

- いつ: OS のホームが出てから裏のタスクで（画面を止めない）。アプリから戻ったとき（戻ると OS が再起動してホームになる）も同じ道で、手元の変更が送られる。Wi-Fi・ControlDeck が無ければ何もしない（次の機会に）。
- アプリの起動を頼まれたら、そのアプリの同期が途中なら終わるのを最大 3 秒待ち、終わらなければ打ち切って起動する（書き戻しの途中では打ち切らない）。
- OS の内蔵 RAM を増やさない（os.md 3 章）。束の作業用の 64KB は PSRAM。

## 5. 実装で決めた細部（2026-12-12）

実装: 純粋な判断・束 `src/savesync.h`（host 試験 `test_savesync`）、NVS・SD・通信・タスク・USB の命令 `src/savesyncrun.h`、ControlDeck の口の呼び出し `src/ctl.cpp` の `saveList`・`saveGet`・`savePut`。

- **束は直に組み立てる**: `Builder` が PSRAM の 64KB へ鍵の順（strcmp）に書く（コピー・ベクタを作らない）。NVS の列挙（`nvs_entry_find`）の後に鍵を並べ替え、値を読む。文字列は終わりの 0 を入れない（読むときに 1 バイトはみ出るので領域は +16 バイト）。束にできない型の鍵は入れず、書き戻しでも消さない。
- **束の検査（`validate`）**: 見出し・版 1・予約 0・件数・型と幅（数は vlen が型の幅どおり）・鍵（1〜15 文字・昇順で重複なし・中に 0 なし）・長さがぴったり（余りも拒む）・64KB 以内。壊れた束は書き戻さない・取り込まない。
- **判断の表の足し分**（`decide`）。出力は 5 つ: `None`・`Put`・`PutForce`・`Get`・`Adopt`。
  - `Adopt` = 転送せず前回の記録だけ（rev=ControlDeck の rev・sha=手元）にする。ControlDeck の rev が進んだが中身（sha 先頭 16 字）が手元と同じ、または初めてで中身が同じ、両方変わったが同じ中身になったとき。無駄な転送と書き戻しを避ける。
  - **手元の鍵が 0（exclude を除く）のときは送らない**: ControlDeck に有れば `Get`、無ければ何もしない。NVS を消された機器が持ち主のセーブを空で上書きしないため。
  - **ControlDeck に無いのに前回の記録がある**（持ち主の側の保管が消えた）: `PutForce` で手元を送り直す。
  - PUT が 409 を返したら（`Put` の間に ControlDeck が進んだ）、`PutForce` に切り替える（「両方」の行と同じ）。
- **書き戻し（`restoreBundle`）**: 先に束を全部検査し、束の鍵を書いてから、束に無い鍵（exclude 以外）を消す。失敗したら書く前の手元の束で元へ戻す（半端なセーブを次の同期で ControlDeck へ送らないため）。前回の記録は書き戻しが成功したときだけ更新し、記録の sha は書いた後の手元を作り直した sha（exclude が違っても次は「変わっていない」になる）。GET した束は、見出し `X-Sha256` と計算した sha256 が合うことも確かめる。
- **対象のアプリ**: app.json の `save.sync`（本体・SD の両方を読む）。NVS の名前空間は 15 字までなので、id が 15 字を超える・`[a-z0-9_-]` 以外を含むアプリは同期しない（ログに出す）。`save.exclude` は 32 件まで。
- **裏のタスク**: `loop()` の最初の周回から 2.5 秒後に 1 回だけ起こす（`savesyncrun::start`）。スタック 12KB（TLS 用）・優先度 1・同期が終われば消える。同期するアプリが無ければ Wi-Fi も入れない。Wi-Fi は自分でつないだときだけ自分で切る。通信しない時（鍵が無い・つながらない・一覧が取れない）は、CoreS3 は SD の控えだけ作る。
- **Wi-Fi の取り合い**: 画面の操作が Wi-Fi をつなぐ前（`connectWifi`）に、同期が終わるのを最大 8 秒待つ（同期が終わりに Wi-Fi を切って、操作の通信を切らないため）。
- **起動の待ち**: `osLaunch`（一覧・自動起動・USB の `launch`）が最大 3 秒待つ。書き戻しの途中（`g_writing`）なら終わるまで（さらに最大 10 秒）待つ。
- **SD の控え（CoreS3）**: `/saves/<id>.cdsv`。今の内容と**同じバイト列なら書かない**（SD の摩耗を増やさない）。違えば `.part` へ書き、`.cdsv` を `.prev` へ回して改名する。StopWatch は同期のたびには置かない（本体の FAT は 6.8MB・書き込みを増やさない）。`save export` のときだけ本体の `/saves/<id>.cdsv` へ置く。
- **台帳**: 食い違い・書き戻し・失敗の記録は NVS `cdlaunch` の `ossy`（1 項目・上書き）。OS の直前のアプリの記録 `osl`（`ver` の `last=`）を壊さないため別の鍵にした。`ver` の `save=` に出る。
- **USB の命令**: os.md 8 章。ファイルの出し入れは既存の `get`・`put`（`/saves/<id>.cdsv`）を使う（束を直接シリアルに流す命令は作らない）。

### 未確認（実機で確かめること）
- ControlDeck 側の口（`/device/saves`）が出来てからの通し（PUT・GET・409・force）。
- 長い名前の NVS の鍵・大きな blob・NVS が満杯に近いときの書き戻しと元へ戻す動き。
- 裏のタスクが動く間の画面の操作の重さ（Wi-Fi 接続の約数秒）と、起動の 3 秒待ちの体感。
- CoreS3 で SD の控え（`/saves/`）の書き込みと、同期中に SD を使う画面（一覧の再読み込み）との直列化。

## 6. 実機の確かめ（2026-12-12・本番 ControlDeck v0.363・StopWatch と CoreS3）

ChaosHead のセーブで、往復の転送を確かめた。

| 手順 | CoreS3 | StopWatch | ControlDeck の rev |
|---|---|---|---|
| 両方に同じ中身で同期を入れる | adopt（転送なし） | none | 1 |
| CoreS3 に別の中身を import して同期 | put | get | 2 |
| CoreS3 に元の中身を import して同期 | put | get | 3 |

- **同期を入れる前に、両方の機器のセーブを比べる。** 初めての同期では、手元に中身があれば手元が最新になる（前の版は ControlDeck の履歴）。進んでいない方の機器で先に同期を入れると、その中身が最新になる。進んでいる方を先に送るか、`save import` で揃えてから入れる。
- **PC からファイルを取り込むときの落とし穴（CoreS3）。** USB のポートを開くと機器が起動し直し、2.5 秒後の自動の同期が `/saves/<id>.cdsv` を今のセーブで書き直す。PC が置いたファイルは `.prev` に回る。置いた後にポートを開いたら `save import <id> prev` で取り込む。
- **アプリを置くとき（`tools/sdctl.py push-elf`）**: `--save-sync`・`--save-exclude k1,k2`（`--save-sync` を含む）で app.json に `save` を入れる。どれも無ければ、機器の上の今の app.json の `save` を引き継ぐ（置き直しで同期の設定が消えない）。外すときは `--no-save-sync`。
- ChaosDiving（a・b の 2 枠・guide1 を同期、sound は機器ごと）も 2026-12-12 に同期へ入れた。進んでいた CoreS3（day=4）を先に送り、StopWatch は CoreS3 の中身を import してから入れた（adopt）。両方の元のセーブは PC の `~/m5-save-backup-20261212/` に控えた。

### 6.x 自動起動とホームを通らない道（2026-12-13 実機）

- 同期が走るのは、OS のホームが出てから 2.5 秒後だけ。リセット・電源入りの自動起動、USB の `launch` ではホームを通らないので、同期は走らない。
- 実際に起きたこと（ChaosDiving）:
  1. StopWatch が rev 13（day=6）を送った。
  2. そのあと CoreS3 が、取り込まないまま自動起動で遊んだ（day=5）。
  3. CoreS3 がホームを通ったときに食い違いになり、後から同期した CoreS3 の day=5 が rev 14 になった。
  4. StopWatch の day=6 は、ControlDeck の履歴にだけ残った。
- 同期 1 回の時間（ホームで `save sync`・Wi-Fi の接続込み）は、両機種とも約 7.6〜7.8 秒。ControlDeck に届かないときは約 14 秒（控えだけ）。
- 自動起動の前に取り込むと、起動がこれだけ遅くなる。入れるかは利用者が決める（未決）。
- 試験でホームを通すには、アプリの `t back`（ChaosDiving 0.9.13〜）を使う。

