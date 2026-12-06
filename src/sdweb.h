// Wi-Fi から SD へ書く HTTP サーバー（CoreS3）。メニューの「Wi-Fi 転送」で起動する。別のタスクで動き、SD は sdlock で直列にする。
// 認証: 起動のたびに 6 桁の暗証番号（画面に出す）。API は ヘッダ X-PIN（ブラウザの download だけ ?pin=）。5 回違うと 60 秒は受け付けない。
// 住所:
//   GET  /                       ブラウザ用の 1 ページ（暗証番号を入れて使う）
//   GET  /api/ping               {"ok":1,"xfer":1,"launcher":"…"}（暗証番号なし。転送の道具が探すため）
//   GET  /api/ls?path=/dir       直下の一覧 {"path":…,"items":[{"n":名前,"d":0|1,"s":大きさ}]}
//   GET  /api/apps               SD のアプリ（/apps/*/app.json）の一覧
//   PUT  /api/sd/<path>          本体 = ファイルの中身（Content-Length 必須）。.tmp に書き、任意のヘッダ X-CRC32（16 進）で照合して置き換え
//   GET  /api/sd/<path>          ダウンロード
//   DELETE /api/sd/<path>        消す（フォルダは中身ごと）
//   POST /api/mkdir?path=/dir    フォルダを作る
//   POST /api/register/<id>?name=…&version=…&description=…   /apps/<id>/app.bin から sha256 を計算して app.json を作る・更新する
#pragma once
#include <Arduino.h>

namespace sdweb {

struct Status {
  volatile bool active = false;       // 転送中
  volatile uint32_t bytes = 0, total = 0;   // 今のファイルの進み
  volatile uint32_t files = 0;        // 起動してから受け取ったファイル数
  volatile uint32_t totalBytes = 0;   // 起動してから受け取った量
  volatile uint32_t appsRev = 0;      // /apps が変わるたびに増える（終了後に一覧を読み直す目印）
  volatile uint32_t badPins = 0;
  char current[64] = {0};
  char lastError[48] = {0};
};

bool begin(uint16_t port = 80);   // Wi-Fi は呼び出し側が先につなぐ。暗証番号を作ってタスクを起こす
void end();
bool running();
String pin();
const Status &status();

}  // namespace sdweb
