// アプリの画像（ESP-IDF の app image）の長さを、先頭の見出しと各セグメントの見出しだけ読んで求める（純粋な関数）。
// 区画を「中身の大きさ」へ縮める（移し替え）・入れた直後の検査に使う。形式: 見出し 24 バイト（byte1 = セグメント数、byte23 = SHA-256 が末尾にある）、
// 各セグメントは 8 バイトの見出し（読み込み先・長さ）＋データ、最後は 16 バイト境界の 1 バイトの検査値、SHA-256（32 バイト）が付くことがある。
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>

namespace image {

// read(offset, buf, n) は区画の先頭からの位置を読んで成功なら true。maxLen = 区画の大きさ。返り値 0 は画像ではない。
inline uint32_t length(const std::function<bool(uint32_t, uint8_t *, size_t)> &read, uint32_t maxLen) {
  uint8_t h[24];
  if (maxLen < 32 || !read(0, h, 24) || h[0] != 0xE9) return 0;
  int segs = h[1];
  if (segs < 1 || segs > 16) return 0;
  uint32_t pos = 24;
  for (int i = 0; i < segs; i++) {
    uint8_t sh[8];
    if ((uint64_t)pos + 8 > maxLen || !read(pos, sh, 8)) return 0;
    uint32_t len;
    memcpy(&len, sh + 4, 4);
    if (len > maxLen || (uint64_t)pos + 8 + len > maxLen) return 0;
    pos += 8 + len;
  }
  uint32_t padded = (pos + 1 + 15) & ~15u;   // 検査値は 16 バイト境界の直前の 1 バイト
  uint32_t total = padded + (h[23] ? 32 : 0);
  return total <= maxLen ? total : 0;
}

}  // namespace image
