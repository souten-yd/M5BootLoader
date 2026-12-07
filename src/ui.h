// 画面の形・リストの配置・フォーカスの移動・ボタンの長押し判定・タップの当たり判定（機種にも実機にも依らない純粋な関数）。
// 画面の大きさと形は Board に 1 か所だけ持つ。リストの行の位置はここから計算する（丸は内側に収め、四角は全幅）。
// 描く・読むのは機種ごとの層（main.cpp の描画・input_m5.h の読み取り）。host の単体試験は test/test_ui.cpp。
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace ui {

// 画面の形と、リストの配置の値。機種を足すときはここへ 1 つ足す（行数・行の高さは画面の大きさで決める）。
struct Board {
  const char *name;
  int w, h;
  bool round;       // 丸なら行の幅は内側に収める。四角なら全幅
  int margin;       // 縁（丸は円周）からの余白
  int titleY;       // タイトルの中心
  int rowsTop;      // 1 行目の上端（これより上は見出しの帯）
  int rowH, gap;    // 行の高さと間
  int slots;        // 一度に見える行の数（固定の「戻る」を除く）
  int pinnedGap;    // 最後の行から固定の行までの間
  int pinnedW;      // 固定の行の幅（丸は狭くする）
  int hintY;        // 操作の早見の 1 行目の中心（2 行目は +hintDy）
  int hintDy;
  int tapSlop;      // 当たりを矩形の外へ広げる量
  // 画面の下に常に出す操作の帯（前・次・決定・戻る）。barH = 0 なら帯なし（StopWatch はスイッチがあるので無い）。
  // 帯があるとき固定の「戻る」の行は無い（戻るは帯のボタン）。帯は画面の下の端に付け、その上端が行の領域の下限。
  int barH;
  int barGap;       // 帯のボタンの間
  int barSlop;      // 帯の上へ当たりを広げる量（行との境目で押し損じない）
};

constexpr int kBarButtons = 4;   // 前・次・決定・戻る

// StopWatch: 466×466 の丸。行 64px 以上・3 行＋固定の 1 行
constexpr Board kStopWatch = {"stopwatch", 466, 466, true, 6, 42, 108, 64, 4, 3, 8, 300, 392, 22, 18, 0, 0, 0};
// CoreS3: 320×240 の四角。上から 見出し（〜40）・行 48px×3（間 2px・40〜188）・帯 44px（196〜240）。
// 行 48px 以上・帯 44px 以上は仕様。固定の「戻る」の行は無い（帯の戻る）。通知は見出しの下の 1 行を置き換える。
constexpr Board kCoreS3 = {"cores3", 320, 240, false, 6, 11, 40, 48, 2, 3, 0, 308, 0, 0, 4, 44, 4, 4};

struct Rect {
  int x, y, w, h;
};

struct Cell {
  Rect r;
  int item;       // items の番号。固定の行は items.size()
  bool pinned;
};

// y の高さ（中心）・高さ th の文字の 1 行に使える幅
inline int textWidthAt(const Board &b, int yc, int th, int pad = 8) {
  if (!b.round) return b.w - 2 * b.margin;
  double r = b.w / 2.0;
  double dy = std::max(std::fabs(yc - th / 2.0 - r), std::fabs(yc + th / 2.0 - r));
  if (dy >= r) return 0;
  return std::max(0, (int)(2 * (std::sqrt(r * r - dy * dy) - pad)));
}

// 行 1 つの幅。丸は上下の端の角が円の内側（margin）に入る幅
inline Rect rowRect(const Board &b, int y, int h, int maxW) {
  int w = maxW;
  if (b.round) {
    double r = b.w / 2.0;
    double dy = std::max(std::fabs(y - r), std::fabs(y + h - r));
    int fit = (int)(2 * (std::sqrt(std::max(0.0, r * r - dy * dy)) - b.margin));
    w = std::min(maxW, fit);
  } else {
    w = std::min(maxW, b.w - 2 * b.margin);
  }
  return {(b.w - w) / 2, y, w, h};
}

// 帯のボタン（前・次・決定・戻る）の矩形。barH = 0 なら空。幅は余白を除いて 4 等分
inline std::vector<Rect> barRects(const Board &b) {
  std::vector<Rect> v;
  if (b.barH <= 0) return v;
  int total = b.w - 2 * b.margin;
  int bw = (total - (kBarButtons - 1) * b.barGap) / kBarButtons;
  int x0 = (b.w - (bw * kBarButtons + (kBarButtons - 1) * b.barGap)) / 2;
  for (int i = 0; i < kBarButtons; i++) v.push_back({x0 + i * (bw + b.barGap), b.h - b.barH, bw, b.barH});
  return v;
}
// 帯のどのボタンか（0〜3）。帯の上 barSlop まで当たり、ボタンの間は近い方。外は -1
inline int barHit(const Board &b, int x, int y) {
  if (b.barH <= 0 || y < b.h - b.barH - b.barSlop || y >= b.h) return -1;
  auto rs = barRects(b);
  int best = -1;
  long bd = 1L << 30;
  for (size_t i = 0; i < rs.size(); i++) {
    int dx = x < rs[i].x ? rs[i].x - x : (x >= rs[i].x + rs[i].w ? x - (rs[i].x + rs[i].w - 1) : 0);
    if (dx < bd) { bd = dx; best = (int)i; }
  }
  return bd <= b.margin + b.barGap ? best : -1;
}

inline int slotY(const Board &b, int slot) { return b.rowsTop + slot * (b.rowH + b.gap); }
inline int pinnedY(const Board &b) { return slotY(b, b.slots - 1) + b.rowH + b.pinnedGap; }
inline int rowMaxW(const Board &b) { return b.round ? 360 : b.w - 2 * b.margin; }

// 見えている行（top から firstSlot 以降の枠へ）と、固定の行（hasPinned）。firstSlot > 0 は上に本文を置く画面
inline std::vector<Cell> cells(const Board &b, int count, bool hasPinned, int top, int firstSlot = 0) {
  std::vector<Cell> v;
  int vis = b.slots - firstSlot;
  for (int k = 0; k < vis; k++) {
    int i = top + k;
    if (i >= count) break;
    v.push_back({rowRect(b, slotY(b, firstSlot + k), b.rowH, rowMaxW(b)), i, false});
  }
  if (hasPinned) v.push_back({rowRect(b, pinnedY(b), b.rowH, b.round ? b.pinnedW : rowMaxW(b)), count, true});
  return v;
}

// タップの当たり: 矩形の外へ tapSlop まで広げ、重なり・すき間では矩形からの距離が最も近いもの。無ければ -1（Cell の番号）
inline int hitTest(const Board &b, const std::vector<Cell> &cs, int x, int y) {
  int hit = -1;
  long best = 1L << 30;
  for (size_t k = 0; k < cs.size(); k++) {
    const Rect &r = cs[k].r;
    int dx = x < r.x ? r.x - x : (x >= r.x + r.w ? x - (r.x + r.w - 1) : 0);
    int dy = y < r.y ? r.y - y : (y >= r.y + r.h ? y - (r.y + r.h - 1) : 0);
    if (dx > b.tapSlop || dy > b.tapSlop) continue;
    long d = (long)dx * dx + (long)dy * dy;
    if (d < best) { best = d; hit = (int)k; }
  }
  return hit;
}

// リストの選択（フォーカス）。items 0..count-1 と、あれば固定の行（番号 count）。黄の短押し=次・長押し=前（端で回る）
struct ListNav {
  int count = 0;
  bool pinned = true;
  int focus = 0;
  int top = 0;
  int vis = 3;   // 見える行の数
  int total() const { return count + (pinned ? 1 : 0); }
  void setup(int cnt, bool hasPinned, int visible) {
    count = cnt;
    pinned = hasPinned;
    vis = std::max(1, visible);
    clamp();
  }
  int maxTop() const { return std::max(0, count - vis); }
  void clamp() {
    if (focus < 0) focus = 0;
    if (focus >= total()) focus = std::max(0, total() - 1);
    top = std::min(std::max(top, 0), maxTop());
    reveal();
  }
  void reveal() {   // フォーカスの行が見える位置へ送る（固定の行は常に見える）
    if (focus >= count) return;
    if (focus < top) top = focus;
    if (focus >= top + vis) top = focus - vis + 1;
  }
  // dir=+1 次・-1 前。enabled[i] が false の行は飛ばす（固定の行は常に有効）。端で回る
  void move(int dir, const std::vector<bool> &enabled) {
    int n = total();
    if (n <= 0) return;
    for (int k = 0; k < n; k++) {
      focus = (focus + dir + n) % n;
      bool en = focus >= count || focus >= (int)enabled.size() || enabled[focus];
      if (en) break;
    }
    reveal();
  }
  // 指で送る: 行の数だけ表示を動かす。フォーカスが見えなくなったら端の見える行へ寄せる
  void scroll(int rows) {
    top = std::min(std::max(top + rows, 0), maxTop());
    if (focus < count) {
      if (focus < top) focus = top;
      if (focus >= top + vis) focus = top + vis - 1;
    }
  }
};

// ---- ボタンの短押し・長押し（離す前に長押しが効く。長押しのまま繰り返せる）
enum class BtnEv { None, Short, Long, Repeat };

struct ButtonMachine {
  bool down = false, fired = false, swallow = false;
  uint32_t t0 = 0, lastRep = 0;
  uint32_t longMs = 600, repeatMs = 350;   // repeatMs = 0 なら繰り返さない
  BtnEv update(uint32_t now, bool pressed) {
    if (pressed && !down) { down = true; fired = false; t0 = now; lastRep = now; return BtnEv::None; }
    if (pressed && down) {
      if (swallow) return BtnEv::None;
      if (!fired && now - t0 >= longMs) { fired = true; lastRep = now; return BtnEv::Long; }
      if (fired && repeatMs && now - lastRep >= repeatMs) { lastRep = now; return BtnEv::Repeat; }
      return BtnEv::None;
    }
    if (!pressed && down) {
      down = false;
      bool wasSwallow = swallow;
      swallow = false;
      return (!fired && !wasSwallow) ? BtnEv::Short : BtnEv::None;
    }
    return BtnEv::None;
  }
  void swallowCurrent() { if (down) swallow = true; }   // 消灯から起こした押下は操作にしない（離すまで）
};

// ---- 入力の抽象。機種ごとの読み取り（StopWatch: input_m5.h）がこれを返す。画面の側は機種を知らない
enum class Action { None, Next, Prev, Select, Back, Tap, Scroll };
struct Input {
  Action a = Action::None;
  int x = 0, y = 0;   // Tap の位置
  int rows = 0;       // Scroll の行数（+1 = 表示を下へ送る＝指を上へ）
  int cols = 0;       // Scroll の横の数（+1 = 次へ送る＝指を左へ）。ホーム（カルーセル・格子のページ）が使う
};

// なぞりの向き: 動きが閾値を超えたとき、横の動きが縦より大きければ横（true）。ホームは横、リストは縦を使う
inline bool swipeHorizontal(int dx, int dy) { return std::abs(dx) > std::abs(dy); }

// ============================================================ ホーム（アイコン式）
// StopWatch（丸）: 横に並ぶカルーセル。選択中のアプリが中央で大きく、隣は小さく・少し下がる。
// CoreS3（四角）: 3 列 × 2 行の格子をページで送る。
// どちらも「配置の計算」と「当たり判定」だけをここに置く（描くのは draw.h）。

struct IconPos {
  int item;       // タイルの番号
  int rel;        // 選択中からの位置（-2..+2。0 = 中央）
  int cx, cy;     // 中心
  int size;       // 一辺（丸は直径）
};

constexpr int kCarouselCy = 182;        // 中央のアイコンの中心の高さ
constexpr int kCarouselReach = 2;       // 左右に見える数
// 選択中からの距離 p（小数。動きの途中）に対する大きさと位置。|p| = 0, 1, 2, 3 の値を直線でつなぐ
inline void carouselAt(const Board &b, float p, int &cx, int &cy, int &size) {
  static const float kSize[] = {128, 76, 48, 20}, kDx[] = {0, 122, 190, 214}, kDy[] = {0, 16, 36, 44};
  float a = std::fabs(p);
  if (a > 3) a = 3;
  int i = a >= 3 ? 2 : (int)a;
  float t = a - i;
  auto mixf = [&](const float *v) { return v[i] + (v[i + 1] - v[i]) * t; };
  size = (int)(mixf(kSize) + 0.5f);
  cx = b.w / 2 + (p < 0 ? -1 : 1) * (int)(mixf(kDx) + 0.5f);
  cy = kCarouselCy + (int)(mixf(kDy) + 0.5f);
}
// 見えるアイコン（遠い順＝描く順）。shift は動きの途中のずれ（タイル数。0 で止まっている。+1 = 1 つ右から滑ってくる）
inline std::vector<IconPos> carouselIcons(const Board &b, int count, int focus, float shift = 0) {
  std::vector<IconPos> v;
  for (int i = 0; i < count; i++) {
    float p = (float)(i - focus) + shift;
    if (std::fabs(p) > kCarouselReach + 0.6f) continue;
    IconPos ip;
    ip.item = i;
    ip.rel = i - focus;
    carouselAt(b, p, ip.cx, ip.cy, ip.size);
    v.push_back(ip);
  }
  std::sort(v.begin(), v.end(), [](const IconPos &x, const IconPos &y) { return x.size < y.size; });
  return v;
}
// タップがどのアイコンか（carouselIcons の番号。無ければ -1）。重なりは手前（大きい方）を優先。当たりは tapSlop だけ広げる
inline int carouselHit(const Board &b, const std::vector<IconPos> &v, int x, int y) {
  for (int k = (int)v.size() - 1; k >= 0; k--) {
    int half = v[k].size / 2 + b.tapSlop;
    if (half < 24 + b.tapSlop / 2) half = 24 + b.tapSlop / 2;   // 小さいアイコンも 48px 以上の当たり
    if (std::abs(x - v[k].cx) <= half && std::abs(y - v[k].cy) <= half) return k;
  }
  return -1;
}
// 選択を動かす（端で回る）。from → to の見た目のずれ（動きの始まりの shift）も返す。回り込みは滑らせない（0）
inline int carouselMove(int count, int focus, int dir, float &shift) {
  if (count <= 0) { shift = 0; return 0; }
  int to = ((focus + dir) % count + count) % count;
  int d = to - focus;
  shift = (d > kCarouselReach || d < -kCarouselReach) ? 0.f : (float)d;
  return to;
}
// 動きの進み具合（0..1）からずれを求める（ease-out。始めが速く、終わりがゆっくり）
inline float easeOut(float t) {
  if (t <= 0) return 0;
  if (t >= 1) return 1;
  float u = 1 - t;
  return 1 - u * u * u;
}

// ---- 格子（CoreS3）
constexpr int kGridCols = 3, kGridRows = 2, kGridPer = kGridCols * kGridRows;
constexpr int kGridTop = 26;     // 上の帯（時刻・電池）の高さ
constexpr int kGridStrip = 34;   // 下の帯（ページの印・前後）の高さ
inline int gridPages(int count) { return count <= 0 ? 1 : (count + kGridPer - 1) / kGridPer; }
inline int gridCellW(const Board &b) { return (b.w - 2 * 4) / kGridCols; }
inline int gridCellH(const Board &b) { return (b.h - kGridTop - kGridStrip) / kGridRows; }
// そのページのタイル。Cell::item はタイルの番号
inline std::vector<Cell> gridCells(const Board &b, int count, int page) {
  std::vector<Cell> v;
  int cw = gridCellW(b), ch = gridCellH(b), x0 = (b.w - cw * kGridCols) / 2;
  for (int k = 0; k < kGridPer; k++) {
    int i = page * kGridPer + k;
    if (i >= count) break;
    v.push_back({{x0 + (k % kGridCols) * cw, kGridTop + (k / kGridCols) * ch, cw, ch}, i, false});
  }
  return v;
}
inline int gridHit(const std::vector<Cell> &cs, int x, int y) {
  for (size_t k = 0; k < cs.size(); k++) {
    const Rect &r = cs[k].r;
    if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) return (int)k;
  }
  return -1;
}
// 下の帯のタップ: 左 1/3 = 前のページ（-1）・右 1/3 = 次のページ（+1）・それ以外と 1 ページだけのとき 0
inline int gridStripHit(const Board &b, int pages, int x, int y) {
  if (pages <= 1 || y < b.h - kGridStrip - 6) return 0;
  if (x < b.w / 3) return -1;
  if (x >= b.w - b.w / 3) return +1;
  return 0;
}

}  // namespace ui
