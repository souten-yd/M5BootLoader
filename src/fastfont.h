// 日本語 font（lgfxJapanGothicP・U8g2 形式）の「字を探す時間」を無くす包み。
// 理由（2026-12-08 CoreS3 実測: ホーム 1 コマの描画に 135ms）: U8g2 形式は、1 字を探すたびに font の中を先頭から順にたどる
//   （かな・漢字で 1.2〜4KB。host で数えた値）。font は flash にあり、flash の読み出しは PSRAM と同じデータキャッシュ（32KB）を通る。
//   画面のスプライト（PSRAM・150〜430KB）を塗るたびにキャッシュが入れ替わるので、たどる分がほぼ毎回 flash の読み直しになる。
//   1 字は「幅を測る」「描く」で 2〜3 回探すので、数十字の画面で 100ms を超える。
// 対策: 使った字だけを、内蔵 RAM（キャッシュを通らない）の小さな U8g2 font として持つ。探す先は RAM の数十〜数百字だけになる。
//   描く処理は M5GFX の U8g2font をそのまま使う（RAM の font を渡すだけ。字の形・位置は元と同じ）。
//   RAM が足りない・上限（1 つの大きさにつき字の分 8KB。4 つの大きさと英数字の部分を合わせて最大 約 45KB）を超えた字は、
//   元の font で描く（遅いだけで、表示は同じ）。内蔵 RAM の空きが 64KB を切っているときも増やさない。
// host でも同じコードが動く（tools/uishot。stats() で「flash をたどった回数とバイト数」を数える）。
#pragma once
#if defined(ARDUINO)
#include <M5GFX.h>
#else
#include <lgfx/v1/LGFX_Sprite.hpp>
#include <lgfx/v1/lgfx_fonts.hpp>
#endif
#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace fastfont {

struct Stats {
  uint32_t lookups = 0;     // 字を探した回数
  uint32_t walks = 0;       // そのうち flash の font をたどった回数（RAM に無かった）
  uint32_t walkBytes = 0;   // たどったバイト数
  uint32_t glyphs = 0;      // RAM に持っている字の数
  uint32_t ramBytes = 0;    // RAM の使用量
  uint32_t fallbacks = 0;   // RAM に入れられず、元の font で描いた回数
};
inline Stats &stats() {
  static Stats s;
  return s;
}

class Font : public lgfx::IFont {
 public:
  // rom = U8g2 形式の font の先頭（lgfx_font_japan_gothic_p_16 など）。maxGlyphBytes = RAM に持つ字の上限
  explicit Font(const uint8_t *rom, size_t maxGlyphBytes = 8 * 1024) : _rom(rom), _romFont(rom), _limit(maxGlyphBytes) {}

  font_type_t getType(void) const override { return ft_u8g2; }
  void getDefaultMetric(lgfx::FontMetrics *m) const override {
    if (ready()) lgfx::U8g2font(_ram).getDefaultMetric(m);
    else _romFont.getDefaultMetric(m);
  }
  bool updateFontMetric(lgfx::FontMetrics *m, uint16_t c) const override {
    if (ensure(c)) return lgfx::U8g2font(_ram).updateFontMetric(m, c);
    return _romFont.updateFontMetric(m, c);
  }
  size_t drawChar(lgfx::LGFXBase *gfx, int32_t x, int32_t y, uint16_t c, const lgfx::TextStyle *style, lgfx::FontMetrics *m, int32_t &filled_x) const override {
    if (ensure(c)) return lgfx::U8g2font(_ram).drawChar(gfx, x, y, c, style, m, filled_x);
    return _romFont.drawChar(gfx, x, y, c, style, m, filled_x);
  }
  // その字が font にあるか（RAM に入れずに調べる。試験用）
  bool has(uint16_t c) const {
    size_t len = 0;
    return c <= 255 ? true : romFind(c, len) != nullptr;
  }

 private:
  static constexpr size_t kHead = 23, kGrow = 2048;
  const uint8_t *_rom;
  lgfx::U8g2font _romFont;
  size_t _limit;
  mutable uint8_t *_ram = nullptr;
  mutable size_t _cap = 0, _end = 0, _glyphs0 = 0;   // _end = 終わりの印（0,0）の位置
  mutable bool _failed = false;
  static constexpr size_t kSeen = 128;
  mutable uint16_t _seen[kSeen] = {};

