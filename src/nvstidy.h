// M5OS: NVS の片付け（OS が持つ古い記録だけを消す。アプリのセーブには触らない）。docs/os.md 11 章
// CoreS3 の nvs は 20KB（504 項目）しかなく、2026-12-12 に 470 項目が埋まって OS の記録が書けなくなった。
// アプリのセーブも同じ場所なので、埋まるとセーブに失敗する。中身は、
//   - Wi-Fi の部品が自分で保存する設定（nvs.net80211・99 項目）: OS は cdwifi を使うので要らない。WiFi.persistent(false) で以後は書かない
//   - ランチャー時代の区画ごとの記録（cdlaunch の h/p/u<区画の番地>・s<N>・A_<id>）と旧ランチャーの m5boot: M5OS では区画にアプリを置かない
#pragma once
#if defined(M5OS)
#include <nvs.h>
#include <nvs_flash.h>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nvstidy {

// ランチャー時代の区画の番地を名前に持つ鍵か（h480000・p10000・u9c0000 など。番地は 64KB の倍数）
inline bool partitionKey(const char *k) {
  if ((k[0] != 'h' && k[0] != 'p' && k[0] != 'u') || !k[1]) return false;
  char *end = nullptr;
  unsigned long v = strtoul(k + 1, &end, 16);
  return end && !*end && v >= 0x10000 && (v & 0xffff) == 0 && v < 0x1000000;
}
inline bool obsoleteKey(const char *k) {
  if (partitionKey(k)) return true;
  if (k[0] == 's' && k[1] >= '0' && k[1] <= '9' && !k[2]) return true;   // 旧 shim の s<N>
  if (!strncmp(k, "A_", 2)) return true;                                  // 旧: 面の番号
  return !strcmp(k, "osrt2");                                              // 計測の一時の鍵
}

inline void eraseNamespace(const char *ns) {
  nvs_handle_t h;
  if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) return;
  nvs_erase_all(h);
  nvs_commit(h);
  nvs_close(h);
}

// 返り値: 消した項目の数
inline int run() {
  int n = 0;
  std::vector<std::string> drop;
  nvs_iterator_t it = nullptr;
  for (esp_err_t e = nvs_entry_find("nvs", "cdlaunch", NVS_TYPE_ANY, &it); e == ESP_OK; e = nvs_entry_next(&it)) {
    nvs_entry_info_t info;
    nvs_entry_info(it, &info);
    if (obsoleteKey(info.key)) drop.push_back(info.key);
  }
  nvs_release_iterator(it);
  nvs_handle_t h;
  if (!drop.empty() && nvs_open("cdlaunch", NVS_READWRITE, &h) == ESP_OK) {
    for (auto &k : drop) n += nvs_erase_key(h, k.c_str()) == ESP_OK;
    nvs_commit(h);
    nvs_close(h);
  }
  for (const char *ns : {"m5boot", "nvs.net80211"}) {
    int c = 0;
    it = nullptr;
    for (esp_err_t e = nvs_entry_find("nvs", ns, NVS_TYPE_ANY, &it); e == ESP_OK; e = nvs_entry_next(&it)) c++;
    nvs_release_iterator(it);
    if (c) { eraseNamespace(ns); n += c; }
  }
  return n;
}

}  // namespace nvstidy
#endif
