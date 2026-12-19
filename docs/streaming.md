# 目録からの「その場で起動」と素材の取り寄せ — StopWatch・CoreS3 共通の設計（計画）

> **決まりは [AGENTS.md](../AGENTS.md) だけに書く**（2026-12-14 に統合）。この文書は仕組み・手順の詳細と記録で、決まりは書かない。

2026-12-07。依頼: 「StopWatch と CoreS3 で設計を共通化したい。CoreS3 は SD に記録する方法と、目録からストリーミング再生のように実行する方法。StopWatch は SD が無いので、ダウンロードかストリーミング再生。今の目録からのダウンロードと SD への保存は維持」。

この文書は計画です。実装は 5 章の段ごとに PR を分けます。今ある機能（目録からの導入・SD の保管庫・LRU・USB の転送）は**消さず、その上に足す**形にします。

## 1. 結論

1. **アプリ本体（プログラム）は「流しながら実行」しない。「取って面に書いてから起動」を速く・自動にする。**
   ESP32-S3 が実行できるのは、フラッシュから直に読む（XIP）か、RAM に置いたコードだけです。PSRAM 上で動かす仕組み（Espressif の `elf_loader`）はありますが、動くのは**ランチャーが外に出した関数だけを呼ぶ ELF** に限られます。Arduino・M5Unified を丸ごと含む今のアプリ（ChaosWatch・SplashBox・ChaosHead・コンパニオン）はそのままでは動きません（3 章）。
   そこで利用者から見た「ストリーミング再生」は、**一覧で押せば、目録から取って面へ書き、すぐ起動する**ことで実現します。面は 13.1MB あるので、取ったものはキャッシュとして残り、2 回目からは書かずに起動できます。
2. **両機種で共通の形は「正本」と「面（キャッシュ）」の 2 層。**
   - 正本: **目録**（ControlDeck・両機種）と **SD**（CoreS3 だけ）。
   - 面: フラッシュのアプリの領域。足りなければ LRU で空ける（今の `applru.h`）。
   - 違いは「正本に SD があるか」だけです。StopWatch は SD が空の CoreS3 と同じに振る舞います。
3. **データ（絵・音・声・ステージ）は流せる。** アプリは shim の `asset` の口で読み、ランチャーの shim が「SD → 素材の区画 → 目録（HTTP の Range）」の順に探します（4 章）。音は取りながら鳴らします。
4. **機器が話す相手は ControlDeck だけ**（design.md 7 章の決定のまま）。GitHub Release・NAS は ControlDeck が取り込んで、sha256 を確かめてから同じ口で配ります。

## 2. 調べたこと（外の事例と公式）

| 項目 | 分かったこと | 設計への反映 |
|---|---|---|
| bmorcelli/Launcher（M5Launcher） | SD・Web UI・M5Burner／GitHub の OTA から、Espressif の `Update` で **OTA の区画へ写して起動**する。区画表を丁寧に設計することが要。2.8.0 でデータ区画の控えを SD に取る機能（`/bkp/backupData.json`）。SD は FAT32・32GB まで推奨 | 「写してから起動」は定番の方式。今の設計と同じ。データ区画を SD に控える考えは 4.3 に取り入れる |
| Espressif `elf_loader` | S3 は PSRAM 上の ELF を実行できる（`ELF_LOADER_LOAD_PSRAM`・SPIRAM 必須）。SD のファイルから読みながら再配置できる（`elf_source_t`）。ただし呼べるのはホストの記号表（libc・ESP-IDF・自分で足した記号）だけ。`-nostdlib`、C++ の例外・RTTI なし、Arduino で使った例は見つからない | 今のアプリには使えない。将来「ランチャーの API だけを使う小さなミニアプリ」の枠を作るときの候補（採らない・保留） |
| 圧縮した像の OTA | ESP32 のブートローダーは圧縮像を起動できない。アプリ側で ROM の miniz（`tinfl`）で展開しながら書く例がある（esp32-flashz・zlib ストリーム・辞書に 32KB のヒープ） | 通信が詰まり所なら効く。**測ってから**（5 章 段 4） |
| 差分の OTA（`esp_delta_ota`） | 今の像に差分を当てて新しい区画へ書く。例では差分が元の約 7% | 機器に元の版が要り、LRU で消えると使えない。今は採らない |
| Wi-Fi の速さ | 公式の TCP の上限は約 20Mbit/s（約 2.5MB/s）。Arduino の HTTPClient ではずっと遅い報告が多い。**OTA では書き込み側が詰まる例**もある（書き込みのタスクの優先度で 7.6 分→3 分） | 実機で「取る」「書く」を分けて測る（段 0）。手元の CoreS3 の Wi-Fi 転送は 0.5〜0.66MB/s（SD 込み・15.8） |
| 音の取り寄せ | ESP32-audioI2S は S3 で Internet・SD・SPIFFS から再生。PSRAM のリングバッファに HTTP の分割取得で溜めて MP3 を鳴らす部品もある | 音は「取りながら鳴らす」。アプリの側の部品で足りる（4.4） |
| HTTP の Range | 一部を取ると 206、範囲外は 416。サーバーは `Accept-Ranges` で対応を知らせる | 素材の取り寄せは Range で必要な所だけ取る |

