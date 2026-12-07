// アプリの入れ方。書く先は [off, off+cap) の生のフラッシュ（区画表に載る前の空きにも書けるよう esp_ota_* は使わない）。
// 手順: 大きさ・Content-Length の確認 → 消す → 先頭の 4KB を残して書きながら sha256 を数える → 最後に先頭の 4KB を書く → 読み戻して sha256 を照合
// → 画像の見出し（image.h）の検査。一致したときだけ成功。失敗・電源断で壊れた途中の画像を起動しないよう、先頭の 4KB は最後に書き、失敗したら消す。
#pragma once
#include <Arduino.h>
#include <HTTPClient.h>
#include <WiFiClient.h>
#ifndef LAUNCHER_NO_TLS
#include <WiFiClientSecure.h>
#endif
#include "image.h"
#include "ptflash.h"
#include <mbedtls/sha256.h>

namespace installer {

inline String hex(const uint8_t *h) {
  static const char *d = "0123456789abcdef";
  String s;
  for (int i = 0; i < 32; i++) {
    s += d[h[i] >> 4];
    s += d[h[i] & 15];
  }
  return s;
}

// 先頭の 4KB を消して「画像ではない」状態にする（削除・失敗の後始末）
inline void invalidate(uint32_t off) { ptflash::rawErase(off, 4096); }

// フラッシュへの書き込み・検証の部品。Wi-Fi（install）も SD（sdstore.h）も同じ手順を通る。
//   begin(off, cap, size): 大きさを確認して消す → feed(): 先頭の 4KB を残して書きながら sha256 を数える
//   → finish(wantSha): sha256 照合 → 先頭の 4KB を最後に書く → 読み戻して sha256 を照合 → 画像の見出しの検査。
//   失敗したら先頭の 4KB を消して「画像ではない」状態にする（壊れた途中の画像を起動しない）。成功なら空の文字列、失敗は理由。
//   wantSha が空のときは宣言された sha256 が無い（SD の app.json は任意）ので、数えた値と読み戻しの一致だけを確かめる。
struct Writer {
  uint32_t off = 0;
  size_t size = 0, done = 0, fill = 0;
  mbedtls_sha256_context sha;
  String err;
  bool opened = false;
  static uint8_t *first() { static uint8_t f[4096]; return f; }

