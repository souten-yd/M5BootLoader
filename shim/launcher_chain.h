// 素材の道の共通の口（Source）と、順に試す Chain（Arduino に依らない。host 試験できる）。
// 途中の道が失敗したら次へ進む（SD を抜いた・Wi-Fi が切れた、でも止まらない）。本体（埋め込み）が最後の落ち先。
// 照合（sha256・CRC32）は部品の仕事ではない: アプリが manifest で確かめる。部品が確かめるのは大きさだけ。
#pragma once
#include <cstddef>
#include <cstdint>
#include "launcher_plan.h"

namespace launcher {

struct Source {
  virtual bool size(const char *path, uint32_t &n) = 0;
  virtual bool read(const char *path, uint32_t off, void *out, size_t n) = 0;
  virtual ~Source() = default;
};

// HTTP で取った「ファイル全体」を残す先（CoreS3 の SD）。部分読みは残さない（欠けたファイルを正しいものと誤らないため）
struct Sink {
  virtual bool put(const char *path, const void *data, uint32_t n) = 0;
  virtual ~Sink() = default;
};

struct Chain {
  Source *src[3] = {nullptr, nullptr, nullptr};   // Route の値で引く
  Plan plan;
  Sink *sink = nullptr;                           // 任意。HTTP で全体を取れたら残す
  Route last = Route::Builtin;                    // 最後に成功した道（診断用）
  bool hasLast = false;

  bool size(const char *path, uint32_t &n) {
    for (int i = 0; i < plan.n; i++) {
      Source *s = src[(int)plan.r[i]];
      if (s && s->size(path, n)) { last = plan.r[i]; hasLast = true; return true; }
    }
    return false;
  }

  bool read(const char *path, uint32_t off, void *out, size_t n) {
    for (int i = 0; i < plan.n; i++) {
      Route rt = plan.r[i];
      Source *s = src[(int)rt];
      if (!s || !s->read(path, off, out, n)) continue;
      last = rt;
      hasLast = true;
      if (rt == Route::Http && sink && off == 0) {   // 全体を 1 回で読んだときだけ残す
        uint32_t total = 0;
        if (s->size(path, total) && total == n) sink->put(path, out, total);
      }
      return true;
    }
    return false;
  }
};

}  // namespace launcher
