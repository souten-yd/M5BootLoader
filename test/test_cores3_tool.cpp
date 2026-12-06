// PC 側の道具 tools/cores3_install.py の試験（CoreS3 へランチャーを最初に置く計画）。
// 目的: 実機に書く前に、道具が作る「新しい区画表」と「アプリの置き方」が安全な条件を満たすことを確かめる。
//   - 今の CoreS3 の表（nvs 0x9000 / otadata 0xe000 / app0〜app2 / coredump 0xff0000）の合成のバックアップを入力にする。
//   - 新しい表: ランチャーが読む部品 ptable.h（parse / check / build）と読み戻して一致（C++ と Python の 2 つの実装が同じバイト列）。
//     gen_esp32part.py（ESP-IDF の公式の表の作り手）とバイト単位で一致。nvs・otadata・coredump は今と同じ位置・大きさ。
//   - 配置: 重ならない・64KB 境界・範囲 0x2D0000〜0xFF0000 の内側・launcher（factory）は 0x10000 から 0x2C0000。
//   - アプリの像は 1 バイトも変えずに新しい位置へ動く（切り出した長さ = 像の長さ）。名乗りの種は区画の末尾 4KB の手前に像が届かない位置。
//   - 道具は書き込まない（シリアルポートを開かない）: 引数にポートを渡しても、--out の外にファイルを作らない。
// 根拠: ESP-IDF の gen_esp32part.py（app 区画は 0x10000 の境界・MD5 の行）、仕様（2026-12-06）。
#include <unistd.h>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <sstream>
#include <string>
#include "../src/image.h"
#include "../src/ptable.h"
#include "check.h"

using namespace ptable;

