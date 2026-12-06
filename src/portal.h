// 設定ページ（機器のアクセスポイント）。Wi-Fi・ControlDeck の住所・組み付けの番号は使う人がここで自分で入れる（コンパニオンの portal と同じ作り）。
// 保存先は cdwifi / cdctl（store.h）。司令塔・開発側は Wi-Fi のパスワードを知らない。
#pragma once
#include <Arduino.h>
#include "store.h"

namespace portal {
void begin(Cfg &cfg);        // アクセスポイントを立てる（SSID とパスワードは apName()/apPassword()）
void loop();                 // 呼び続ける
void end();
bool finished();             // 保存と組み付けが終わった
String apName();
String apPassword();
String lastMessage();        // 画面に出す 1 行
}  // namespace portal