出典は 8 章。

## 3. 採らないもの（理由）

- **PSRAM で直に実行（`elf_loader`）**: 今のアプリは Arduino と M5Unified ごと 1 つのファームとしてビルドしている。ELF にするには、ランチャー側に M5GFX・Wi-Fi・Arduino の記号を全部出すか、アプリを作り直すことになる。互換も ABI も保証されない（C++ のオブジェクトの受け渡しは安全でないと明記）。
- **機器から GitHub・NAS へ直に**: TLS の証明書の管理・リダイレクト・回数の制限・SMB/NFS の重さが機器にかかる。鍵を機器ごとに配る必要もある。ControlDeck を 1 つの口にした方が、取り込み・検証・監査が 1 か所で済む。
- **差分の OTA**: 3 面だった頃と違い、今は面を LRU で入れ替えるので、元の版が機器に残っている前提を置けない。
- **bmorcelli/Launcher に乗り換える**: design.md 2 章の判断のまま（StopWatch の画面・電源に対応していない）。

## 4. 設計

### 4.1 アプリの出どころと状態（両機種共通）

一覧は「SD（あれば）」「目録（つながれば）」「面」の 3 つを `id` で突き合わせて作る。

| 状態 | 意味 | 押したとき |
|---|---|---|
| 面にある | フラッシュに入っていて起動できる | そのまま起動（今と同じ） |
| 更新あり | SD または目録の sha256 が面と違う | 起動の操作で新しい版を入れてから起動（今の SD と同じ規則を目録にも） |
| SD だけ（CoreS3） | 面に無く SD にある | SD から写して起動（今と同じ） |
| **目録だけ（新）** | 面にも SD にも無く、目録にある | **その場で起動**（4.2）。印は雲 |
| 固定（新） | 利用者が「残す」とした | LRU で空けない |

- **LRU で空けてよいアプリ**を広げる。今は「SD に元がある」だけだが、「**最後に見た目録に、同じ id・同じ sha256 がある**」も足す。目録の id ごとの sha256 は NVS の台帳に控えておく（`g<offset>` などの新しいキー。既存のキーは変えない）。
- ただし**目録だけが正本のアプリは、目録につながっていないと戻せない**。家の外で困らないよう、空ける順は「SD に元がある → 目録だけに元がある」の順とし、固定は空けない。SD にも目録にも元の無いアプリ（ソースの無いコンパニオンなど）は今と同じく動かさない。
- 目録の件数の上限（機器側）は 32 件（2026-12-19。ControlDeck の GET /device/apps は件数の指定が無く全件を返す。ページ送りの口は未実装）。一覧はアイコンと説明も目録から受け取る（SD の `app.json` と同じ項目にそろえる）。

### 4.2 その場で起動（目録からの「ストリーミング起動」）— M5OS で実装済み（2026-12-19）

ランチャー時代の案（面へ書く）は M5OS では使わない（アプリは置き場の ELF）。M5OS の実装:

