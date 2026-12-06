#include "portal.h"
#include <DNSServer.h>
#include <WebServer.h>
#include <WiFi.h>
#include "ctl.h"

namespace portal {
namespace {
WebServer server(80);
DNSServer dns;
Cfg *cfg = nullptr;
String name, pass, message, scanOptions;
bool done = false, running = false;
uint32_t doneAt = 0;

String esc(const String &in) {
  String out;
  out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '&': out += "&amp;"; break;
      case '<': out += "&lt;"; break;
      case '>': out += "&gt;"; break;
      case '"': out += "&quot;"; break;
      case '\'': out += "&#39;"; break;
      default: out += c;
    }
  }
  return out;
}

String page(const String &body) {
  return String("<!doctype html><html lang=ja><meta charset=utf-8><meta name=viewport content='width=device-width,initial-scale=1'>"
                "<title>ControlDeck ランチャー</title><style>body{font-family:sans-serif;max-width:30em;margin:1em auto;padding:0 1em}"
                "label{display:block;margin:.8em 0 .2em;font-weight:bold}input,select{width:100%;padding:.6em;font-size:1em;box-sizing:border-box}"
                "button{margin-top:1.2em;padding:.8em 1.2em;font-size:1em}small{color:#555}.e{color:#b00}.o{color:#070}</style><body>") +
         body + "</body></html>";
}

void showForm(const String &note = "", bool ok = false) {
  String h = "<h1>ControlDeck ランチャー</h1>";
  if (note.length()) h += String("<p class=") + (ok ? "o" : "e") + ">" + esc(note) + "</p>";
  h += "<form method=post action=/save>";
  h += "<label>Wi-Fi の名前（2.4GHz）</label><input name=ssid list=nets value='" + esc(cfg->ssid) + "' required>";
  h += "<datalist id=nets>" + scanOptions + "</datalist>";
  h += "<label>Wi-Fi のパスワード</label><input name=pass type=password autocomplete=off placeholder='" +
       String(cfg->pass.length() ? "（変えないなら空のまま）" : "") + "'>";
  h += "<label>ControlDeck の住所</label><input name=url value='" + esc(cfg->url) +
       "' placeholder='http://192.168.x.x:8765' required><small>例: http://ControlDeck を動かしている PC の IP:8765</small>";
  h += "<label>組み付けの番号（6 桁）</label><input name=code inputmode=numeric pattern='[0-9]{6}' maxlength=6 placeholder='" +
       String(cfg->key.length() ? "組み付け済み（やり直すときだけ）" : "ControlDeck の Settings › アカウントで出す") + "'>";
  h += "<label>この機器の名前</label><input name=name maxlength=32 value='" + esc(cfg->name) + "'>";
  h += "<button>保存してつなぐ</button></form>";
  if (cfg->key.length()) h += "<form method=post action=/forget><button>この機器の鍵を消す</button></form>";
  server.send(200, "text/html; charset=utf-8", page(h));
}

void handleSave() {
  Cfg next = *cfg;
  next.ssid = server.arg("ssid");
  if (server.arg("pass").length()) next.pass = server.arg("pass");
  String url = server.arg("url");
  url.trim();
  while (url.endsWith("/")) url.remove(url.length() - 1);
  if (!url.startsWith("http://") && !url.startsWith("https://")) {
    showForm("ControlDeck の住所は http:// か https:// で始めてください");
    return;
  }
  next.url = url;
  String nm = server.arg("name");
  nm.trim();
  if (nm.length()) next.name = nm.substring(0, 32);
  String code = server.arg("code");
  code.trim();
  if (next.ssid.isEmpty()) {
    showForm("Wi-Fi の名前を入れてください");
    return;
  }
  message = "Wi-Fi につないでいます…";
  WiFi.disconnect(false);
  WiFi.begin(next.ssid.c_str(), next.pass.c_str());
  uint32_t t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) delay(50);
  if (WiFi.status() != WL_CONNECTED) {
    message = "Wi-Fi につながりません";
    showForm("Wi-Fi につながりませんでした。名前とパスワードを確かめてください（2.4GHz のみ）");
    return;
  }
  if (code.length()) {
    message = "組み付けています…";
    String key, error;
    if (!ctl::pair(next, code, key, error)) {
      message = "組み付けに失敗";
      showForm("組み付けに失敗しました: " + error);
      return;
    }
    next.key = key;
  }
  // 組み付けの番号が無くても Wi-Fi と住所は保存する（鍵は PC に USB でつないだときに ControlDeck が書き込める）
  *cfg = next;
  store::save(*cfg);
  message = "保存しました";
  server.send(200, "text/html; charset=utf-8", page(next.key.isEmpty()
      ? "<h1>Wi-Fi を保存しました</h1><p class=o>組み付けはまだです。ControlDeck の PC に USB でつなぐと自動で組み付けます（または番号を入れて保存し直す）。</p>"
      : "<h1>完了</h1><p class=o>保存して組み付けました。このページは閉じてかまいません。</p>"));
  doneAt = millis() + 1500;   // 応答が届いてから止める
}
}  // namespace

String apName() { return name; }
String apPassword() { return pass; }
String lastMessage() { return message; }
bool finished() { return done; }

void begin(Cfg &c) {
  cfg = &c;
  done = false;
  doneAt = 0;
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "ControlDeck-%02X%02X", mac[4], mac[5]);
  name = buf;
  const char alphabet[] = "abcdefghijkmnpqrstuvwxyz23456789";
  pass = "";
  for (int i = 0; i < 8; i++) pass += alphabet[esp_random() % (sizeof(alphabet) - 1)];
  WiFi.mode(WIFI_AP_STA);
  int n = WiFi.scanNetworks();   // 近くの Wi-Fi を 1 度だけ候補に出す（入力の補助。パスワードは入らない）
  scanOptions = "";
  for (int i = 0; i < n && i < 20; i++) scanOptions += "<option value='" + esc(WiFi.SSID(i)) + "'>";
  WiFi.scanDelete();
  WiFi.softAP(name.c_str(), pass.c_str());
  dns.start(53, "*", WiFi.softAPIP());
  server.on("/", HTTP_GET, [] { showForm(); });
  server.on("/save", HTTP_POST, handleSave);
  server.on("/forget", HTTP_POST, [] {
    cfg->key = "";
    store::save(*cfg);
    server.send(200, "text/html; charset=utf-8", page("<h1>鍵を消しました</h1><p>ControlDeck 側でも機器を取り消してください。</p><a href=/>戻る</a>"));
  });
  server.onNotFound([] {   // キャプティブ: どの住所でも設定ページへ
    server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/");
    server.send(302, "text/plain", "");
  });
  server.begin();
  message = "設定ページを開いています";
  running = true;
}

void loop() {
  if (!running) return;
  dns.processNextRequest();
  server.handleClient();
  if (doneAt && (int32_t)(millis() - doneAt) > 0) done = true;
}

void end() {
  if (!running) return;
  server.stop();
  dns.stop();
  WiFi.softAPdisconnect(true);
  running = false;
  WiFi.mode(WIFI_OFF);
}
}  // namespace portal