  static void *allocInternal(void *old, size_t n) {
#if defined(ESP_PLATFORM)
    return heap_caps_realloc(old, n, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);   // PSRAM に置くと、同じキャッシュを通るので意味が無い
#else
    return realloc(old, n);
#endif
  }
  static bool roomToGrow() {   // 内蔵 RAM の空きが少ないときは増やさない（Wi-Fi・TLS の分を残す。その字は元の font で描く）
#if defined(ESP_PLATFORM)
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) > 64 * 1024;
#else
    return true;
#endif
  }
  size_t asciiLen() const { return ((size_t)_rom[21] << 8) | _rom[22]; }
  bool ready() const {
    if (_ram) return true;
    if (_failed) return false;
    // 見出し（23 バイト）と英数字の部分はそのまま写す（英数字は元の探し方のまま RAM で引ける）。
    // その後ろに「どの字もこの先にある」という 1 行の目次と、使った字の並びを置く
    size_t head = kHead + asciiLen();
    size_t cap = head + 4 + 2 + kGrow;
    uint8_t *p = roomToGrow() ? (uint8_t *)allocInternal(nullptr, cap) : nullptr;
    if (!p) { _failed = true; return false; }
    memcpy(p, _rom, head);
    p[head + 0] = 0; p[head + 1] = 4;         // 目次の 1 行: ここから 4 バイト先が字の並び
    p[head + 2] = 0xFF; p[head + 3] = 0xFF;   // 0xFFFF 以下の字はすべてこの並びにある
    _glyphs0 = head + 4;
    _end = _glyphs0;
    p[_end] = 0; p[_end + 1] = 0;
    _ram = p;
    _cap = cap;
    stats().ramBytes += (uint32_t)cap;
    return true;
  }
  // 元の font から探す（M5GFX の U8g2font::getGlyph と同じたどり方）。見つけた字の記録の先頭と長さを返す
  const uint8_t *romFind(uint16_t c, size_t &len) const {
    const uint8_t *font = _rom + kHead + asciiLen();
    const uint8_t *lut = font, *start = font;
    uint_fast16_t e;
    do {
      font += ((size_t)lut[0] << 8) + lut[1];
      e = ((uint_fast16_t)lut[2] << 8) + lut[3];
      lut += 4;
    } while (e < c);
    const uint8_t *from = font;
    const uint8_t *hit = nullptr;
    for (; 0 != (e = ((uint_fast16_t)font[0] << 8) + font[1]); font += font[2]) {
      if (e == c) { hit = font; len = font[2]; break; }
    }
    stats().walks++;
    stats().walkBytes += (uint32_t)((font - from) + (lut - start));
    return hit;
  }
  // その字が RAM の font で引けるようにする。引けないとき（font に無い・RAM が足りない）は false
  bool ensure(uint16_t c) const {
    stats().lookups++;
    if (!ready()) { stats().fallbacks++; return false; }
    if (c <= 255) return true;
    uint16_t &slot = _seen[c & (kSeen - 1)];   // 直前に引いた字は、並びをたどらずに答える
    if (slot == c) return true;
    for (const uint8_t *p = _ram + _glyphs0; p[0] | p[1]; p += p[2])
      if (p[0] == (c >> 8) && p[1] == (c & 0xFF)) { slot = c; return true; }
    size_t len = 0;
    const uint8_t *g = romFind(c, len);
    if (!g || len < 3) { stats().fallbacks++; return false; }   // font に無い字は、元の font に任せる（□ を描く）
    if (_end + len + 2 > _cap) {
      if (_end - _glyphs0 + len > _limit) { stats().fallbacks++; return false; }
      if (!roomToGrow()) { stats().fallbacks++; return false; }
      uint8_t *p = (uint8_t *)allocInternal(_ram, _cap + kGrow);
      if (!p) { stats().fallbacks++; return false; }
      _ram = p;
      _cap += kGrow;
      stats().ramBytes += kGrow;
    }
    memcpy(_ram + _end, g, len);
    _end += len;
    _ram[_end] = 0;
    _ram[_end + 1] = 0;
    stats().glyphs++;
    return true;
  }
};

}  // namespace fastfont