```
一覧の目録の行（置き場に無いアプリ）の詳細で「その場で起動」（USB: launch <id> net [keep|cut]）
 → osLaunchNet: 台帳・cdenv を書き、NVS cdlaunch の osreq に Net の要求を置いて再起動
      形 "2|<id>|<sha256>|<size>|<keep>|<stack>|<版>|<色>|<名前>|<url>"（src/osplan.h。従来の "<0|1>|<id>" も同じ関数で読める）
 → 再起動後 osRunEarly（画面の部品より前）:
    1. store::load で cfg（Wi-Fi・ControlDeck の住所・鍵）を読む
    2. ctl::wifiConnect: 前回の AP（NVS cdwfast: ssid・ch・bssid。shim と同じ記録）があれば直接つなぐ（4 秒）、駄目なら記録を消して通常の探し方。つながれば cdwfast を書く
    3. PSRAM の 4 バイト境界の受け皿（size ちょうど）へ sha256 を数えながら取る。全体の締め切り 30 秒 + 1MB あたり 20 秒（osplan::deadlineMs）。途中で切れたら 1 回だけやり直す
    4. sha256 が合ったときだけ次へ（要求に 16 進 64 桁の sha256 と size が無い物は、再起動後の take() が捨てる）
    5. 置き場へ写しを書く（既定は入・メニュー「その場起動の写し」か USB の netopt cache=0|1 で切る）。CoreS3 は SD があれば SD、無ければ本体の FAT。空きが ELF + 256KB 無ければ書かない。書けなくても起動は続ける。次回から置き場から起動できる
       同じ sha の写しがもうあれば書かない（cache=same(…)）。app.json は今の中身を引き継いで、目録から来た項目だけを上書きする（appstore::mergeJson。目録から入れる道も同じ）
    5'. スタック: 目録の stack が 0 なら置き場の app.json の stack（記録 `[os] net stack=<使う値>（目録 <目録の値>）`）
    6. Wi-Fi: 既定は「つないだまま」渡す（アプリが素材を取り寄せるときの接続待ちを省く）。keep=0（USB の launch … cut・目録の net_keep:false・netopt keep=0）なら切って渡す（アプリの内蔵 RAM を増やす）。優先順は launch の指定 > 目録の net_keep > netopt の設定 > 既定（つないだまま）
    7. elfrun::run（再配置の後に像の PSRAM を返す → app_main）
 → 失敗（Wi-Fi・取得・照合）は osRunErr に入れて一覧の結果の画面へ
```

- シリアルの記録（段ごとの時間）: `[os] net wifi=…ms get=…ms bytes=… sha=ok cache=<off|nospace|stored(sd|flash)|fail:…> store=…ms wifi_kept=0|1`。失敗は `cache=err:<理由>`。
- **先に PSRAM へ取りきってから実行する**ので、取る途中で切れても置き場は壊れない（写しは .part へ書き、sha256 が合ってから改名する `appstore::Writer`）。像の上限は 6MB（`appstore::kMaxElf`）。
- 2 回目からは置き場にあるので、通常の「起動」で動く。
- 目録の ELF には機種印 `M5OS-APP:1|<id>|<機種>|` が要る（ControlDeck の elf_assets.validate が、読み込み専用の領域にちょうど 1 つあるかを照合する）。`tools/build_apps.sh` が `elfapp.py --app-id` で全アプリに入れる。目録の `stack`・`save` は ControlDeck PR #1153（2026-12-19）から出る。
- 目録は `/apps?board=<機種>&kind=m5os` で取る（`ctl::fetchApps`・M5OS のときだけ）。`kind` を付けない旧い問い合わせでは、ControlDeck は旧ランチャーの bin と**同じ版**の ELF しか付けないため、bin の版が古いアプリ（コンパニオン: bin 0.5.2・ELF 0.6.0）や bin の無いアプリは「配信の ELF の情報が不正です」で その場で起動 できなかった（2026-12-19。StopWatch のコンパニオンを目録から起動 6/6・Wi-Fi つないだまま／切って・2 回目からは同じ sha で書かずに 6〜9 秒）。

