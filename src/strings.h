// 画面に出す文言の表（ここ 1 か所）。言い回しを直すときはここだけを直す。
// 決まり: 短く・ふつうの言い方（スマートフォンで見慣れた語）。「です・ます」でそろえ、内部の語（面・区画・目録・組み付け）は出さない。
//   字が無い記号（› など）は使わない（lgfxJapanGothicP に無い字は □ になる）。
//   入れる → インストール / 更新 → アップデート / 目録 → アプリ一覧・配信 / 組み付け → 登録 / 住所 → アドレス
// %s・%d が入るものは main.cpp の tf()（printf と同じ）で埋める。USB シリアルの応答と診断の JSON はここに含めない（機械が読む）。
#pragma once

namespace tx {

// ---- 共通のボタン
constexpr const char *kBack = "戻る";
constexpr const char *kCancel = "キャンセル";
constexpr const char *kLater = "あとで";
constexpr const char *kMenu = "メニュー";
constexpr const char *kApps = "アプリ";

// ---- 操作の手がかり（StopWatch の下の端。色の丸がスイッチの色）
constexpr const char *kHintNext = "次へ";
constexpr const char *kHintPrev = "前へ";
constexpr const char *kHintSelect = "決定";
constexpr const char *kHintOpen = "開く";
constexpr const char *kHintBack = "戻る";
constexpr const char *kHintClock = "時計";
constexpr const char *kHintLong = "長押し";
// CoreS3 の下の帯
constexpr const char *kBarPrev = "前へ";
constexpr const char *kBarNext = "次へ";
constexpr const char *kBarSelect = "決定";
constexpr const char *kBarBack = "戻る";

// ---- 時計・上の帯
constexpr const char *kClockUnset = "時刻が未設定です";
constexpr const char *kCharging = "充電中";
constexpr const char *kDateFmt = "%d月%d日（%s）";
constexpr const char *kWeekdays[] = {"日", "月", "火", "水", "木", "金", "土"};
constexpr const char *kFailedUnconfirmed = "前回の起動を確認できませんでした";
constexpr const char *kFailedCompact = "アプリの詰め直しが途中です";
constexpr const char *kFailedCrashFmt = "前回は異常終了しました（%s）";

// ---- ホーム（アイコン）の状態の 1 行
constexpr const char *kUnknownAppFmt = "名前のないアプリ（%s）";
constexpr const char *kStInstalledFmt = "v%s";
constexpr const char *kStInstalledSdFmt = "v%s ・ SD にもあります";
constexpr const char *kStUpdateFmt = "アップデートあり  v%s";
constexpr const char *kStSdUpdateFmt = "SD に新しい版  v%s";
constexpr const char *kStNotInstalledFmt = "未インストール  v%s";
constexpr const char *kStNotInstalled = "未インストール";
constexpr const char *kStSdOnlyFmt = "SD カードにあります  v%s";
constexpr const char *kStBlocked = "ランチャーの更新が必要です";
constexpr const char *kStFailed = "前回は起動に失敗しました";
constexpr const char *kStMenu = "設定・アプリ一覧の更新・診断";
constexpr const char *kHomeEmptyReady = "アプリがありません。メニューからアプリ一覧を更新してください";
constexpr const char *kHomeEmptySetup = "ControlDeck の「設定 > コンパニオン機器」から USB で登録してください";
constexpr const char *kFreeFmt = "空き %s";

// ---- アプリの詳細
constexpr const char *kDtInstalledFmt = "v%s ・ %s（領域 %s）";
constexpr const char *kDtInstalledShortFmt = "v%s ・ %s";          // 小さい画面
constexpr const char *kDtNotInstalled = "未インストール";
constexpr const char *kDtNoCatalog = "配信されていません";
constexpr const char *kDtNewerFmt = "新しい版 v%s（%s）";
constexpr const char *kDtNewerShortFmt = "新 v%s（%s）";
constexpr const char *kDtSrcCat = "目録";
constexpr const char *kDtSrcSd = "SD";
constexpr const char *kDtLatest = "最新です";
constexpr const char *kDtLatestNoCat = "最新（目録未取得）";
constexpr const char *kBoot = "起動";
constexpr const char *kBootReturns = "終了するとランチャーに戻ります";
constexpr const char *kBootNoReturn = "戻れません（USB が必要）";
constexpr const char *kBootSdUpdate = "SD の新しい版に入れ替えて起動";
constexpr const char *kSdBoot = "SD から起動";
constexpr const char *kSdBootOld = "SD の古い版で起動";
constexpr const char *kDtCatalogNotRead = "目録は未取得";
constexpr const char *kBootFromSd = "SD から本体へ写して起動";
constexpr const char *kUpdSubCatFmt = "v%s を入れます";
constexpr const char *kUpdSubCatSdFmt = "v%s を入れ、SD も新しくします";
constexpr const char *kUpdSubSdFmt = "SD の v%s を本体へ写します";
constexpr const char *kUpdSubWriteSd = "SD の写しを新しくします";
constexpr const char *kPgSdCopy = "SD の写しを新しくしています";
constexpr const char *kPgSdVerify = "SD の写しを照合中";
constexpr const char *kResSdCopyTitle = "SD の写しを新しくしました";
constexpr const char *kResSdCopiedFmt = "%s の SD の写しを v%s にしました。";
constexpr const char *kResSdCopyFailed = "SD の写しを書けませんでした";
constexpr const char *kResSdCopyAlso = " SD の写しも新しくしました。";
constexpr const char *kResSdCopyFailNoteFmt = " SD の写しは書けませんでした（%s）。";
constexpr const char *kInstall = "インストール";
constexpr const char *kUpdate = "アップデート";
constexpr const char *kWhyNoCatalog = "配信されていません";
constexpr const char *kWhyBlocked = "先にランチャーの更新が必要です";
constexpr const char *kWhyNotReady = "先に ControlDeck へ登録してください";
constexpr const char *kWhyLatest = "最新版です";
constexpr const char *kDelete = "削除";

// ---- 確認
constexpr const char *kDelTitle = "削除しますか？";
constexpr const char *kDelBody1 = "本体から削除します。";
constexpr const char *kDelBody2 = "あとでもう一度インストールできます。";
constexpr const char *kDelDo = "削除する";
constexpr const char *kNoReturnTitle = "ランチャーに戻れないアプリです";
constexpr const char *kNoReturnBody1 = "起動すると、自動では戻れません。";
constexpr const char *kNoReturnBody2 = "戻すには USB 接続が必要です。";
constexpr const char *kNoReturnGo = "それでも起動する";

// ---- メニュー
constexpr const char *kMenuSetup = "接続の設定";
constexpr const char *kMenuRefresh = "アプリ一覧を更新";
constexpr const char *kMenuTime = "時刻を合わせる";
constexpr const char *kMenuAutoOn = "自動起動  オン";
constexpr const char *kMenuAutoOff = "自動起動  オフ";
constexpr const char *kMenuSdScan = "SD カードを再読み込み";
constexpr const char *kMenuTouch = "タッチの補正";
constexpr const char *kMenuTouchOn = "補正あり";
constexpr const char *kMenuTouchOff = "補正なし";
constexpr const char *kMenuDiag = "診断・空き容量";

// ---- タッチの補正（design.md 22 章）
constexpr const char *kTcTitle = "タッチの補正";
constexpr const char *kTcHow = "押す位置がずれるとき";
constexpr const char *kTcHowSub = "5 つの印を順に押します";
constexpr const char *kTcStart = "補正を始める";
constexpr const char *kTcReset = "初期値に戻す";
constexpr const char *kTcResetSub = "補正をやめます";
constexpr const char *kTcNowOn = "今は補正あり";
constexpr const char *kTcNowOff = "今は補正なし";
constexpr const char *kTcPrompt = "印の中心を押す";
constexpr const char *kTcStepFmt = "%d / %d";
constexpr const char *kTcCancelKeys = "ボタンでやめる";
constexpr const char *kTcCancelTouch = "やめる";
constexpr const char *kTcResultTitle = "補正の結果";
constexpr const char *kTcBeforeFmt = "補正の前  ずれ %.1f px";
constexpr const char *kTcAfterFmt = "補正の後  ずれ %.1f px";
constexpr const char *kTcSave = "保存する";
constexpr const char *kTcAgain = "やり直す";
constexpr const char *kTcQuit = "やめる";
constexpr const char *kTcFailTitle = "補正できませんでした";
constexpr const char *kTcFailFar = "押した位置が印から遠すぎます。印の中心を押してください";
constexpr const char *kTcFailScale = "押した位置の広がりが不自然です。もう一度やり直してください";
constexpr const char *kTcFailShift = "補正が大きすぎます。もう一度やり直してください";
constexpr const char *kTcFailDegenerate = "押した位置が足りません。もう一度やり直してください";
constexpr const char *kNtTcSaved = "補正を保存しました";
constexpr const char *kNtTcSaveFail = "補正を保存できませんでした";
constexpr const char *kNtTcCleared = "補正を初期値に戻しました";
constexpr const char *kNtTcQuit = "補正をやめました";

// ---- 診断
constexpr const char *kDiagTitle = "診断";
constexpr const char *kDiagSend = "診断を送信";
constexpr const char *kDiagSendTo = "ControlDeck へ送ります";
constexpr const char *kDiagLauncherFmt = "ランチャー %s";
constexpr const char *kDiagBatteryFmt = "電池 %d%%%s";
constexpr const char *kDiagBoots = "起動の記録";
constexpr const char *kDiagBootsFmt = "試行 %u 回 ・ 成功 %u 回%s";
constexpr const char *kDiagLink = "接続";
constexpr const char *kDiagLinkFmt = "Wi-Fi %s ・ %s";
constexpr const char *kDiagSd = "SD カード";
constexpr const char *kDiagSdNone = "アプリなし（カードなし、または /apps が空）";
constexpr const char *kDiagSdFmt = "アプリ %d 件";
constexpr const char *kDiagFree = "空き容量";
constexpr const char *kDiagFreeFmt = "合計 %s ・ 連続 %s";
constexpr const char *kDiagSlotEmpty = "（空）";

// ---- 接続の設定（読むだけ。書くのは ControlDeck が USB で）
constexpr const char *kSetupTitle = "接続の設定";
constexpr const char *kSetupHow = "ControlDeck から登録します";
constexpr const char *kSetupHowSub = "設定 > コンパニオン機器 > 登録";
constexpr const char *kSetupWifi = "Wi-Fi";
constexpr const char *kSetupWifi2 = "予備の Wi-Fi";
constexpr const char *kNone = "なし";
constexpr const char *kSetupUrl = "ControlDeck のアドレス";
constexpr const char *kSetupPair = "機器の登録";
constexpr const char *kSetupPairedFmt = "登録済み（%s）";
constexpr const char *kUnset = "未設定";
constexpr const char *kPaired = "登録済み";
constexpr const char *kUnpaired = "未登録";

// ---- 結果
constexpr const char *kResInstalled = "インストール完了";
constexpr const char *kResInstallFailed = "インストール失敗";
constexpr const char *kResNoSpace = "空きが足りません";
constexpr const char *kResSdFailed = "SD の読み込み失敗";
constexpr const char *kResDeleted = "削除しました";
constexpr const char *kResDeletedFmt = "%s を削除しました。";
constexpr const char *kResInstalledFmt = "%s v%s（%s）";
constexpr const char *kResEvictedFmt = " 空きを作るため、%s を本体から外しました（SD から戻せます）。";
constexpr const char *kResTableFailed = "区画表を更新できませんでした。もう一度お試しください。";
constexpr const char *kBootNow = "今すぐ起動";
// ---- ELF の起動・取得の失敗（os/appstore.h・main.cpp の M5OS。osRunErr と結果の画面に出る）
constexpr const char *kErrNoSha = "app.json に sha256 がありません。入れ直してください";
constexpr const char *kErrElfInfo = "配信の ELF の情報（sha256・大きさ）が不正です";
constexpr const char *kErrBadSize = "大きさが不正です";
constexpr const char *kErrCancelled = "中止しました";
constexpr const char *kErrDlTimeout = "取得が時間切れです";
constexpr const char *kPgDlCancel = "ボタンかタッチで中止";
// ---- 目録からその場で起動（置き場に書かずに取って動かす。docs/streaming.md 4.2）
constexpr const char *kNetBoot = "その場で起動";
constexpr const char *kNetBootSub = "インストールせずに取って動かす";
constexpr const char *kMenuNetCacheOn = "その場起動の写し  オン";
constexpr const char *kMenuNetCacheOff = "その場起動の写し  オフ";
constexpr const char *kErrNetCfg = "Wi-Fi の設定がありません";
constexpr const char *kErrNetWifi = "Wi-Fi につながりません";
constexpr const char *kErrNetMem = "メモリが足りません";
constexpr const char *kErrNetSha = "取ったアプリの sha256 が一致しません";
constexpr const char *kErrNetBadElf = "配信の ELF の情報が不正です";
// ---- アプリの詰め直し（空きが細切れで入らないとき。アプリを先頭側へ寄せて、連続した空きを作る）
constexpr const char *kResCompacted = "空きをまとめました";
constexpr const char *kResCompactedFmt = "%s を動かして、空きをまとめました。%s";
constexpr const char *kResCompactResumed = "途中で止まっていた空きのまとめを、終わらせました。";
constexpr const char *kResCompactFailed = "空きをまとめられません";
constexpr const char *kResCompactFailedText = "途中で止まりました。入っているアプリは無事です。もう一度お試しください。";
constexpr const char *kThenInstall = "もう一度インストールしてください。";
constexpr const char *kThenSelf = "もう一度ランチャーのアップデートをしてください。";
constexpr const char *kThenAgain = "";

// ---- 入らないときの説明
constexpr const char *kNsNeedFmt = "%s には %s 必要です。";
constexpr const char *kNsMsgFmt = "%s。不要なアプリを削除してください。";
constexpr const char *kNsFragFmt = "空きは合計 %s ありますが、連続した空きは %s です。";
constexpr const char *kNsShortFmt = "連続した空きは %s で、あと %s 足りません。";
constexpr const char *kNsNoHint = "どのアプリを削除しても入りません。";
constexpr const char *kNsHint = "次のどれかを削除すると入ります: ";
constexpr const char *kNsUnknownApp = "名前のないアプリ";

// ---- 進み具合
constexpr const char *kPgInstall = "インストール中";
constexpr const char *kPgKeepPower = "電源を切らないでください";
constexpr const char *kPgCompact = "アプリを詰め直しています";
constexpr const char *kPgCompactFmt = "%d / %d  %s";
constexpr const char *kPgWifi = "Wi-Fi に接続中";
constexpr const char *kPgCatalog = "アプリ一覧を取得中";
constexpr const char *kPgSdRead = "SD カードを読み込み中";
constexpr const char *kPgVerify = "照合中";
// 目録の更新待ち（ControlDeck が GitHub から取り込んでいる間・design.md 7.4）
constexpr const char *kPgCatUpdating = "目録を更新しています";
constexpr const char *kPgCatUpdatingFmt = "%s %s を取得中";
constexpr const char *kPgCatUpdatingGeneric = "GitHub から取り込み中";
constexpr const char *kPgCatElapsedFmt = "経過 %d 秒";
constexpr const char *kPgCatCancelKeys = "ボタンかタッチで待つのをやめる";
constexpr const char *kPgCatCancelTouch = "画面にタッチで待つのをやめる";

// ---- 自動起動の前の画面
constexpr const char *kSplashBoot = "を起動します";
constexpr const char *kSplashStayKeys = "ボタンかタッチでキャンセル";
constexpr const char *kSplashStayTouch = "画面にタッチでキャンセル";
constexpr const char *kSplashApp = "アプリ";

// ---- 知らせ（1 行）
constexpr const char *kNtBatteryFmt = "電池が %d%% です。充電するか、50% 以上にしてください";
constexpr const char *kNtWifiUnset = "Wi-Fi が未設定です";
constexpr const char *kNtWifiFail = "Wi-Fi に接続できません";
constexpr const char *kNtNeedSetup = "先に ControlDeck から USB で登録してください";
constexpr const char *kNtCatalogFailFmt = "アプリ一覧を取得できません: %s";
constexpr const char *kNtCatalogFmt = "アプリ %d 件";
constexpr const char *kNtCatalogWaitTimeout = "更新を待てませんでした。今の一覧を出します";
constexpr const char *kNtCatalogWaitFail = "更新の確認に失敗しました。今の一覧を出します";
constexpr const char *kNtTableRead = "区画表を読み取れません";
constexpr const char *kNtNoCatalog = "配信されていません";
constexpr const char *kNtBlocked = "先にランチャーのアップデートが必要です（メニュー）";
constexpr const char *kNtSdMissing = "SD カードにありません";
constexpr const char *kNtSdNotFound = "SD カードが見つかりません";
constexpr const char *kNtSdCountFmt = "SD カードにアプリ %d 件";
constexpr const char *kNtTimeOkFmt = "時刻を合わせました（%s）";
constexpr const char *kNtTimeFail = "時刻を合わせられませんでした";
constexpr const char *kNtDiagSent = "ControlDeck へ送信しました";
constexpr const char *kNtDiagFail = "送信できませんでした";
constexpr const char *kNtTableWriteFail = "区画表を更新できませんでした。アプリだけ無効にしました";
constexpr const char *kNtMigrateLater = "領域の整理は、充電中か電池 50% 以上のときに行います";


// ---- ランチャーのアップデート（自己更新・design.md 19 章）
constexpr const char *kMenuSelf = "ランチャーのアップデート";
constexpr const char *kSelfName = "新しいランチャー";
constexpr const char *kSelfAvailFmt = "v%s があります";
constexpr const char *kSelfLatestFmt = "最新です（v%s）";
constexpr const char *kSelfCheck = "新しい版を確認します";
constexpr const char *kStMenuSelfFmt = "ランチャーのアップデートあり  v%s";
constexpr const char *kNtSelfAvailFmt = "ランチャー v%s があります（メニュー）";
constexpr const char *kNtSelfLatest = "ランチャーは最新です";
constexpr const char *kNtSelfNone = "ランチャーの配信はありません";
constexpr const char *kNtSelfFailFmt = "ランチャーの配信を確認できません: %s";
constexpr const char *kSelfTitle = "ランチャーのアップデート";
constexpr const char *kSelfFromToFmt = "v%s から v%s へ";
constexpr const char *kSelfBody1 = "途中で数回、再起動します";
constexpr const char *kSelfBody2 = "終わるまで電源を切らないでください";
constexpr const char *kSelfGo = "アップデートする";
constexpr const char *kPgSelfDownload = "ランチャーを取得中";
constexpr const char *kPgSelfVerify = "ランチャーを照合中";
constexpr const char *kPgSelfCopy = "ランチャーを書き込み中";
constexpr const char *kPgSelfWait = "充電してください";
constexpr const char *kPgSelfWaitFmt = "電池が %d%% です。アップデートの続きを待っています";
constexpr const char *kResSelfOk = "アップデート完了";
constexpr const char *kResSelfOkFmt = "ランチャーは v%s になりました。";
constexpr const char *kResSelfFailed = "アップデート失敗";
constexpr const char *kResSelfFailFmt = "ランチャーは v%s のままです。%s";
constexpr const char *kSelfAborted = "新しいランチャーを起動できなかったため、元に戻しました。";
constexpr const char *kSelfInterrupted = "途中で止まったため、取りやめました。もう一度お試しください。";
constexpr const char *kSelfNotFactory = "いまは更新の途中です";
constexpr const char *kRjBadOffer = "配信の情報が正しくありません";
constexpr const char *kRjTooLarge = "ランチャーが大きすぎます";
constexpr const char *kRjTooSmall = "ランチャーではありません";
constexpr const char *kRjNotNewer = "新しい版ではありません";
constexpr const char *kRjSha = "ダウンロードした内容が一致しません";
constexpr const char *kRjNotImage = "ランチャーの検査に失敗しました";
constexpr const char *kRjBoard = "別の機種のランチャーです";
constexpr const char *kRjVersion = "版が配信の情報と違います";
constexpr const char *kRjNoMark = "ランチャーではありません";


// ---- 素材の更新（SD・CoreS3。design.md 20 章）
constexpr const char *kSyncItem = "素材を更新";
constexpr const char *kSyncItemSub = "SD の素材を最新にします";
constexpr const char *kSyncAvailFmt = "更新あり（%s）";
constexpr const char *kSyncTitle = "素材を更新しますか？";
constexpr const char *kSyncBodyFmt = "%d 件 ・ %s";
constexpr const char *kSyncEtaFmt = "約 %sかかります";
constexpr const char *kSyncGo = "更新する";
constexpr const char *kSyncInstTitle = "インストールしますか？";
constexpr const char *kSyncInstBodyFmt = "アプリ %s ＋ 素材 %s";
constexpr const char *kSyncInstGo = "素材もインストール";
constexpr const char *kSyncLaunchTitle = "素材の更新があります";
constexpr const char *kSyncLaunchBodyFmt = "更新の大きさ %s";
constexpr const char *kSyncLaunchGo = "更新してから起動";
constexpr const char *kSyncLaunchSkip = "このまま起動";
constexpr const char *kDurLess = "1 分";
constexpr const char *kDurMinFmt = "%d 分";
constexpr const char *kDurHourFmt = "%d 時間 %d 分";
constexpr const char *kPgSyncIndex = "素材の一覧を受け取り中";
constexpr const char *kPgSyncCheck = "SD の素材を確認中";
constexpr const char *kPgSyncFetch = "素材を取り込み中";
constexpr const char *kPgSyncDelete = "古い素材を整理中";
constexpr const char *kPgSyncWait = "少し待っています";
constexpr const char *kPgSyncRowsFmt = "%d 件";
constexpr const char *kPgSyncCountFmt = "%d / %d 件";
constexpr const char *kPgSyncEtaFmt = " ・ 残り %s";
constexpr const char *kPgSyncHintRateFmt = "%s/秒 ・ タッチで中止";
constexpr const char *kPgSyncFailedFmt = " ・ 失敗 %d";
constexpr const char *kPgSyncWaitFmt = "混み合っています。%d 秒待ちます";
constexpr const char *kPgSyncTouch = "画面にタッチで中止";
constexpr const char *kPgSyncConfirm = "もう一度タッチで中止（3 秒以内）";
constexpr const char *kResSyncOk = "素材を更新しました";
constexpr const char *kResSyncOkFmt = "%d 件、%s を取り込みました。";
constexpr const char *kResSyncCancel = "中止しました";
constexpr const char *kResSyncResume = "もう一度「素材を更新」を押すと、続きから取り込みます。";
constexpr const char *kResSyncWifi = "Wi-Fi が切れました";
constexpr const char *kResSyncPartial = "一部を取り込めませんでした";
constexpr const char *kResSyncPartialFmt = "%d 件が失敗しました。もう一度「素材を更新」を押すと、その分を取り込み直します。";
constexpr const char *kResSyncFail = "素材を更新できません";
constexpr const char *kResSyncNoSpace = "SD の空きが足りません";
constexpr const char *kResSyncNoSpaceFmt = "あと %s 必要です。不要なファイルを消してください。";
constexpr const char *kNtSyncLatest = "素材は最新です";
constexpr const char *kNtSyncNone = "このアプリに素材はありません";
constexpr const char *kNtSyncCancelled = "中止しました";
constexpr const char *kNtSyncFailFmt = "素材を更新できません: %s";

}  // namespace tx
