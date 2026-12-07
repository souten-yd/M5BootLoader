// アイコンの色・頭文字の試験（src/icon.h）。
// 目的: 絵を持たないアプリのアイコン（id から決まる色のグラデーション＋名前の頭文字）が、読める・変わらない・区別できることを確かめる。
//   - 同じ id はいつも同じ色（機器・起動が違っても同じ）。見本の 12 組に偏りなく散らばる。
//   - どの色でも白い頭文字が読める（色が明るすぎない）。上は下より明るい（上から光が当たった見え方）。
//   - アプリが名乗った色（"#RRGGBB"）も、白い字が読める明るさへ落とす。形が違う色は使わない。
//   - 頭文字は UTF-8 の 1 文字（日本語は 3 バイトを切らない）・英小文字は大文字。
// 根拠: 2026-12-07 利用者の依頼（アイコン表示。アイコンが無いときは名前と色から自動で作る）。
#include <map>
#include <string>
#include "../src/icon.h"
#include "check.h"

using namespace icon;

int main() {
  SECTION("色は id から決まり、変わらない");
  {
    Colors a = colorsFor("companion"), b = colorsFor("companion");
    CHECK(a.top == b.top && a.bottom == b.bottom);
    CHECK(hash("companion") == hash(std::string("companion")) && hash("a") != hash("b"));
  }
  SECTION("見本の 12 組: 白い字が読める・上が明るい・互いに違う");
  {
    for (int i = 0; i < kPaletteSize; i++) {
      CHECK(luma(kPalette[i].top) > luma(kPalette[i].bottom));
      CHECK(luma(kPalette[i].top) <= 200);       // 白（255）との差が残る
      CHECK(luma(kPalette[i].bottom) >= 60);     // 黒い背景に沈まない
      for (int j = 0; j < i; j++) CHECK(kPalette[i].top != kPalette[j].top);
    }
  }
  SECTION("id は 12 組に散らばる");
  {
    std::map<uint16_t, int> seen;
    const char *ids[] = {"companion", "chaoswatch", "chaoshead", "splashbox", "oiltimer", "clock", "timer", "paint", "music", "notes", "game1", "game2",
                         "a", "b", "c", "d", "e", "f", "app-1", "app-2", "app-3", "app_x", "zz", "radio"};
    for (auto *id : ids) seen[colorsFor(id).top]++;
    CHECK(seen.size() >= 9);                     // 24 個の id が 9 色以上に分かれる
    for (auto &kv : seen) CHECK(kv.second <= 5); // 1 色に固まらない
  }
  SECTION("入っていないアプリは色が沈む");
  {
    Colors c = colorsFor("companion"), d = dimmed(c);
    CHECK(luma(d.top) < luma(c.top) && luma(d.bottom) <= luma(c.bottom) + 8);
  }
  SECTION("名乗った色");
  {
    uint32_t rgb = 0;
    CHECK(parseColor("#FF8800", rgb) && rgb == 0xFF8800);
    CHECK(parseColor("0a84ff", rgb) && rgb == 0x0A84FF);
    CHECK(!parseColor("", rgb) && !parseColor("#FFF", rgb) && !parseColor("#GG0000", rgb) && !parseColor("#FF88001", rgb));
    Colors w = colorsFrom(0xFFFFFF);             // 白を名乗っても、白い字が読める
    CHECK(luma(w.top) <= 205 && luma(w.top) > luma(w.bottom));
    Colors k = colorsFrom(0x0A84FF);
    CHECK(luma(k.top) > luma(k.bottom));
  }
  SECTION("混ぜる");
  {
    CHECK(mix(0x0000, 0xFFFF, 0) == 0x0000 && mix(0x0000, 0xFFFF, 256) == 0xFFFF);
    CHECK(luma(mix(0x0000, 0xFFFF, 128)) > 100 && luma(mix(0x0000, 0xFFFF, 128)) < 150);
    CHECK(rgb565(255, 255, 255) == 0xFFFF && rgb565(255, 0, 0) == 0xF800 && rgb565(0, 0, 255) == 0x001F);
  }
  SECTION("頭文字");
  {
    CHECK(initial("ChaosWatch") == "C" && initial("chaoswatch") == "C" && initial("9ball") == "9");
    CHECK(initial("コンパニオン") == "コ" && initial("古い道具") == "古");
    CHECK(initial("  timer") == "T" && initial("! ChaosHead") == "C");
    CHECK(initial("") == "?" && initial("   ") == "?");
    CHECK(initial(std::string("\xE3\x82", 2)) == "?");   // 途中で切れた UTF-8 は使わない
  }
  SECTION("印は重ねられる");
  {
    uint8_t b = kUpdate | kSd | kLast;
    CHECK((b & kUpdate) && (b & kSd) && (b & kLast) && !(b & kAlert) && !(b & kNotInstalled));
  }
  DONE();
}
