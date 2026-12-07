// ランチャーの画面を描く層。M5GFX のスプライト（lgfx::LGFX_Sprite。M5Canvas はその子）へ描くだけで、機器の状態は読まない。
// 何を描くか（View・Status・Home）は main.cpp が作って渡す。実機に依らないので、host でも同じ絵が出る（tools/uishot が PNG にする）。
//   StopWatch（丸 466×466）: 時計 → ホーム（横のカルーセル）→ 詳細・メニュー（行のリスト）
//   CoreS3（320×240）     : ホーム（3×2 の格子）→ 詳細・メニュー（行のリスト＋下の帯）
// 配置の計算と当たり判定は ui.h、色と頭文字は icon.h、文言は strings.h。
#pragma once
#if defined(ARDUINO)
#include <M5GFX.h>
#else
#include <lgfx/v1/LGFX_Sprite.hpp>
#include <lgfx/v1/lgfx_fonts.hpp>
#endif
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#include "icon.h"
#include "strings.h"
#include "ui.h"

namespace draw {

using Canvas = lgfx::LGFX_Sprite;
using icon::rgb565;

// ---- 色（黒地。AMOLED は黒が電池に優しい）
constexpr uint16_t kBg = 0x0000, kFg = 0xFFFF;
constexpr uint16_t kDim = rgb565(152, 154, 164);      // 補助の文字
constexpr uint16_t kFaint = rgb565(88, 90, 102);      // 目立たせない線・印
constexpr uint16_t kCard = rgb565(24, 26, 32);        // 押せない行・使えない行
constexpr uint16_t kBtn = rgb565(44, 47, 58);         // ふつうのボタン
constexpr uint16_t kBtnHi = rgb565(70, 74, 90);       // 押している間
constexpr uint16_t kAccent = rgb565(90, 200, 250);    // 見出しの強調・進み具合
constexpr uint16_t kGo = rgb565(10, 110, 235);        // 主のボタン（起動・開く）
constexpr uint16_t kOk = rgb565(48, 209, 88);
constexpr uint16_t kWarn = rgb565(255, 159, 10);
constexpr uint16_t kErr = rgb565(255, 69, 58);
constexpr uint16_t kDanger = rgb565(190, 44, 36);     // 消す・戻れない起動
constexpr uint16_t kKeyA = rgb565(255, 214, 10);      // 黄のスイッチ
constexpr uint16_t kKeyB = rgb565(40, 140, 255);      // 青のスイッチ

inline const lgfx::IFont *f16() { return &fonts::lgfxJapanGothicP_16; }
inline const lgfx::IFont *f20() { return &fonts::lgfxJapanGothicP_20; }
inline const lgfx::IFont *f24() { return &fonts::lgfxJapanGothicP_24; }
inline const lgfx::IFont *f28() { return &fonts::lgfxJapanGothicP_28; }

// ---- 描くもの（main.cpp が作る）
struct Tile {                 // ホームのアイコン 1 つ（アプリ、またはメニュー）
  std::string id, name, status;
  uint16_t statusCol = kDim;
  uint8_t badges = 0;         // icon::Badge の組み合わせ
  const uint16_t *img = nullptr;   // 32×32 の RGB565（あれば絵。無ければ色と頭文字）
  bool hasColor = false;      // アプリが色を名乗った（無ければ id から決める）
  uint32_t color = 0;         // 0xRRGGBB
  bool menu = false;          // 歯車
};
struct Item {                 // リストの 1 行
  std::string l1, l2;
  int id = 0;
  uint16_t col = kBtn, l2col = kDim;
  bool en = true;
  bool info = false;          // 読むだけの行（押しても何も起きない）。枠なしで描く
};
enum class Kind { List, Clock, Home };
struct View {
  Kind kind = Kind::List;
  std::string title;
  uint16_t titleCol = kFg;
  bool hasTile = false;       // 見出しの左にアイコン（詳細）
  Tile tile;
  std::string info[2];
  uint16_t infoCol[2] = {kDim, kDim};
  std::vector<std::string> body;   // firstSlot >= 1 の画面の本文
  uint16_t bodyCol = kFg;
  int firstSlot = 0;
  std::vector<Item> items;
  bool pinned = true;
  Item pin;
  int initFocus = 0;          // -1 = 固定の行
  std::vector<Tile> tiles;    // Home
  std::string footer;         // Home（格子）の下の帯の 1 行
  const char *hintSelect = tx::kHintSelect, *hintBack = tx::kHintBack;
};
struct Status {               // 時刻・電池・知らせ
  bool timeKnown = false;
  int hh = 0, mm = 0;
  std::string date;
  int battery = 0;
  bool charging = false;
  std::string notice;         // 1 行の知らせ（noticeErr なら赤）
  bool noticeErr = false;
  std::string warn;           // 前回の起動の失敗（消えない。知らせが無いときに出す）
  int pressedBtn = -1;        // 下の帯で押している最中のボタン
};
struct Caps {                 // 機種の入力の形（board.h から）
  bool buttons = true, bar = false, pinnedRow = true;
};
struct Home {                 // ホームの状態
  int focus = 0;              // カルーセルの選択
  float shift = 0;            // 動きの途中のずれ（0 で止まっている）
  int page = 0;               // 格子のページ
  int pressed = -1;           // 格子で押したタイル（押した手応えを 1 コマ出す）
};

// ---- 文字の部品
inline void popChar(std::string &t) {   // UTF-8 の 1 文字を末尾から消す
  while (!t.empty() && ((unsigned char)t.back() & 0xC0) == 0x80) t.pop_back();
  if (!t.empty()) t.pop_back();
}
inline std::string fit(Canvas &cv, const std::string &s, int maxW) {   // 今の font で幅に収める（収まらなければ末尾を … に）
  if (cv.textWidth(s.c_str()) <= maxW) return s;
  std::string t = s;
  while (t.size() > 1 && cv.textWidth((t + "…").c_str()) > maxW) popChar(t);
  return t + "…";
}
// 丸の幅に合わせて折り返す（今の font）。行の頭に句読点が来ないよう、句読点は前の行に付ける
inline std::vector<std::string> wrap(Canvas &cv, const ui::Board &B, const std::string &s, int firstY, int lineH, int fontH, int maxLines) {
  std::vector<std::string> out;
  std::string cur;
  auto isClosing = [](const std::string &ch) { return ch == "。" || ch == "、" || ch == "）" || ch == "." || ch == ","; };
  auto isWord = [](unsigned char x) { return (x >= '0' && x <= '9') || (x >= 'a' && x <= 'z') || (x >= 'A' && x <= 'Z') || x == '.' || x == '-' || x == '_'; };
  for (size_t i = 0; i < s.size();) {
    unsigned char c = (unsigned char)s[i];
    size_t n = c >= 0xF0 ? 4 : (c >= 0xE0 ? 3 : (c >= 0xC0 ? 2 : 1));
    std::string ch = s.substr(i, n);
    int maxW = ui::textWidthAt(B, firstY + (int)out.size() * lineH, fontH);
    bool over = cv.textWidth((cur + ch).c_str()) > maxW;
    if (ch == "\n" || (over && !isClosing(ch))) {
      std::string carry;   // 英数字の語の途中なら、語ごと次の行へ（行の半分より短い語だけ）
      if (ch != "\n" && n == 1 && isWord(c)) {
        size_t k = cur.size();
        while (k > 0 && isWord((unsigned char)cur[k - 1])) k--;
        if (k > 0 && cur.size() - k <= 14) { carry = cur.substr(k); cur.erase(k); }
      }
      while (!cur.empty() && cur.back() == ' ') cur.pop_back();
      out.push_back(cur);
      cur = carry + ((ch == "\n" || ch == " ") ? "" : ch);
      if ((int)out.size() >= maxLines) return out;
    } else {
      cur += ch;
    }
    i += n;
  }
  if (!cur.empty() && (int)out.size() < maxLines) out.push_back(cur);
  return out;
}
inline void text(Canvas &cv, const lgfx::IFont *f, uint16_t col, const std::string &s, int x, int y, lgfx::textdatum_t d = lgfx::middle_center) {
  cv.setFont(f);
  cv.setTextSize(1);
  cv.setTextColor(col);
  cv.setTextDatum(d);
  cv.drawString(s.c_str(), x, y);
}

// ---- アイコン
// 角の丸みの内側までの距離（行 i・一辺 s・丸みの半径 rad）
inline float cornerInset(int i, int s, float rad) {
  float dy;
  if (i < rad) dy = rad - i - 0.5f;
  else if (i >= s - rad) dy = i + 0.5f - (s - rad);
  else return 0;
  float q = rad * rad - dy * dy;
  return rad - (q > 0 ? sqrtf(q) : 0);
}
// 色のグラデーション（または 32×32 の絵を引き伸ばしたもの）を、角を丸めて描く。縁の 1 画素は背景と混ぜる
inline void tileShape(Canvas &cv, int x, int y, int s, float rad, icon::Colors c, uint16_t bg, const uint16_t *img) {
  static lgfx::rgb565_t line[200];
  if (s < 4 || s > 200) return;
  for (int i = 0; i < s; i++) {
    uint16_t col = icon::mix(c.top, c.bottom, i * 256 / (s - 1));
    float in = cornerInset(i, s, rad);
    int xi = (int)ceilf(in), w = s - 2 * xi;
    if (w <= 0) continue;
    if (img) {
      const uint16_t *row = img + (i * 32 / s) * 32;
      for (int k = 0; k < w; k++) line[k] = row[(xi + k) * 32 / s];
      cv.pushImage(x + xi, y + i, w, 1, line);
      col = row[xi * 32 / s];
    } else {
      cv.drawFastHLine(x + xi, y + i, w, col);
    }
    float cov = xi - in;
    if (xi > 0 && cov > 0.08f) {
      uint16_t e = icon::mix(bg, col, (int)(cov * 256));
      cv.drawPixel(x + xi - 1, y + i, e);
      cv.drawPixel(x + s - xi, y + i, img ? icon::mix(bg, (uint16_t)img[(i * 32 / s) * 32 + (s - xi - 1) * 32 / s], (int)(cov * 256)) : e);
    }
  }
}
// 頭文字。大きいアイコンでは 28px の字をなめらかに引き伸ばす（大きい字の font を像に入れない。1 つ 300KB 以上あるため）
inline void glyph(Canvas &cv, int cx, int cy, int size, const std::string &ch, icon::Colors c, int tileY, int tileS) {
  if (size < 64) {
    text(cv, size >= 52 ? f24() : (size >= 42 ? f20() : f16()), kFg, ch, cx, cy + 1);
    return;
  }
  constexpr int M = 40;
  struct Mask { std::string ch; uint8_t px[M * M]; int x0, y0, x1, y1; };
  static Mask cache[3];
  static int nextSlot = 0;
  static Canvas *g = nullptr;
  Mask *m = nullptr;
  for (auto &e : cache)
    if (e.ch == ch) m = &e;
  if (!m) {
    if (!g) { g = new Canvas(); g->setColorDepth(8); g->createSprite(M, M); }
    m = &cache[nextSlot];
    nextSlot = (nextSlot + 1) % 3;
    m->ch = ch;
    g->fillScreen(0);
    text(*g, f28(), kFg, ch, M / 2, M / 2);
    m->x0 = M; m->y0 = M; m->x1 = -1; m->y1 = -1;
    for (int yy = 0; yy < M; yy++)
      for (int xx = 0; xx < M; xx++) {
        bool on = g->readPixel(xx, yy) != 0 || (xx > 0 && g->readPixel(xx - 1, yy) != 0);   // 右へ 1 画素太らせる（細い字が沈まないよう）
        m->px[yy * M + xx] = on ? 255 : 0;
        if (on) { m->x0 = std::min(m->x0, xx); m->y0 = std::min(m->y0, yy); m->x1 = std::max(m->x1, xx); m->y1 = std::max(m->y1, yy); }
      }
  }
  if (m->x1 < 0) return;
  // 16.16 の固定小数で、字のある範囲だけを引き伸ばす（2 点の間はなめらかに）
  int scale = size * 440 / 28;                      // 1000 倍。字の高さがアイコンの 44%
  int inv = 65536 * 1000 / scale;                   // 出力の 1 画素あたりの入力の進み
  int dx0 = (m->x0 * scale - 500) / 1000 - 1, dx1 = ((m->x1 + 1) * scale + 500) / 1000 + 1;
  int dy0 = (m->y0 * scale - 500) / 1000 - 1, dy1 = ((m->y1 + 1) * scale + 500) / 1000 + 1;
  int ox = cx - (M * scale / 1000) / 2, oy = cy - (M * scale / 1000) / 2 + 1;
  auto at = [&](int xx, int yy) -> int { return (xx < 0 || yy < 0 || xx >= M || yy >= M) ? 0 : m->px[yy * M + xx]; };
  for (int dy = dy0; dy <= dy1; dy++) {
    int sy = dy * inv + inv / 2 - 32768, iy = sy >> 16, fy = (sy >> 8) & 0xFF;
    int py = oy + dy;
    uint16_t rowCol = icon::mix(c.top, c.bottom, std::min(256, std::max(0, (py - tileY) * 256 / std::max(1, tileS - 1))));
    for (int dx = dx0; dx <= dx1; dx++) {
      int sx = dx * inv + inv / 2 - 32768, ix = sx >> 16, fx = (sx >> 8) & 0xFF;
      int a = (at(ix, iy) * (256 - fx) + at(ix + 1, iy) * fx) * (256 - fy) + (at(ix, iy + 1) * (256 - fx) + at(ix + 1, iy + 1) * fx) * fy;
      a >>= 16;
      if (a < 16) continue;
      // 縁を締める（2 倍に伸ばした 1 ビットの字がぼやけすぎないよう、中間を急にする）
      a = (a - 64) * 2;
      if (a <= 0) continue;
      cv.drawPixel(ox + dx, py, a >= 250 ? kFg : icon::mix(rowCol, kFg, a));
    }
  }
}
inline void gear(Canvas &cv, int cx, int cy, int size) {
  int R = size * 26 / 100;
  for (int a = 0; a < 8; a++) cv.fillArc(cx, cy, R * 80 / 100, R * 128 / 100, a * 45 - 11, a * 45 + 11, kFg);
  cv.fillArc(cx, cy, R * 46 / 100, R, 0, 360, kFg);
}
// 状態の小さな印
inline void badgeDot(Canvas &cv, int bx, int by, int r, uint16_t fill, uint16_t bg) {
  cv.fillCircle(bx, by, r + 2, bg);
  cv.fillCircle(bx, by, r, fill);
}
inline void badgeArrow(Canvas &cv, int bx, int by, int r, bool up) {
  int a = r * 55 / 100 + 1, st = std::max(1, r * 22 / 100), d = up ? -1 : 1;
  cv.fillTriangle(bx, by + d * (a + 1), bx - a, by, bx + a, by, kFg);
  cv.fillRect(bx - st, up ? by : by - a, st * 2 + 1, a + 1, kFg);
}
inline void badges(Canvas &cv, int cx, int cy, int size, uint8_t b, bool round, uint16_t bg) {
  if (!b || size < 40) return;
  int r = std::min(13, std::max(7, size / 8));
  int k = round ? size * 36 / 100 : size * 43 / 100;
  if (b & icon::kAlert) {
    badgeDot(cv, cx + k, cy - k, r, kErr, bg);
    cv.fillRect(cx + k - 1, cy - k - r * 55 / 100, 3, r * 65 / 100 + 1, kFg);
    cv.fillRect(cx + k - 1, cy - k + r * 35 / 100, 3, 3, kFg);
  } else if (b & icon::kUpdate) {
    badgeDot(cv, cx + k, cy - k, r, kWarn, bg);
    badgeArrow(cv, cx + k, cy - k, r, true);
  }
  if (b & icon::kNotInstalled) {
    badgeDot(cv, cx + k, cy + k, r, kFaint, bg);
    badgeArrow(cv, cx + k, cy + k, r, false);
  }
  if (b & icon::kLast) {
    badgeDot(cv, cx - k, cy - k, r, kOk, bg);
    int a = r * 50 / 100 + 1;
    cv.fillTriangle(cx - k - a + 1, cy - k - a, cx - k - a + 1, cy - k + a, cx - k + a, cy - k, kFg);
  }
  if (b & icon::kSd) {
    int w = 22, h = 13, x = cx - k - w / 2, y = cy + k - h / 2;
    cv.fillRoundRect(x - 2, y - 2, w + 4, h + 4, 5, bg);
    cv.fillRoundRect(x, y, w, h, 3, kAccent);
    cv.setFont(&fonts::Font0);
    cv.setTextSize(1);
    cv.setTextColor(kBg);
    cv.setTextDatum(lgfx::middle_center);
    cv.drawString("SD", x + w / 2 + 1, y + h / 2 + 1);
  }
}
// アイコン 1 つ。fade（0〜256）は背景へ沈める量（カルーセルの遠いもの）
inline void tile(Canvas &cv, int cx, int cy, int size, const Tile &t, bool round, uint16_t bg = kBg, int fade = 0) {
  icon::Colors c = t.menu ? icon::kMenuColors : (t.hasColor ? icon::colorsFrom(t.color) : icon::colorsFor(t.id));
  if (t.badges & icon::kNotInstalled) c = icon::dimmed(c);
  if (fade > 0) { c.top = icon::mix(c.top, bg, fade); c.bottom = icon::mix(c.bottom, bg, fade); }
  int x = cx - size / 2, y = cy - size / 2;
  tileShape(cv, x, y, size, round ? size / 2.0f : size * 0.24f, c, bg, t.img);
  if (t.menu) gear(cv, cx, cy, size);
  else if (!t.img) glyph(cv, cx, cy, size, icon::initial(t.name), c, y, size);
  badges(cv, cx, cy, size, t.badges, round, bg);
}

// 電池の小さな絵（幅 24・高さ 12）。x, y は左上
inline void batteryGlyph(Canvas &cv, int x, int y, int pct, bool charging) {
  uint16_t col = charging ? kOk : (pct < 20 ? kErr : kDim);
  cv.drawRoundRect(x, y, 22, 12, 3, kDim);
  cv.fillRect(x + 22, y + 4, 2, 4, kDim);
  int w = std::max(2, 18 * std::min(100, std::max(0, pct)) / 100);
  cv.fillRoundRect(x + 2, y + 2, w, 8, 1, col);
}
inline std::string timeText(const Status &st) {
  char b[16];
  if (st.timeKnown) snprintf(b, sizeof(b), "%02d:%02d", st.hh, st.mm);
  else snprintf(b, sizeof(b), "--:--");
  return b;
}
inline std::string batteryText(const Status &st, bool withCharging) {
  char b[48];
  snprintf(b, sizeof(b), "%d%%%s%s", st.battery, withCharging && st.charging ? " " : "", withCharging && st.charging ? tx::kCharging : "");
  return b;
}

// ---- StopWatch の下の端: スイッチの色の丸と、その役目（2 行）
inline void legendLine(Canvas &cv, int cx, int y, const char *lead, const char *a, const char *b) {
  cv.setFont(f16());
  cv.setTextSize(1);
  int wl = lead ? cv.textWidth(lead) + 10 : 0, wa = cv.textWidth(a), wb = cv.textWidth(b);
  int total = wl + 16 + wa + (*b ? 22 + 16 + wb : 0), x = cx - total / 2;
  cv.setTextDatum(lgfx::middle_left);
  cv.setTextColor(kFaint);
  if (lead) { cv.drawString(lead, x, y); x += wl; }
  cv.setTextColor(kDim);
  cv.fillCircle(x + 5, y, 5, kKeyA);
  cv.drawString(a, x + 16, y);
  if (!*b) return;
  x += 16 + wa + 22;
  cv.fillCircle(x + 5, y, 5, kKeyB);
  cv.drawString(b, x + 16, y);
}
inline void legend(Canvas &cv, const ui::Board &B, const View &v, const Status &st) {
  int cx = B.w / 2;
  if (!st.notice.empty()) {
    cv.setFont(f16());
    text(cv, f16(), st.noticeErr ? kErr : kWarn, fit(cv, st.notice, ui::textWidthAt(B, B.hintY, 16)), cx, B.hintY);
  } else {
    legendLine(cv, cx, B.hintY, nullptr, tx::kHintNext, v.hintSelect);
  }
  legendLine(cv, cx, B.hintY + B.hintDy, tx::kHintLong, tx::kHintPrev, v.hintBack);
}

// ---- CoreS3 の下の帯: 前へ・次へ・決定・戻る
inline void bar(Canvas &cv, const ui::Board &B, const Status &st) {
  static const char *labels[ui::kBarButtons] = {tx::kBarPrev, tx::kBarNext, tx::kBarSelect, tx::kBarBack};
  auto rs = ui::barRects(B);
  for (size_t i = 0; i < rs.size(); i++) {
    bool on = st.pressedBtn == (int)i;
    uint16_t fill = on ? kFg : (i == 2 ? kGo : kBtn);
    cv.fillRoundRect(rs[i].x, rs[i].y + 2, rs[i].w, rs[i].h - 4, 12, fill);
    text(cv, f20(), on ? kBg : kFg, labels[i], rs[i].x + rs[i].w / 2, rs[i].y + rs[i].h / 2);
  }
}

// ---- リストの 1 行
inline void row(Canvas &cv, const ui::Board &B, const ui::Rect &r, const Item &it, bool focused) {
  const bool SMALL = B.h < 300;
  int rad = SMALL ? 12 : 20;
  if (it.info) {   // 読むだけの行: 面を塗らず、下に細い線
    cv.drawFastHLine(r.x + rad, r.y + r.h - 1, r.w - 2 * rad, kCard);
  } else {
    cv.fillRoundRect(r.x, r.y, r.w, r.h, rad, it.en ? it.col : kCard);
  }
  if (focused) {   // 白い輪（色だけに頼らない）
    int bw = SMALL ? 2 : 3;
    for (int k = 0; k < bw; k++) cv.drawRoundRect(r.x + k, r.y + k, r.w - 2 * k, r.h - 2 * k, rad - k, kFg);
  }
  int tw = r.w - (SMALL ? 24 : 40), px = SMALL ? 12 : 20;
  const lgfx::IFont *f1 = SMALL ? f20() : f24(), *f2 = SMALL ? f16() : f20();
  uint16_t c1 = it.en ? kFg : kFaint;
  if (it.l2.empty()) {
    cv.setFont(f1);
    text(cv, f1, c1, fit(cv, it.l1, tw), r.x + r.w / 2, r.y + r.h / 2);
  } else if (it.info) {
    cv.setFont(f1);
    text(cv, f1, kFg, fit(cv, it.l1, tw), r.x + px, r.y + (SMALL ? 15 : 22), lgfx::middle_left);
    cv.setFont(f2);
    text(cv, f2, it.l2col, fit(cv, it.l2, tw), r.x + px, r.y + (SMALL ? 35 : 46), lgfx::middle_left);
  } else {
    cv.setFont(f1);
    text(cv, f1, c1, fit(cv, it.l1, tw), r.x + r.w / 2, r.y + (SMALL ? 15 : 22));
    cv.setFont(f2);
    text(cv, f2, it.en ? it.l2col : kFaint, fit(cv, it.l2, tw), r.x + r.w / 2, r.y + (SMALL ? 35 : 46));
  }
}

// ---- リストの画面（詳細・メニュー・診断・設定・確認・結果）。描いた行（当たり判定に使う）を返す
inline std::vector<ui::Cell> list(Canvas &cv, const ui::Board &B, const Caps &caps, const View &v, const ui::ListNav &nav, const Status &st) {
  const bool SMALL = B.h < 300;
  const int W = B.w, CX = B.w / 2;
  cv.fillScreen(kBg);
  // 見出し（詳細は左に小さなアイコン）
  const lgfx::IFont *ft = SMALL ? f20() : f24();
  cv.setFont(ft);
  int isz = v.hasTile ? (SMALL ? 20 : 28) : 0, igap = v.hasTile ? (SMALL ? 6 : 8) : 0;
  int titleW = ui::textWidthAt(B, B.titleY, SMALL ? 20 : (v.hasTile ? 28 : 24));
  if (v.hasTile && cv.textWidth(v.title.c_str()) > titleW - isz - igap) { isz = 0; igap = 0; titleW = ui::textWidthAt(B, B.titleY, 24); }   // 長い名前はアイコンを省いて全幅を使う
  uint16_t titleCol = v.titleCol;
  std::string titleSrc = v.title;
  if (SMALL && !st.notice.empty() && !v.body.empty()) {   // 本文のある画面は見出しの下が空いていない。知らせは見出しの行に出す
    titleSrc = st.notice; titleCol = st.noticeErr ? kErr : kWarn; isz = 0; igap = 0;
    cv.setFont(f16());
    ft = f16();
  }
  std::string title = fit(cv, titleSrc, titleW - isz - igap);
  int tw = cv.textWidth(title.c_str()), x0 = CX - (tw + isz + igap) / 2;
  if (isz) {
    Tile t = v.tile;
    t.badges = 0;
    tile(cv, x0 + isz / 2, B.titleY, isz, t, B.round);
  }
  text(cv, ft, titleCol, title, x0 + isz + igap, B.titleY, lgfx::middle_left);
  cv.setFont(f16());
  if (SMALL) {   // 見出しの下の 1 行（y=30）。知らせがあれば置き換える
    std::string sub = v.info[0];
    if (!v.info[1].empty()) sub += (sub.empty() ? "" : "  ") + v.info[1];
    uint16_t col = !v.info[0].empty() ? v.infoCol[0] : v.infoCol[1];
    if (!st.notice.empty()) { sub = st.notice; col = st.noticeErr ? kErr : kWarn; }
    if (!sub.empty() && v.body.empty()) text(cv, f16(), col, fit(cv, sub, ui::textWidthAt(B, 30, 16)), CX, 30);
  } else {
    for (int i = 0; i < 2; i++) {
      if (v.info[i].empty()) continue;
      int y = 72 + i * 22;
      cv.setFont(f16());
      text(cv, f16(), v.infoCol[i], fit(cv, v.info[i], ui::textWidthAt(B, y, 16)), CX, y);
    }
  }
  if (!v.body.empty()) {
    const lgfx::IFont *fb = SMALL ? f16() : f20();
    int lh = SMALL ? 22 : (v.firstSlot >= 2 ? 26 : 24), y0 = SMALL ? 36 : (v.firstSlot >= 2 ? 76 : 72);   // 行が 1 つだけの画面（結果）は本文を広く
    for (size_t i = 0; i < v.body.size(); i++) text(cv, fb, v.bodyCol, v.body[i], CX, y0 + (int)i * lh);
  }
  int count = (int)v.items.size();
  std::vector<ui::Cell> cells = ui::cells(B, count, v.pinned && caps.pinnedRow, nav.top, v.firstSlot);
  for (auto &c : cells) row(cv, B, c.r, c.pinned ? v.pin : v.items[c.item], c.item == nav.focus);
  int vis = B.slots - v.firstSlot;
  if (count > vis) {   // 一覧の位置（細い棒）
    int y0 = ui::slotY(B, v.firstSlot), h = vis * B.rowH + (vis - 1) * B.gap;
    int x = SMALL ? W - 4 : (W + ui::rowMaxW(B)) / 2 + 7;
    cv.fillRoundRect(x, y0 + 6, 3, h - 12, 1, kCard);
    int th = std::max(14, (h - 12) * vis / count), ty = y0 + 6 + (h - 12 - th) * nav.top / std::max(1, count - vis);
    cv.fillRoundRect(x, ty, 3, th, 1, kDim);
  }
  if (SMALL) {
    if (caps.bar) bar(cv, B, st);
  } else if (caps.buttons) {
    legend(cv, B, v, st);
  }
  return cells;
}

// ---- 時計（StopWatch の待ち受け）。縁の輪が電池の残り
inline std::vector<ui::Cell> clock(Canvas &cv, const ui::Board &B, const Caps &caps, const View &v, const ui::ListNav &nav, const Status &st) {
  const int CX = B.w / 2, R = B.w / 2;
  cv.fillScreen(kBg);
  uint16_t bc = st.charging ? kOk : (st.battery < 20 ? kErr : kAccent);
  cv.fillArc(CX, R, R - 9, R - 4, 0, 360, kCard);
  int deg = 360 * std::min(100, std::max(0, st.battery)) / 100;
  if (deg > 0) cv.fillArc(CX, R, R - 9, R - 4, -90, -90 + deg, bc);
  cv.setFont(&fonts::Font7);
  cv.setTextSize(2);
  cv.setTextColor(st.timeKnown ? kFg : kFaint);
  cv.setTextDatum(lgfx::middle_center);
  cv.drawString(timeText(st).c_str(), CX, 118);
  cv.setTextSize(1);
  text(cv, f24(), st.timeKnown ? kAccent : kWarn, st.timeKnown ? st.date : std::string(tx::kClockUnset), CX, 184);
  std::string bt = batteryText(st, true);
  cv.setFont(f20());
  int bw = cv.textWidth(bt.c_str());
  batteryGlyph(cv, CX - (bw + 30) / 2, 206, st.battery, st.charging);
  text(cv, f20(), st.battery < 20 && !st.charging ? kErr : kDim, bt, CX - (bw + 30) / 2 + 30, 213, lgfx::middle_left);
  if (!st.warn.empty()) {
    cv.setFont(f16());
    text(cv, f16(), kWarn, fit(cv, st.warn, ui::textWidthAt(B, 234, 16) - 24), CX, 234);
  }
  std::vector<ui::Cell> cells = ui::cells(B, (int)v.items.size(), v.pinned && caps.pinnedRow, nav.top, v.firstSlot);
  for (auto &c : cells) row(cv, B, c.r, c.pinned ? v.pin : v.items[c.item], c.item == nav.focus);
  if (caps.buttons) legend(cv, B, v, st);
  return cells;
}

// ---- ホーム（StopWatch）: 横のカルーセル。描いたアイコンの位置（当たり判定に使う）を返す
constexpr int kHomeTopTapY = 84;   // これより上のタップは時計へ
inline std::vector<ui::IconPos> homeCarousel(Canvas &cv, const ui::Board &B, const View &v, const Home &h, const Status &st) {
  const int CX = B.w / 2;
  cv.fillScreen(kBg);
  text(cv, f24(), st.timeKnown ? kFg : kFaint, timeText(st), CX, 40);
  cv.setFont(f16());
  if (!st.notice.empty() || !st.warn.empty()) {
    bool n = !st.notice.empty();
    text(cv, f16(), n ? (st.noticeErr ? kErr : kWarn) : kWarn, fit(cv, n ? st.notice : st.warn, ui::textWidthAt(B, 66, 16)), CX, 66);
  } else {
    std::string bt = batteryText(st, true);
    int bw = cv.textWidth(bt.c_str());
    batteryGlyph(cv, CX - (bw + 30) / 2, 60, st.battery, st.charging);
    text(cv, f16(), st.battery < 20 && !st.charging ? kErr : kDim, bt, CX - (bw + 30) / 2 + 30, 67, lgfx::middle_left);
  }
  int count = (int)v.tiles.size();
  std::vector<ui::IconPos> icons = ui::carouselIcons(B, count, h.focus, h.shift);
  for (auto &ip : icons) {
    int fade = ip.size >= 120 ? 0 : std::min(120, (128 - ip.size) * 5 / 4);
    tile(cv, ip.cx, ip.cy, ip.size, v.tiles[ip.item], true, kBg, fade);
  }
  if (h.focus >= 0 && h.focus < count) {
    const Tile &t = v.tiles[h.focus];
    cv.setFont(f28());
    text(cv, f28(), kFg, fit(cv, t.name, ui::textWidthAt(B, 284, 28)), CX, 284);
    cv.setFont(f20());
    text(cv, f20(), t.statusCol, fit(cv, t.status, ui::textWidthAt(B, 316, 20)), CX, 316);
  }
  if (!v.info[0].empty()) {   // アプリが無いときの案内（2 行まで）
    cv.setFont(f16());
    auto lines = wrap(cv, B, v.info[0], 344, 20, 16, 2);
    for (size_t i = 0; i < lines.size(); i++) text(cv, f16(), kDim, lines[i], CX, 344 + (int)i * 20);
  } else if (count > 1 && count <= 15) {   // 位置の印
    int gap = 14, x = CX - (count - 1) * gap / 2;
    for (int i = 0; i < count; i++) {
      if (i == h.focus) cv.fillRoundRect(x + i * gap - 7, 347, 14, 6, 3, kAccent);
      else cv.fillCircle(x + i * gap, 350, 2, kFaint);
    }
  } else if (count > 15) {
    char b[32];
    snprintf(b, sizeof(b), "%d / %d", h.focus + 1, count);
    text(cv, f16(), kDim, b, CX, 350);
  }
  Status noNotice = st;
  noNotice.notice.clear();   // 知らせは上に出した
  legend(cv, B, v, noNotice);
  return icons;
}

// ---- ホーム（CoreS3）: 3×2 の格子。描いたタイル（当たり判定に使う）を返す
inline std::vector<ui::Cell> homeGrid(Canvas &cv, const ui::Board &B, const View &v, const Home &h, const Status &st) {
  const int W = B.w, CX = B.w / 2;
  cv.fillScreen(kBg);
  // 上の帯: 時刻・（知らせ か 日付）・電池
  if (!st.notice.empty()) {
    cv.setFont(f16());
    text(cv, f16(), st.noticeErr ? kErr : kWarn, fit(cv, st.notice, W - 12), CX, 13);
  } else {
    text(cv, f20(), st.timeKnown ? kFg : kFaint, timeText(st), 8, 13, lgfx::middle_left);
    std::string bt = batteryText(st, false);
    cv.setFont(f16());
    int bw = cv.textWidth(bt.c_str());
    batteryGlyph(cv, W - 8 - 24, 7, st.battery, st.charging);
    text(cv, f16(), st.battery < 20 && !st.charging ? kErr : kDim, bt, W - 8 - 24 - 6 - bw, 14, lgfx::middle_left);
    int midW = W - 2 * (bw + 24 + 6 + 8 + 8);
    std::string mid = !st.warn.empty() ? st.warn : (st.timeKnown ? st.date : std::string(tx::kClockUnset));
    text(cv, f16(), !st.warn.empty() || !st.timeKnown ? kWarn : kDim, fit(cv, mid, midW), CX, 14);
  }
  int count = (int)v.tiles.size(), pages = ui::gridPages(count);
  std::vector<ui::Cell> cells = ui::gridCells(B, count, h.page);
  for (auto &c : cells) {
    const Tile &t = v.tiles[c.item];
    bool pressed = c.item == h.pressed;
    uint16_t bg = pressed ? kBtn : kBg;
    if (pressed) cv.fillRoundRect(c.r.x + 3, c.r.y + 1, c.r.w - 6, c.r.h - 2, 12, bg);
    tile(cv, c.r.x + c.r.w / 2, c.r.y + 6 + 28, 56, t, false, bg);
    cv.setFont(f16());
    text(cv, f16(), (t.badges & icon::kNotInstalled) ? kDim : kFg, fit(cv, t.name, c.r.w), c.r.x + c.r.w / 2, c.r.y + 76);
  }
  if (!v.info[0].empty()) {   // アプリが無いときの案内（下の段に 3 行まで）
    cv.setFont(f16());
    int y0 = ui::kGridTop + ui::gridCellH(B) + 22;
    auto lines = wrap(cv, B, v.info[0], y0, 20, 16, 3);
    for (size_t i = 0; i < lines.size(); i++) text(cv, f16(), kDim, lines[i], CX, y0 + (int)i * 20);
  }
  // 下の帯: ページの印と前後（1 ページなら空きの表示だけ）
  int sy = B.h - ui::kGridStrip / 2;
  if (pages > 1) {
    int gap = 14, x = CX - (pages - 1) * gap / 2;
    for (int i = 0; i < pages; i++) {
      if (i == h.page) cv.fillRoundRect(x + i * gap - 7, sy - 3, 14, 6, 3, kAccent);
      else cv.fillCircle(x + i * gap, sy, 2, kFaint);
    }
    uint16_t lc = h.page > 0 ? kDim : kCard, rc = h.page < pages - 1 ? kDim : kCard;
    cv.fillTriangle(22, sy, 34, sy - 8, 34, sy + 8, lc);
    cv.fillTriangle(W - 22, sy, W - 34, sy - 8, W - 34, sy + 8, rc);
  } else if (!v.footer.empty()) {
    text(cv, f16(), kFaint, v.footer, CX, sy);
  }
  return cells;
}

// ---- 長い処理の途中経過（frac < 0 は割合なし）
inline void progress(Canvas &cv, const ui::Board &B, const std::string &title, const std::string &line, float frac) {
  const int W = B.w, CX = B.w / 2;
  cv.fillScreen(kBg);
  float f = frac < 0 ? 0 : (frac > 1 ? 1 : frac);
  if (B.round) {
    int R = B.w / 2;
    cv.fillArc(CX, R, R - 18, R - 6, 0, 360, kCard);
    if (frac >= 0 && f > 0) cv.fillArc(CX, R, R - 18, R - 6, -90, -90 + 360 * f, kAccent);
    cv.setFont(f28());
    text(cv, f28(), kFg, fit(cv, title, 330), CX, 140);
    if (frac >= 0) {
      char b[8];
      snprintf(b, sizeof(b), "%d", (int)(f * 100));
      cv.setFont(&fonts::Font7);
      cv.setTextSize(1.5f);
      int nw = cv.textWidth(b);
      cv.setTextColor(kFg);
      cv.setTextDatum(lgfx::middle_center);
      cv.drawString(b, CX - 12, 226);
      cv.setTextSize(1);
      text(cv, f28(), kDim, "%", CX - 12 + nw / 2 + 8, 244, lgfx::middle_left);
    } else {
      for (int i = -1; i <= 1; i++) cv.fillCircle(CX + i * 28, 226, 6, i == 0 ? kAccent : kFaint);
    }
    cv.setFont(f20());
    text(cv, f20(), kDim, fit(cv, line, 330), CX, 312);
    return;
  }
  cv.setFont(f24());
  text(cv, f24(), kFg, fit(cv, title, W - 20), CX, 66);
  cv.setFont(f16());
  text(cv, f16(), kDim, fit(cv, line, W - 20), CX, 100);
  if (frac >= 0) {
    cv.fillRoundRect(24, 132, W - 48, 14, 7, kCard);
    int w = (int)((W - 48) * f);
    if (w >= 14) cv.fillRoundRect(24, 132, w, 14, 7, kAccent);
    char b[8];
    snprintf(b, sizeof(b), "%d%%", (int)(f * 100));
    text(cv, f24(), kFg, b, CX, 178);
  } else {
    for (int i = -1; i <= 1; i++) cv.fillCircle(CX + i * 22, 140, 5, i == 0 ? kAccent : kFaint);
  }
}

// ---- 自動起動の前の画面（f = 経過の割合 0..1）
inline void splash(Canvas &cv, const ui::Board &B, const Tile &t, float f, bool buttons) {
  const int W = B.w, CX = B.w / 2;
  cv.fillScreen(kBg);
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  Tile plain = t;
  plain.badges = 0;
  if (B.round) {
    int R = B.w / 2;
    cv.fillArc(CX, R, R - 12, R - 5, 0, 360, kCard);
    if (f > 0) cv.fillArc(CX, R, R - 12, R - 5, -90, -90 + 360 * f, kAccent);
    tile(cv, CX, 150, 120, plain, true);
    cv.setFont(f28());
    text(cv, f28(), kFg, fit(cv, t.name, 360), CX, 250);
    text(cv, f20(), kAccent, tx::kSplashBoot, CX, 286);
    text(cv, f16(), kDim, buttons ? tx::kSplashStayKeys : tx::kSplashStayTouch, CX, 350);
    return;
  }
  tile(cv, CX, 60, 72, plain, false);
  cv.setFont(f24());
  text(cv, f24(), kFg, fit(cv, t.name, W - 20), CX, 122);
  text(cv, f16(), kAccent, tx::kSplashBoot, CX, 148);
  cv.fillRoundRect(40, 172, W - 80, 8, 4, kCard);
  int w = (int)((W - 80) * f);
  if (w >= 8) cv.fillRoundRect(40, 172, w, 8, 4, kAccent);
  text(cv, f16(), kDim, buttons ? tx::kSplashStayKeys : tx::kSplashStayTouch, CX, 212);
}

}  // namespace draw