  String begin(uint32_t offset, uint32_t cap, size_t sz) {
    if (sz < 65536 || sz > cap) return "サイズが合いません";
    off = offset; size = sz; done = 0; fill = 0; err = "";
    if (!ptflash::rawErase(off, size)) return "消去に失敗しました";
    mbedtls_sha256_init(&sha);
    mbedtls_sha256_starts(&sha, 0);
    opened = true;
    return "";
  }
  bool ok() const { return err.isEmpty(); }
  void feed(const uint8_t *buf, size_t n) {
    if (!err.isEmpty()) return;
    mbedtls_sha256_update(&sha, buf, n);
    for (size_t i = 0; i < n; i++) {
      size_t pos = done + i;
      if (pos < 4096) first()[fill++] = buf[i];
    }
    if (done + n > 4096) {   // 先頭の 4KB を除いて書く
      size_t from = done < 4096 ? 4096 - done : 0;
      if (!ptflash::rawWrite(off + done + from, buf + from, n - from)) err = "書き込みに失敗しました";
    }
    done += n;
  }
  float frac() const { return size ? (float)done / size : 0; }
  // preErr = 受信側の失敗（途中で切れた等）。あればその理由で失敗として後始末する
  String finish(const String &wantSha, const String &preErr = "") {
    if (!opened) return preErr.isEmpty() ? String("開始していません") : preErr;
    opened = false;
    static uint8_t buf[4096];
    uint8_t digest[32];
    mbedtls_sha256_finish(&sha, digest);
    mbedtls_sha256_free(&sha);
    String e = !preErr.isEmpty() ? preErr : err;
    String got = hex(digest);
    if (e.isEmpty() && done != size) e = "受信が途中で切れました";
    if (e.isEmpty() && wantSha.length() && got != wantSha) e = "sha256 が一致しません（破棄しました）";
    if (e.isEmpty() && !ptflash::rawWrite(off, first(), min((size_t)4096, size))) e = "書き込みに失敗しました";
    if (e.isEmpty()) {   // 読み戻して sha256 を照合（書いた結果を確かめる）
      mbedtls_sha256_context v;
      mbedtls_sha256_init(&v);
      mbedtls_sha256_starts(&v, 0);
      for (size_t p = 0; p < size && e.isEmpty(); p += sizeof(buf)) {
        size_t n = min(sizeof(buf), size - p);
        if (!ptflash::rawRead(off + p, buf, n)) e = "読み戻しに失敗しました";
        else mbedtls_sha256_update(&v, buf, n);
      }
      uint8_t d2[32];
      mbedtls_sha256_finish(&v, d2);
      mbedtls_sha256_free(&v);
      if (e.isEmpty() && hex(d2) != got) e = "書き込んだ内容が一致しません（破棄しました）";
    }
    if (e.isEmpty()) {   // 画像の見出しが正しく、長さが大きさの中に収まる
      auto rd = [&](uint32_t o, uint8_t *b, size_t n) { return ptflash::rawRead(off + o, b, n); };
      uint32_t il = image::length(rd, size);
      if (il == 0 || il > size) e = "アプリの検査に失敗しました";
    }
    if (!e.isEmpty()) {
      invalidate(off);
      return e;
    }
    return "";
  }
  // 途中で投げ出すとき（SD の読み取り失敗など）
  String abort(const String &why) { return finish("", why); }
};

// 区画の先頭 len バイトの sha256（SD の像と本体の像が同じか照合する）。読めなければ空
inline String flashSha(uint32_t off, size_t len) {
  static uint8_t b[4096];
  mbedtls_sha256_context c;
  mbedtls_sha256_init(&c);
  mbedtls_sha256_starts(&c, 0);
  for (size_t p = 0; p < len; p += sizeof(b)) {
    size_t n = min(sizeof(b), len - p);
    if (!ptflash::rawRead(off + p, b, n)) { mbedtls_sha256_free(&c); return ""; }
    mbedtls_sha256_update(&c, b, n);
  }
  uint8_t d[32];
  mbedtls_sha256_finish(&c, d);
  mbedtls_sha256_free(&c);
  return hex(d);
}

// url の bin を [off, off+cap) へ書く。size・sha256 が一致しなければ失敗。成功なら空の文字列、失敗は理由。
inline String install(const String &url, const String &bearer, uint32_t off, uint32_t cap, size_t size, const String &wantSha,
                      void (*progress)(float) = nullptr) {
  if (size < 65536 || size > cap) return "サイズが合いません";
  WiFiClient plain;
#ifndef LAUNCHER_NO_TLS
  WiFiClientSecure secure;
#endif
  HTTPClient http;
  bool ok;
#ifndef LAUNCHER_NO_TLS
  if (url.startsWith("https://")) {
    secure.setInsecure();
    ok = http.begin(secure, url);
  } else
#endif
  {
    ok = !url.startsWith("https://") && http.begin(plain, url);
  }
  if (!ok) return "アドレスが正しくありません";
  http.setTimeout(15000);
  if (bearer.length()) http.addHeader("Authorization", String("Bearer ") + bearer);
  int code = http.GET();
  if (code != 200) {
    http.end();
    return String("ダウンロードに失敗しました（") + code + "）";
  }
  int len = http.getSize();
  if (len <= 0 || (size_t)len != size) {   // Content-Length が無い（チャンク）と区切りが混ざって sha256 が合わなくなる
    http.end();
    return len <= 0 ? "応答に Content-Length がありません" : "配信の情報とサイズが違います";
  }
  Writer w;
  String berr = w.begin(off, cap, size);
  if (!berr.isEmpty()) {
    http.end();
    return berr;
  }
  static uint8_t buf[4096];
  WiFiClient *s = http.getStreamPtr();
  uint32_t last = millis();
  String err;
  while (w.done < size && err.isEmpty() && w.ok()) {
    size_t want = min(sizeof(buf), size - w.done);
    int n = s->available() > 0 ? s->readBytes(buf, min((size_t)s->available(), want)) : 0;
    if (n <= 0) {
      if (!s->connected() && s->available() <= 0) err = "受信が途中で切れました";
      else if (millis() - last > 15000) err = "受信が止まりました";
      else delay(2);
      continue;
    }
    last = millis();
    w.feed(buf, n);
    if (progress) progress(w.frac());
  }
  http.end();
  return w.finish(wantSha, err);
}

}  // namespace installer