- 実機の成功率と起動の時間は [perf-checklist.md 28 章](perf-checklist.md) に記録する。
- 起動の確認の印: アプリを 12 秒で止めると次の起動で「確認できず」（failed=1）、23 秒動かすと OS が印を書く（ChaosDiving が自分で書く 30 秒より前）。
- 今の「目録から入れる」（入れてから「今すぐ起動／あとで」を聞く）は残す。「今すぐ起動」は入れた置き場（Flash/SD）と id で起動する。
- 測ること（実機）: `tools/launchloop.py --where net` で成功率と起動時間（中央値・最大）を、`--where flash|sd` と比べる。Wi-Fi の keep と cut の内蔵 RAM の差は、アプリの起動の後の `[os] run … internal=` と `perf` で比べる。

### 4.3 素材（データ）の取り寄せ

アプリ本体と別に、大きな素材（絵・音・声・ステージ）を置く。**shim の共通の部品（`shim/launcher_assets.h`）が実装済み**（段 3 の一部）。利用者は何も設定しない。

```cpp
launcher::assets::begin("myapp", builtinTable, n);          // 道の順は自動（ランチャーが起動の直前に NVS cdenv へ書いた環境で決まる）
uint32_t sz; launcher::assets::size("voice/0012.opus", sz);
launcher::assets::read("voice/0012.opus", off, buf, n);     // SD → ストリーミング → 本体の順に試し、失敗したら次の道へ
```

環境（`cdenv`: `v`・`board`・`launcher`・`sd`・`net`・`id`・`abase`）の表と、古いランチャー・単体のときの落ち方は [app-guide.md](app-guide.md) 4.2。素材の区画の mmap（下の 2）は未実装で、入ったときは同じ口の裏側で使う（アプリは変えない）。

探す順（どこにあるかをアプリは知らなくてよい）:
1. **SD**（CoreS3）: `/apps/<id>/data/<path>`
2. **素材の区画**（両機種・任意・**未実装**）: アプリの面のすぐ後ろに、ランチャーが `d_<id>` の区画を作って素材の包みを置く。`esp_partition_mmap` で写像すれば、コピーせずに直に読める（絵に向く）。アプリと一緒に入り、LRU で一緒に空ける。大きさは `app.json` の `data_size` で宣言する。
3. **目録**（つながっているとき）: `GET <abase>`（= `<url>/api/v1/companion/device/apps/<id>/data/<path>`）を `Authorization: Bearer <機器の鍵>`・Range で取る。CoreS3 では「ファイル全体」を取れたとき SD にも書き残す（実装済み）。PSRAM のキャッシュ（LRU）はアプリ側。

- **StopWatch は 2 と 3**、CoreS3 は 1〜3、どれも駄目なら本体（埋め込み）。アプリのコードは同じ。今の実装は 1 → 3 → 本体。
- 素材の一覧（パス・大きさ・sha256）は目録の `data_manifest` で配る。取った素材は sha256 で確かめてから使う。
- **ランチャー自身は素材を読まない**（最小の BIOS のまま）。ランチャーがするのは、起動の直前に環境（`cdenv`）を書くことだけ。読むのは shim（アプリの中で動く小さな部品）。

### 4.4 音の流し方
- 音は Range で数十 KB ずつ取り、PSRAM のリングバッファに溜めて鳴らす。途切れの余裕は 1〜2 秒分。形式（Opus・MP3・ADPCM）はアプリが決める。CPU の重さと音質の兼ね合いは段 3 で測る。
- CoreS3 は一度鳴らした音を SD に残し、次からは SD から鳴らす。

### 4.5 ControlDeck の側
- **目録の取り込み元を増やす**: 今の管理者の登録（`PUT /companion/firmware`）に加え、GitHub Release（`firmware.bin`・`manifest.json`、Release API の `digest` と照合）と NAS のフォルダから取り込む。**機器は取り込み元を知らない**。
- **配信**: 像は今の `/companion/device/apps/{id}/bin`。素材は `/companion/device/apps/{id}/data/{path}`（Range・`Accept-Ranges: bytes`・機器の鍵）。
- **署名**: design.md 8 章の第 2 段（manifest を Ed25519 で署名・公開鍵はランチャーに埋め込み）を、目録だけが正本になるこの段階で入れる。取り込み元が増えるほど効く。

