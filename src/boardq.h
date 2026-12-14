// 機種ごとの目録（ControlDeck の GET /companion/device/apps?board=）の純粋な部品。Arduino に依らない（host で試験する）。
// 目録の要求と bin の取得に自分の機種を付け、目録の項目のうち自分の機種と違うものを捨てる。
#pragma once
#include <string>

namespace boardq {
// 自分の機種（ControlDeck の目録の board）。機種は -DBOARD_xxx（src/board.h と同じ選び方。board.h は 1 つの翻訳単位でしか読めない）
#if defined(BOARD_CORES3)
constexpr const char *kBoard = "cores3";
#else
constexpr const char *kBoard = "stopwatch";
#endif
// url に board=<id> を付ける。すでに board= があれば変えない（目録の url を ControlDeck が付けて返す）。
inline std::string withBoard(const std::string &url, const char *board) {
  if (!board || !*board) return url;
  std::string base = url, frag;
  size_t h = base.find('#');
  if (h != std::string::npos) {
    frag = base.substr(h);
    base.erase(h);
  }
  size_t q = base.find('?');
  if (q != std::string::npos) {
    size_t p = q + 1;
    while (p <= base.size()) {
      size_t e = base.find('&', p);
      if (base.compare(p, 6, "board=") == 0) return url;
      if (e == std::string::npos) break;
      p = e + 1;
    }
    return base + (q + 1 == base.size() || base.back() == '&' ? "" : "&") + "board=" + board + frag;
  }
  return base + "?board=" + board + frag;
}

// Only the resident ELF loader requests this catalogue format.
inline std::string appCatalog(const std::string &url, const char *board, bool m5os) {
  std::string selected = withBoard(url, board);
  if (!m5os) return selected;
  const auto hash = selected.find('#');
  const auto pos = hash == std::string::npos ? selected.size() : hash;
  const bool queried = selected.substr(0, pos).find('?') != std::string::npos;
  selected.insert(pos, queried ? "&kind=m5os" : "?kind=m5os");
  return selected;
}

// 目録の項目が自分の機種のものか。board の無い項目は StopWatch 用（board を知らない古い ControlDeck の目録）。
inline bool forBoard(const char *entryBoard, const char *me) {
  std::string e = entryBoard ? entryBoard : "";
  if (e.empty()) e = "stopwatch";
  return me && e == me;
}
}  // namespace boardq
