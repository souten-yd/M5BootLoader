// M5OS がアプリに見せるライブラリ（ヘッダを読むことで PlatformIO の依存の探索に載せ、部品をビルドさせる）。
// どの記号をリンクに残すかは tools/gen_keep.py が決める（ここは参照しない）。
#include <M5Unified.h>
#include <FS.h>
#include <SD.h>
#include <SPI.h>
#include <Wire.h>
#include <Preferences.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <NetworkClientSecure.h>