### 4.6 安全（今の決まりのまま）
- フラッシュへは `installer::Writer` だけが書く（先頭の 4KB は最後に書く・読み戻して照合・失敗したら先頭を消す）。
- 電池は充電中か 50% 以上（区画表を書き換える場合）。
- nvs・otadata・ランチャー・coredump は動かさない。区画表の書き換えは今の `ptable` の手順で行う。
- 素材の区画は data の区画なので、アプリの面の上限（16）には数えないが、区画表の項目（約 95）と面の領域を使う。領域が足りなければ、素材の区画を使わずに目録・SD から読む形へ自動で落とす。

## 5. 段取り（各段は PR を分け、測って効いたものだけ採る）

| 段 | 中身 | 確かめること | 機種 |
|---|---|---|---|
| 0 測る | 目録からの導入を「取る」「書く」に分けて時間を測る（1MB・3MB）。PSRAM に取りきる道の試作 | MB/s・PSRAM の空き・失敗の後始末 | 両方 |
| 1 共通の正本と面 | 4.1（目録だけの状態・LRU の範囲を広げる・固定・目録のページ送り）、4.2（その場で起動・CoreS3 は SD にも残す）。host 試験は `test_applru`・`test_sdcat` を広げる | 実機で、面を埋めて LRU が働くこと（15.8 で未確認の項目）、目録が切れたときの戻り | 両方 |
| 2 ControlDeck | 4.5（取り込み元・Range の配信・署名） | ControlDeck 側の試験・監査の記録 | — |
| 3 素材 | 4.3・4.4（shim の `asset`・素材の区画・音を流す）。ChaosWatch か SplashBox の一部の素材で試す | 読む速さ・音の途切れ・RAM の使用量 | 両方 |
| 4 圧縮（任意） | 段 0 で「取る」が詰まり所なら、zlib で送り ROM の `tinfl` で展開しながら書く | 時間が縮むか（縮まなければ採らない） | 両方 |

## 6. 維持するもの

- 目録からの導入（`ctl.cpp`・「今すぐ起動／あとで」）。
- SD の保管庫（`/apps/<id>/app.bin`・`app.json`）と、SD から入れる・更新ありの規則（14.3・15.1）。
- USB シリアルの転送（`sdremote.h`・`tools/sdctl.py`）。
- LRU の部品（`applru.h`）。広げるのは「空けてよい」の判定だけ。

## 7. まだ決めていないこと

- 「目録から入れたら SD にも残す」の既定（案は「入」）。
- 素材の区画の上限の大きさ（案: アプリごとに 4MB まで）。
- 署名の鍵の置き場所と、署名の無い像を入れるかどうか（案: 署名を入れた後は拒否。移行の間だけ警告）。

## 8. 出典

- Espressif `elf_loader`: https://components.espressif.com/components/espressif/elf_loader/versions/2.1.0/readme ・ https://github.com/espressif/esp-iot-solution/tree/master/components/elf_loader
- bmorcelli/Launcher: https://github.com/bmorcelli/Launcher ・ https://github.com/bmorcelli/Launcher/wiki/Explaining-the-project ・ https://newreleases.io/project/github/bmorcelli/Launcher/release/2.8.0
- 圧縮の OTA: https://github.com/vortigont/esp32-flashz ・ https://esp32.com/viewtopic.php?p=18097
- 差分の OTA: https://components.espressif.com/components/espressif/esp_delta_ota ・ https://github.com/ESP32-Musings/esp32_compressed_delta_ota_update
- Wi-Fi の速さ: https://docs.espressif.com/projects/esp-idf/en/v5.0.4/esp32s3/api-guides/wifi.html ・ https://esp32.com/viewtopic.php?p=141572 ・ https://esp32.com/viewtopic.php?p=83824
- 音: https://github.com/schreibfaul1/ESP32-audioI2S ・ https://components.espressif.com/components/mydazy/esp_mp3_player
- HTTP の Range: https://developer.mozilla.org/en-US/docs/Web/HTTP/Range_requests
