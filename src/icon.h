// アプリのアイコンの「色・頭文字・印」を決める純粋な関数（機種にも実機にも依らない。host の単体試験: test/test_icon.cpp）。
// アプリが絵（32×32 の RGB565）を持たないとき、ランチャーは id から決まる色のグラデーションに、名前の頭文字を載せて描く。
// 同じ id はいつも同じ色（機器が違っても同じ）。描くのは draw.h。
#pragma once
#include <cstdint>
#include <string>

namespace icon {

constexpr uint16_t rgb565(int r, int g, int b) { return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)); }
constexpr int r8(uint16_t c) { return ((c >> 11) & 0x1F) * 255 / 31; }
constexpr int g8(uint16_t c) { return ((c >> 5) & 0x3F) * 255 / 63; }
constexpr int b8(uint16_t c) { return (c & 0x1F) * 255 / 31; }
// a と b を混ぜる（t = 0 で a、256 で b）
constexpr uint16_t mix(uint16_t a, uint16_t b, int t) {
  return rgb565(r8(a) + (r8(b) - r8(a)) * t / 256, g8(a) + (g8(b) - g8(a)) * t / 256, b8(a) + (b8(b) - b8(a)) * t / 256);
}
// 明るさ（0〜255。目に見える明るさの近似）
constexpr int luma(uint16_t c) { return (r8(c) * 299 + g8(c) * 587 + b8(c) * 114) / 1000; }

// FNV-1a（32 ビット）
inline uint32_t hash(const std::string &s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) { h ^= c; h *= 16777619u; }
  return h;
}

struct Colors {
  uint16_t top, bottom;   // 上から下へのグラデーション
};

// 見本の 12 組（上 → 下）。白い頭文字が読める明るさに収めてある（test_icon が確かめる）
constexpr int kPaletteSize = 12;
constexpr Colors kPalette[kPaletteSize] = {
    {rgb565(84, 190, 250), rgb565(0, 110, 240)},     // 青
    {rgb565(104, 214, 110), rgb565(30, 150, 60)},    // 緑
    {rgb565(255, 176, 64), rgb565(240, 110, 10)},    // 橙
    {rgb565(255, 118, 128), rgb565(220, 36, 76)},    // 赤
    {rgb565(196, 136, 255), rgb565(124, 64, 224)},   // 紫
    {rgb565(84, 214, 204), rgb565(14, 146, 158)},    // 青緑
    {rgb565(128, 146, 255), rgb565(64, 64, 204)},    // 藍
    {rgb565(240, 196, 60), rgb565(206, 140, 6)},     // 黄
    {rgb565(250, 124, 214), rgb565(190, 44, 160)},   // 桃
    {rgb565(170, 212, 70), rgb565(96, 160, 24)},     // 黄緑
    {rgb565(222, 160, 114), rgb565(154, 90, 56)},    // 銅
    {rgb565(146, 170, 196), rgb565(74, 98, 134)},    // 鋼
};
// id から決まる色（見本の 12 組のどれか）。同じ id はいつも同じ色
inline Colors colorsFor(const std::string &id) {
  uint32_t h = hash(id);
  h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;   // 短い id でも散らばるよう混ぜる
  return kPalette[h % kPaletteSize];
}
// アプリが名乗った色（0xRRGGBB）から作る。上は少し明るく、下は深く。明るすぎる色は白い字が読めるところまで落とす
inline Colors colorsFrom(uint32_t rgb) {
  int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
  int l = (r * 299 + g * 587 + b * 114) / 1000;
  if (l > 170) { r = r * 170 / l; g = g * 170 / l; b = b * 170 / l; }
  auto up = [](int v) { return v + (255 - v) * 28 / 100; };
  return {rgb565(up(r), up(g), up(b)), rgb565(r * 62 / 100, g * 62 / 100, b * 62 / 100)};
}
// "#RRGGBB"（または "RRGGBB"）を読む。形が違えば false
inline bool parseColor(const std::string &s, uint32_t &rgb) {
  size_t i = (!s.empty() && s[0] == '#') ? 1 : 0;
  if (s.size() - i != 6) return false;
  uint32_t v = 0;
  for (; i < s.size(); i++) {
    char c = s[i];
    int d = (c >= '0' && c <= '9') ? c - '0' : (c >= 'a' && c <= 'f') ? c - 'a' + 10 : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
    if (d < 0) return false;
    v = (v << 4) | (uint32_t)d;
  }
  rgb = v;
  return true;
}
// メニュー（歯車）のタイルの色
constexpr Colors kMenuColors = {rgb565(110, 116, 130), rgb565(52, 56, 68)};

// まだ入っていないアプリは、色を沈める（背景の灰へ寄せる）
inline Colors dimmed(Colors c) {
  const uint16_t grey = rgb565(40, 42, 50);
  return {mix(c.top, grey, 150), mix(c.bottom, grey, 150)};
}

// 名前の頭文字（UTF-8 の 1 文字）。英小文字は大文字にする。空なら "?"
inline std::string initial(const std::string &name) {
  size_t i = 0;
  while (i < name.size() && (name[i] == ' ' || name[i] == '!')) i++;
  if (i >= name.size()) return "?";
  unsigned char c = (unsigned char)name[i];
  size_t n = c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : (c >= 0xC0 ? 2 : 1));
  if (i + n > name.size()) return "?";
  std::string out = name.substr(i, n);
  if (n == 1 && out[0] >= 'a' && out[0] <= 'z') out[0] = (char)(out[0] - 'a' + 'A');
  return out;
}

// アイコンの小さな印（状態）。重ねて持てる
enum Badge : uint8_t {
  kNone = 0,
  kUpdate = 1,        // 更新あり（右上・橙の上向き矢印）
  kNotInstalled = 2,  // 本体に入っていない（右下・下向き矢印。アイコンの色も沈める）
  kSd = 4,            // SD カードにある（左下・「SD」）
  kLast = 8,          // 前回起動した（左上・緑の三角）
  kSync = 32,         // 素材（SD）の更新あり（右側・青い小さな丸の下向き矢印。控えめ）
  kAlert = 16,        // 前回の起動に失敗・ランチャーの更新が必要（右上・赤の「!」。更新ありより優先）
};

}  // namespace icon
