// Wi-Fi から SD へ書く HTTP サーバー（CoreS3 だけ）。仕様は sdweb.h。
#if defined(BOARD_CORES3)
#include "sdweb.h"
#include <ArduinoJson.h>
#include <WiFi.h>
#include "sdcat.h"
#include "sdfile.h"
#include "sdweb_page.h"
#include "xfer.h"

namespace sdweb {
namespace {
constexpr size_t kChunk = 16384;   // SD へまとめて書く単位（受け取りは TCP のセグメントごとに溜めて、これで書く）
WiFiServer *server = nullptr;
TaskHandle_t task = nullptr;
volatile bool stopReq = false, stopped = true;
std::string thePin;
Status st;
uint32_t lockUntil = 0;
int badPins = 0;

struct Conn {
  WiFiClient c;
  xfer::Request req;
  std::string pin, crc, expect;
  int64_t len = -1;
  bool chunked = false;
};

void setErr(const char *m) { strlcpy(st.lastError, m, sizeof(st.lastError)); }

void sendHead(Conn &k, int code, const char *type, int64_t len) {
  const char *msg = code == 200 ? "OK" : code == 400 ? "Bad Request" : code == 401 ? "Unauthorized" : code == 404 ? "Not Found" : code == 411 ? "Length Required" : code == 413 ? "Payload Too Large" : code == 429 ? "Too Many Requests" : code == 507 ? "Insufficient Storage" : "Error";
  k.c.printf("HTTP/1.1 %d %s\r\nContent-Type: %s\r\nConnection: close\r\nCache-Control: no-store\r\n", code, msg, type);
  if (len >= 0) k.c.printf("Content-Length: %lld\r\n", (long long)len);
  k.c.print("\r\n");
}
void sendText(Conn &k, int code, const std::string &body, const char *type = "application/json; charset=utf-8") {
  sendHead(k, code, type, body.size());
  k.c.write((const uint8_t *)body.data(), body.size());
}
void sendErr(Conn &k, int code, const char *m) {
  setErr(m);
  sendText(k, code, std::string("{\"error\":\"") + xfer::jsonEsc(m) + "\"}");
}

bool readLine(WiFiClient &c, std::string &out, uint32_t timeoutMs) {
  out.clear();
  uint32_t t0 = millis();
  while (millis() - t0 < timeoutMs) {
    if (!c.connected() && !c.available()) return false;
    if (c.available()) {
      int ch = c.read();
      if (ch == '\n') return true;
      if (ch != '\r') out += (char)ch;
      if (out.size() > 600) return false;
      t0 = millis();
    } else {
      delay(1);
    }
  }
  return false;
}

// 本体を捨てる（エラーで返すとき、接続を綺麗に閉じるため。大きいときは読まずに閉じる）
void drain(Conn &k) {
  int64_t left = k.len;
  uint32_t t0 = millis();
  uint8_t b[512];
  while (left > 0 && left < 65536 && millis() - t0 < 2000) {
    int n = k.c.available() ? k.c.read(b, (size_t)min<int64_t>(left, sizeof b)) : 0;
    if (n > 0) left -= n; else delay(1);
  }
}

void handlePut(Conn &k, const std::string &path) {
  if (!xfer::okPath(path)) { sendErr(k, 400, "path"); return; }
  if (k.len < 0) { sendErr(k, 411, "Content-Length required"); return; }
  if (k.len > 0x7FFFFFFFll) { sendErr(k, 413, "size"); return; }
  uint32_t wantCrc = 0;
  bool haveCrc = !k.crc.empty();
  if (haveCrc && !xfer::parseHex32(k.crc, wantCrc)) { sendErr(k, 400, "crc"); return; }
  if (k.expect.size()) k.c.print("HTTP/1.1 100 Continue\r\n\r\n");
  sdfile::Putter p;
  String e = p.begin(path, (uint32_t)k.len);
  if (!e.isEmpty()) { sendErr(k, e == "path" ? 400 : 507, e.c_str()); return; }
  uint8_t *buf = (uint8_t *)heap_caps_malloc(kChunk, MALLOC_CAP_8BIT);
  if (!buf) { p.abort(); sendErr(k, 507, "memory"); return; }
  strlcpy(st.current, path.c_str(), sizeof(st.current));
  st.bytes = 0;
  st.total = (uint32_t)k.len;
  st.active = true;
  uint32_t left = (uint32_t)k.len;
  const char *why = "";
  while (left && why[0] == 0) {
    size_t want = left < kChunk ? left : kChunk, got = 0;
    uint32_t last = millis();
    while (got < want) {
      int av = k.c.available();
      if (av > 0) {
        int n = k.c.read(buf + got, min((size_t)av, want - got));
        if (n > 0) { got += n; last = millis(); }
      } else if (!k.c.connected() || millis() - last > 10000) {
        why = "timeout";
        break;
      } else {
        delay(1);
      }
    }
    if (why[0]) break;
    if (!p.write(buf, want)) { why = "write"; break; }
    left -= want;
    st.bytes = st.total - left;
  }
  free(buf);
  String f;
  if (!why[0]) { f = p.finish(haveCrc, wantCrc); if (!f.isEmpty()) why = f.c_str(); }
  else p.abort();
  st.active = false;
  if (why[0]) { sendErr(k, 400, why); return; }
  st.files++;
  st.totalBytes += (uint32_t)k.len;
  if (path.compare(0, 6, "/apps/") == 0) st.appsRev++;
  sendText(k, 200, "{\"ok\":1,\"size\":" + std::to_string((uint32_t)k.len) + ",\"crc32\":\"" + [&] { char b[12]; snprintf(b, sizeof b, "%08x", (unsigned)p.crcValue()); return std::string(b); }() + "\"}");
}

void handleGet(Conn &k, const std::string &path) {
  if (!xfer::okPath(path)) { sendErr(k, 400, "path"); return; }
  File f;
  uint32_t size = 0;
  {
    sdlock::Guard g;
    if (!sdstore::begin()) { sendErr(k, 507, "sd"); return; }
    f = SD.open(path.c_str(), FILE_READ);
    if (!f || f.isDirectory()) { if (f) f.close(); sendErr(k, 404, "open"); return; }
    size = f.size();
  }
  sendHead(k, 200, "application/octet-stream", size);
  uint8_t *buf = (uint8_t *)heap_caps_malloc(kChunk, MALLOC_CAP_8BIT);
  if (buf) {
    for (uint32_t left = size; left && k.c.connected();) {
      int n;
      { sdlock::Guard g; n = f.read(buf, left < kChunk ? left : kChunk); }
      if (n <= 0) break;
      k.c.write(buf, n);
      left -= n;
    }
    free(buf);
  }
  sdlock::Guard g;
  f.close();
}

void handleLs(Conn &k, const std::string &dir) {
  if (!xfer::okDir(dir)) { sendErr(k, 400, "path"); return; }
  std::vector<sdfile::Entry> es;
  if (!sdfile::list(dir, es)) { sendErr(k, 404, "notdir"); return; }
  std::string o = "{\"path\":\"" + xfer::jsonEsc(dir) + "\",\"items\":[";
  for (size_t i = 0; i < es.size(); i++) {
    if (i) o += ",";
    o += "{\"n\":\"" + xfer::jsonEsc(es[i].name) + "\",\"d\":" + (es[i].dir ? "1" : "0") + ",\"s\":" + std::to_string(es[i].size) + "}";
  }
  o += "]}";
  sendText(k, 200, o);
}

void handleApps(Conn &k) {
  std::vector<sdcat::App> apps;
  sdstore::scan(apps);
  std::string o = "{\"apps\":[";
  for (size_t i = 0; i < apps.size(); i++) {
    if (i) o += ",";
    o += "{\"id\":\"" + xfer::jsonEsc(apps[i].id) + "\",\"name\":\"" + xfer::jsonEsc(apps[i].name) + "\",\"version\":\"" + xfer::jsonEsc(apps[i].version) +
         "\",\"size\":" + std::to_string(apps[i].size) + ",\"sha256\":\"" + apps[i].sha256 + "\"}";
  }
  o += "]}";
  sendText(k, 200, o);
}

void handleRegister(Conn &k, const std::string &id) {
  if (!sdcat::validId(id)) { sendErr(k, 400, "id"); return; }
  uint32_t size = 0;
  strlcpy(st.current, ("sha256 " + id).c_str(), sizeof(st.current));
  st.active = true;
  String h = sdfile::sha256(sdcat::binPath(id), size);
  st.active = false;
  if (h.isEmpty()) { sendErr(k, 404, "app.bin がありません"); return; }
  if (size < sdcat::kMinImage) { sendErr(k, 400, "app.bin が小さすぎます"); return; }
  std::string name, ver, desc;
  JsonDocument doc;
  {   // 今の app.json があれば、icon など書かなかった項目を残す
    sdlock::Guard g;
    File j = SD.open(sdcat::jsonPath(id).c_str(), FILE_READ);
    if (j) { deserializeJson(doc, j); j.close(); }
  }
  if (xfer::queryGet(k.req.query, "name", name) && !name.empty()) doc["name"] = name;
  if (xfer::queryGet(k.req.query, "version", ver) && !ver.empty()) doc["version"] = ver;
  if (xfer::queryGet(k.req.query, "description", desc)) { if (desc.empty()) doc.remove("description"); else doc["description"] = desc; }
  if (!doc["name"].is<const char *>()) doc["name"] = id;
  if (!doc["version"].is<const char *>()) doc["version"] = "1";
  doc["sha256"] = h.c_str();
  String out;
  serializeJson(doc, out);
  sdfile::Putter p;
  String e = p.begin(sdcat::jsonPath(id), out.length());
  if (e.isEmpty() && !p.write((const uint8_t *)out.c_str(), out.length())) e = "write";
  if (e.isEmpty()) e = p.finish(false, 0);
  else p.abort();
  if (!e.isEmpty()) { sendErr(k, 400, e.c_str()); return; }
  st.appsRev++;
  sendText(k, 200, std::string("{\"ok\":1,\"id\":\"") + id + "\",\"size\":" + std::to_string(size) + ",\"sha256\":\"" + h.c_str() + "\"}");
}

void handle(Conn &k) {
  std::string line, name, val;
  if (!readLine(k.c, line, 5000) || !xfer::parseRequestLine(line, k.req)) { sendText(k, 400, "{\"error\":\"request\"}"); return; }
  for (int i = 0; i < 40; i++) {
    if (!readLine(k.c, line, 5000)) return;
    if (line.empty()) break;
    if (!xfer::parseHeader(line, name, val)) continue;
    if (name == "content-length") { uint32_t v; k.len = xfer::parseU32(val, v) ? (int64_t)v : -2; }
    else if (name == "x-pin") k.pin = val;
    else if (name == "x-crc32") k.crc = val;
    else if (name == "expect") k.expect = val;
    else if (name == "transfer-encoding") k.chunked = true;
  }
  if (k.chunked) { sendErr(k, 411, "chunked not supported"); return; }
  std::string path;
  if (!xfer::urlDecode(k.req.path, path)) { sendErr(k, 400, "url"); return; }
  const std::string &m = k.req.method;
  if (m == "GET" && path == "/") {
    sendHead(k, 200, "text/html; charset=utf-8", strlen_P(kSdWebPage));
    k.c.write((const uint8_t *)kSdWebPage, strlen_P(kSdWebPage));
    return;
  }
  if (m == "GET" && path == "/api/ping") { sendText(k, 200, std::string("{\"ok\":1,\"xfer\":1,\"launcher\":\"") + LAUNCHER_VERSION + "\"}"); return; }
  if (path.compare(0, 5, "/api/") != 0) { sendErr(k, 404, "not found"); return; }
  // 認証
  if ((int32_t)(millis() - lockUntil) < 0) { drain(k); sendErr(k, 429, "locked"); return; }
  std::string pin = k.pin;
  if (pin.empty()) xfer::queryGet(k.req.query, "pin", pin);
  if (!xfer::pinEq(pin, thePin)) {
    st.badPins++;
    if (++badPins >= 5) { lockUntil = millis() + 60000; badPins = 0; }
    drain(k);
    sendErr(k, 401, "pin");
    return;
  }
  badPins = 0;
  if (path.compare(0, 8, "/api/sd/") == 0) {
    std::string p = path.substr(7);   // "/…"
    if (m == "PUT") handlePut(k, p);
    else if (m == "GET") handleGet(k, p);
    else if (m == "DELETE") {
      if (!xfer::okPath(p)) { sendErr(k, 400, "path"); return; }
      bool ex;
      { sdlock::Guard g; ex = sdstore::begin() && SD.exists(p.c_str()); }
      if (!ex) { sendErr(k, 404, "missing"); return; }
      if (!sdfile::removeTree(p)) { sendErr(k, 400, "remove"); return; }
      if (p.compare(0, 6, "/apps/") == 0) st.appsRev++;
      sendText(k, 200, "{\"ok\":1}");
    } else sendErr(k, 400, "method");
  } else if (m == "GET" && path == "/api/ls") {
    std::string d = "/";
    xfer::queryGet(k.req.query, "path", d);
    handleLs(k, d);
  } else if (m == "GET" && path == "/api/apps") {
    handleApps(k);
  } else if (m == "POST" && path == "/api/mkdir") {
    std::string d;
    if (!xfer::queryGet(k.req.query, "path", d) || !xfer::okDir(d) || d == "/") { sendErr(k, 400, "path"); return; }
    sdlock::Guard g;
    if (!sdstore::begin()) { sendErr(k, 507, "sd"); return; }
    sdfile::mkdirs((d.back() == '/' ? d : d + "/") + "x");
    sendText(k, SD.exists(d.c_str()) ? 200 : 400, SD.exists(d.c_str()) ? "{\"ok\":1}" : "{\"error\":\"mkdir\"}");
  } else if (m == "POST" && path.compare(0, 14, "/api/register/") == 0) {
    handleRegister(k, path.substr(14));
  } else {
    sendErr(k, 404, "not found");
  }
}

void serverTask(void *) {
  while (!stopReq) {
    WiFiClient c = server->accept();
    if (c) {
      c.setNoDelay(true);
      Conn k;
      k.c = c;
      handle(k);
      k.c.flush();
      k.c.stop();
    } else {
      vTaskDelay(pdMS_TO_TICKS(5));
    }
  }
  stopped = true;
  vTaskDelete(nullptr);
}
}  // namespace

bool begin(uint16_t port) {
  if (task) return true;
  thePin = xfer::makePin(esp_random());
  st = Status();
  lockUntil = 0;
  badPins = 0;
  server = new WiFiServer(port);
  server->begin();
  stopReq = false;
  stopped = false;
  if (xTaskCreate(serverTask, "sdweb", 12288, nullptr, 3, &task) != pdPASS) {
    server->stop();
    delete server;
    server = nullptr;
    task = nullptr;
    return false;
  }
  return true;
}

void end() {
  if (!task) return;
  stopReq = true;
  for (int i = 0; i < 200 && !stopped; i++) delay(10);
  task = nullptr;
  server->stop();
  delete server;
  server = nullptr;
}

bool running() { return task != nullptr; }
String pin() { return String(thePin.c_str()); }
const Status &status() { return st; }

}  // namespace sdweb
#endif