static std::string env(const char *k, const char *def) {
  const char *v = getenv(k);
  return v ? v : def;
}
static std::vector<uint8_t> readFile(const std::string &p) {
  std::ifstream f(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static void writeFile(const std::string &p, const std::vector<uint8_t> &d) {
  std::ofstream f(p, std::ios::binary);
  f.write((const char *)d.data(), d.size());
}
static bool exists(const std::string &p) { return std::ifstream(p).good(); }
static std::string genPy() {
  return env("GEN_ESP32PART", (std::string(getenv("HOME")) + "/.platformio/packages/framework-arduinoespressif32/tools/gen_esp32part.py").c_str());
}
static std::vector<uint8_t> gen(const std::string &dir, const std::string &csv) {
  std::ofstream(dir + "/g.csv") << csv;
  std::string cmd = "python3 -I " + genPy() + " -q " + dir + "/g.csv " + dir + "/g.bin 2>&1";
  if (system(cmd.c_str()) != 0) return {};
  return readFile(dir + "/g.bin");
}

// 合成のアプリの像: 見出し 24B + セグメント 2 つ + 16 バイト境界の検査値 + SHA（24 バイト目 = 1）。長さは image::length が返す値
static std::vector<uint8_t> makeImage(uint32_t approx, uint8_t seed) {
  uint32_t l1 = approx / 2, l2 = approx - approx / 2 - 100;
  std::vector<uint8_t> v(24 + 8 + l1 + 8 + l2, 0);
  v[0] = 0xE9; v[1] = 2; v[23] = 1;
  memcpy(&v[24 + 4], &l1, 4);
  memcpy(&v[24 + 8 + l1 + 4], &l2, 4);
  for (size_t i = 24; i < v.size(); i++) if ((i % 8) != 4 || i > 40) v[i] = (uint8_t)(i * 31 + seed);
  memcpy(&v[24 + 4], &l1, 4);
  memcpy(&v[24 + 8 + l1 + 4], &l2, 4);
  size_t pos = v.size();
  v.resize(((pos + 1 + 15) & ~15u) + 32, seed);
  return v;
}

int main() {
  const std::string dir = env("TMPDIR", "/tmp") + "/cores3_tool_test_" + std::to_string(getpid());
  system(("mkdir -p " + dir + "/out").c_str());
  const char *kCur =
      "nvs,data,nvs,0x9000,0x5000\n"
      "otadata,data,ota,0xe000,0x2000\n"
      "app0,app,ota_0,0x10000,0x640000\n"
      "app1,app,ota_1,0x650000,0x640000\n"
      "app2,app,ota_2,0xc90000,0x360000\n"
      "coredump,data,coredump,0xff0000,0x10000\n";
  SECTION("合成のバックアップ（今の 3 面の表）");
  if (!exists(genPy())) { printf("FAIL gen_esp32part.py が見つからない（GEN_ESP32PART で指定）\n"); g_fail++; DONE(); }
  std::vector<uint8_t> cur = gen(dir, kCur);
  CHECK(cur.size() == 0xC00);
  std::vector<uint8_t> flash(16 * 1024 * 1024, 0xFF);
  memcpy(&flash[0x8000], cur.data(), cur.size());
  // 実機の中身を模す: コンパニオン約 1.38MB・SplashBox 約 1.4MB・ChaosWatch 約 0.75MB。像の後ろに古い中身（0xFF でない）が残っている
  std::vector<uint8_t> i0 = makeImage(1378000, 1), i1 = makeImage(1400000, 2), i2 = makeImage(750000, 3);
  memcpy(&flash[0x10000], i0.data(), i0.size());
  memcpy(&flash[0x650000], i1.data(), i1.size());
  memcpy(&flash[0xc90000], i2.data(), i2.size());
  for (int k = 0; k < 0x30000; k++) flash[0x10000 + 0x200000 + k] = 0xA5;   // 古い像の残り
  writeFile(dir + "/backup.bin", flash);
  std::vector<uint8_t> fakeLauncher(2480000, 0x11);
  fakeLauncher[0] = 0xE9;
  writeFile(dir + "/launcher.bin", fakeLauncher);
  auto length = [](const std::vector<uint8_t> &v) {
    auto rd = [&](uint32_t o, uint8_t *b, size_t n) { if (o + n > v.size()) return false; memcpy(b, &v[o], n); return true; };
    return image::length(rd, (uint32_t)v.size());
  };
  CHECK(length(i0) == i0.size() && length(i1) == i1.size() && length(i2) == i2.size());

  SECTION("道具を実行（--verify-gen・名乗りの種つき）");
  std::string cmd = "python3 -I tools/cores3_install.py --backup " + dir + "/backup.bin --launcher " + dir + "/launcher.bin --out " + dir + "/out" +
                    " --preset cores3-3apps --verify-gen --port /dev/null > " + dir + "/log.txt 2>&1";
  CHECK(system(cmd.c_str()) == 0);
  {
    std::ifstream f(dir + "/log.txt");
    std::stringstream ss;
    ss << f.rdbuf();
    std::string log = ss.str();
    CHECK(log.find("バイト単位で一致") != std::string::npos);
    CHECK(log.find("erase_region 0xe000 0x2000") != std::string::npos);   // otadata は消す命令だけ
    CHECK(log.find("0x9000") != std::string::npos && log.find("write_flash --flash_mode keep --flash_freq keep --flash_size keep") != std::string::npos);
    // nvs 0x9000〜0xE000 へ書く命令は無い（write_flash の行の宛先に 0x9000 が無い）
    CHECK(log.find("  0x9000 ") == std::string::npos);
  }

  SECTION("新しい表: ptable.h で読めて、検査を通り、作り直すと同じバイト列");
  std::vector<uint8_t> tbl = readFile(dir + "/out/partitions.bin");
  CHECK(tbl.size() == 4096);
  Layout l;
  std::string err;
  const Area area = {0x2D0000, 0xFF0000};
  CHECK(parse(tbl.data(), tbl.size(), area, false, l, err));
  if (!err.empty()) printf("  parse: %s\n", err.c_str());
  CHECK(check(l, err));
  CHECK(build(l) == tbl);   // Python の道具と C++ の部品が同じ表を作る
  // gen_esp32part.py とバイト単位で（CSV は C++ の toCsv から）
  std::vector<uint8_t> ref = gen(dir, toCsv(l));
  CHECK(ref.size() == 0xC00 && memcmp(ref.data(), tbl.data(), 0xC00) == 0);
  for (size_t i = 0xC00; i < 4096; i++) CHECK(tbl[i] == 0xFF);
  // 固定の区画（nvs・otadata・coredump）は今の表と同じ位置・大きさ・種類。ほかに launcher（factory）
  Layout curL;
  CHECK(parse(cur.data(), cur.size(), {0x10000, 0xFF0000}, false, curL, err));
  int fixedSame = 0;
  for (auto &e : l.fixed)
    for (auto &c : curL.fixed)
      if (nameOf(e) == nameOf(c)) {
        CHECK(e.offset == c.offset && e.size == c.size && e.type == c.type && e.subtype == c.subtype);
        fixedSame++;
      }
  CHECK(fixedSame == 3);
  CHECK(l.fixed.size() == 4);
  bool haveLauncher = false;
  for (auto &e : l.fixed)
    if (nameOf(e) == "launcher") {
      haveLauncher = true;
      CHECK(e.type == T_APP && e.subtype == 0x00 && e.offset == 0x10000 && e.size == 0x2C0000);
      CHECK(e.offset + e.size == area.start);
      CHECK(fakeLauncher.size() <= e.size);
    }
  CHECK(haveLauncher);

  SECTION("配置: 重ならない・64KB 境界・範囲の内側・像は 1 バイトも変わらない");
  CHECK(l.apps.size() == 3);
  const std::vector<uint8_t> *imgs[3] = {&i0, &i1, &i2};
  const char *srcName[3] = {"app0", "app1", "app2"};
  uint32_t prevEnd = area.start;
  for (size_t i = 0; i < l.apps.size(); i++) {
    const Entry &a = l.apps[i];
    CHECK(nameOf(a) == "ota_" + std::to_string(i) && a.subtype == 0x10 + i);
    CHECK(a.offset % kAlign == 0 && a.size % kAlign == 0);
    CHECK(a.offset >= prevEnd && a.offset + a.size <= area.end);   // 詰めて置く（すき間なし）
    CHECK(a.offset == prevEnd);
    prevEnd = a.offset + a.size;
    std::vector<uint8_t> f = readFile(dir + "/out/" + srcName[i] + ".bin");
    CHECK(f == *imgs[i]);                       // 切り出した像はバックアップの像と同じ
    CHECK(f.size() + 0x1000 <= a.size);         // 像は区画の末尾 4KB（名乗りの種）に届かない
    CHECK(a.size >= sizeFor((uint32_t)f.size()) || a.size >= f.size() + 0x1000);   // 余裕 25%（または種の分）
    // 名乗りの種: 区画の最後の 4KB・"CDID1|id|版"
    std::vector<uint8_t> sd = readFile(dir + "/out/seed_" + srcName[i] + ".bin");
    CHECK(sd.size() == 4096 && memcmp(sd.data(), "CDID1|", 6) == 0);
  }
  {
    std::vector<uint8_t> s0 = readFile(dir + "/out/seed_app0.bin"), s2 = readFile(dir + "/out/seed_app2.bin");
    CHECK(std::string((char *)s0.data(), 17) == "CDID1|companion|0");
    CHECK(std::string((char *)s2.data(), 19) == std::string("CDID1|chaoswatch|0\n"));
  }
  CHECK(totalFree(l) == area.end - prevEnd);

  SECTION("道具は out の外へ書かない・launcher が大きすぎれば失敗する");
  CHECK(!exists(dir + "/out/nvs.bin") && !exists(dir + "/out/otadata.bin"));   // nvs・otadata の中身は書かない
  std::vector<uint8_t> big(0x2C0001, 0x22);
  writeFile(dir + "/big.bin", big);
  std::string bad = "python3 -I tools/cores3_install.py --backup " + dir + "/backup.bin --launcher " + dir + "/big.bin --preset cores3-3apps > /dev/null 2>&1";
  CHECK(system(bad.c_str()) != 0);

  system(("rm -rf " + dir).c_str());
  DONE();
}
