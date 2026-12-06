// 区画表の部品（src/ptable.h・src/image.h）の試験。
// 目的: 実機の区画表を書き換える処理の「表を作る部分」を、電源が切れても壊れない前提のまま host で全部確かめる。
//   表を 1 バイトでも間違えると起動できなくなる（USB の ROM 書き込みでしか戻せない）ので、実機に書く前にここで確定させる。
// 根拠:
//   - バイト列の形式は ESP-IDF の gen_esp32part.py（PlatformIO の framework-arduinoespressif32/tools）が正。同じ表を CSV にして
//     その出力と 1 バイト単位で比べる（MD5 の行を含む）。
//   - 移し替えの仕様（2026-12-06）: 今の 3 面（各 4MB）は中身を動かさず、「中身＋余裕 25% を 64KB へ切り上げ」へ縮める。
//   - 固定の区画（nvs・otadata・工場の面・coredump）の位置は変えない。アプリの領域は 0x2E0000〜0xFF0000。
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
static const Area kSw = {0x2E0000, 0xFF0000};
static const uint32_t MB = 1024 * 1024;

static std::string env(const char *k, const char *def) {
  const char *v = getenv(k);
  return v ? v : def;
}
static std::vector<uint8_t> readFile(const std::string &p) {
  std::ifstream f(p, std::ios::binary);
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}
static bool exists(const std::string &p) { return std::ifstream(p).good(); }

// 今の機体の表（partitions/launcher_16MB.csv と同じ）を gen_esp32part.py で作る
static std::string gen(const std::string &csv, std::string &outBin) {
  std::string dir = env("TMPDIR", "/tmp") + "/ptable_test_" + std::to_string(getpid());
  system(("mkdir -p " + dir).c_str());
  std::ofstream(dir + "/t.csv") << csv;
  std::string py = env("GEN_ESP32PART", (std::string(getenv("HOME")) + "/.platformio/packages/framework-arduinoespressif32/tools/gen_esp32part.py").c_str());
  if (!exists(py)) return "";
  std::string cmd = "python3 -I " + py + " -q " + dir + "/t.csv " + dir + "/t.bin 2>&1";
  if (system(cmd.c_str()) != 0) return "";
  outBin = dir + "/t.bin";
  return py;
}

static const char *kLegacyCsv =
    "nvs,data,nvs,0x9000,0x10000\n"
    "otadata,data,ota,0x19000,0x2000\n"
    "launcher,app,factory,0x20000,0x2C0000\n"
    "ota_0,app,ota_0,0x2E0000,0x400000\n"
    "ota_1,app,ota_1,0x6E0000,0x400000\n"
    "ota_2,app,ota_2,0xAE0000,0x400000\n"
    "storage,data,spiffs,0xEE0000,0x110000\n"
    "coredump,data,coredump,0xFF0000,0x10000\n";

static Layout legacy(bool drop = true) {
  std::string bin;
  std::string py = gen(kLegacyCsv, bin);
  std::vector<uint8_t> b = readFile(bin);
  Layout l;
  std::string err;
  if (!parse(b.data(), b.size(), kSw, drop, l, err)) printf("parse: %s\n", err.c_str());
  return l;
}
static Entry app(uint32_t off, uint32_t size) {
  Entry e;
  e.type = T_APP;
  e.offset = off;
  e.size = size;
  return e;
}
static Layout withApps(std::initializer_list<std::pair<uint32_t, uint32_t>> v) {
  Layout l = legacy();
  l.apps.clear();
  for (auto &p : v) l.apps.push_back(app(p.first, p.second));
  renumber(l);
  return l;
}

int main() {
  SECTION("MD5（RFC 1321 の既知の値）");
  {
    uint8_t d[16];
    md5((const uint8_t *)"abc", 3, d);
    char h[33];
    for (int i = 0; i < 16; i++) snprintf(h + i * 2, 3, "%02x", d[i]);
    CHECK(std::string(h) == "900150983cd24fb0d6963f7d28e17f72");
    md5((const uint8_t *)"", 0, d);
    for (int i = 0; i < 16; i++) snprintf(h + i * 2, 3, "%02x", d[i]);
    CHECK(std::string(h) == "d41d8cd98f00b204e9800998ecf8427e");
  }

  SECTION("gen_esp32part.py と 1 バイト単位で同じ");
  std::string bin;
  std::string py = gen(kLegacyCsv, bin);
  if (py.empty()) {
    printf("FAIL gen_esp32part.py が見つからない・動かない（GEN_ESP32PART で指定）\n");
    g_fail++;
  } else {
    std::vector<uint8_t> ref = readFile(bin);
    Layout l = legacy(false);
    CHECK(ref.size() == 0xC00);
    std::vector<uint8_t> mine = build(l);
    CHECK(mine.size() == 4096);
    CHECK(memcmp(mine.data(), ref.data(), ref.size()) == 0);
    for (size_t i = 0xC00; i < 4096; i++) CHECK(mine[i] == 0xFF);
    // 範囲の中の spiffs を外し、アプリを 3 つ別の大きさにした表も、CSV から作った表と同じ
    Layout m = withApps({{0x2E0000, 0x80000}, {0x360000, 0x50000 + 0x10000}, {0x700000, 0x200000}});
    std::string bin2;
    gen(toCsv(m), bin2);
    std::vector<uint8_t> ref2 = readFile(bin2);
    std::vector<uint8_t> mine2 = build(m);
    CHECK(memcmp(mine2.data(), ref2.data(), ref2.size()) == 0);
    // 16 個
    Layout big = legacy();
    big.apps.clear();
    for (int i = 0; i < 16; i++) big.apps.push_back(app(0x2E0000 + i * 0x80000, 0x80000));
    renumber(big);
    std::string bin3;
    gen(toCsv(big), bin3);
    std::vector<uint8_t> ref3 = readFile(bin3);
    std::vector<uint8_t> mine3 = build(big);
    CHECK(memcmp(mine3.data(), ref3.data(), ref3.size()) == 0);
    // 読み戻し（parse → build）で同じ
    Layout back;
    std::string err;
    CHECK(parse(mine2.data(), mine2.size(), kSw, true, back, err));
    CHECK(build(back) == mine2);
    // 壊れた表は拒否（MD5 違い・magic 違い）
    std::vector<uint8_t> bad = mine2;
    bad[40] ^= 1;
    CHECK(!parse(bad.data(), bad.size(), kSw, true, back, err));
  }

  SECTION("sizeFor: 中身＋25% を 64KB へ切り上げ");
  CHECK(sizeFor(758144) == 0xF0000);        // ChaosWatch 758,144B → ×1.25 = 947,680 → 64KB へ切り上げ 0xF0000
  CHECK(sizeFor(3444464) == 0x420000);      // コンパニオン 0.5.0（3.44MB）→ 4,305,580 → 0x420000
  CHECK(sizeFor(1) == 0x10000);
  CHECK(sizeFor(0x10000, 0) == 0x10000);
  CHECK(sizeFor(0x10001, 0) == 0x20000);
  CHECK(sizeFor(0x40000) == 0x50000);       // ちょうど 25% 増し

  SECTION("今の 3 面の表からの移し替え");
  {
    Layout l = legacy();
    CHECK(l.droppedStorage);
    CHECK(l.apps.size() == 3);
    CHECK(l.fixed.size() == 4);   // nvs・otadata・launcher・coredump（storage は外れる）
    Layout old = l;
    // ota_0 = コンパニオン 3,444,464B、ota_1 = ChaosWatch 758,144B、ota_2 は空き
    std::map<uint32_t, uint32_t> len = {{0x2E0000, 3444464}, {0x6E0000, 758144}, {0xAE0000, 0}};
    Layout m = planMigrate(l, len);
    std::string err;
    CHECK(check(m, err));
    CHECK(m.apps.size() == 2);                       // 空の区画は外れる
    CHECK(m.apps[0].offset == 0x2E0000 && m.apps[0].size == 0x400000);   // 開始位置は動かない。余裕込みが今の 4MB を超えるので縮めない（小さくするだけ）
    CHECK(m.apps[1].offset == 0x6E0000 && m.apps[1].size == sizeFor(758144));
    CHECK(nameOf(m.apps[1]) == "ota_1" && m.apps[1].subtype == 0x11);
    CHECK(sameFixed(old, m));                        // 工場の面などは動かない
    CHECK(largestFree(m) > 0x600000);                // 空きが 1 つの大きな塊になる
    CHECK(totalFree(m) == 0xFF0000 - 0x2E0000 - m.apps[0].size - m.apps[1].size);
    // 2 回目（途中で電源が切れて再実行）は同じ表 = 冪等
    Layout m2 = planMigrate(m, len);
    CHECK(sameApps(m, m2));
    // 中身が区画より大きいことはない（小さくするだけ）
    std::map<uint32_t, uint32_t> huge = {{0x2E0000, 0x3F0000}};
    CHECK(planMigrate(l, huge).apps[0].size == 0x400000);
  }

  SECTION("入れる（first-fit・16 個の上限）");
  {
    Layout m = withApps({{0x2E0000, 0x400000}, {0x6E0000, 0xF0000}});
    Plan p = planInstall(m, -1, 500000);
    CHECK(p.kind == Kind::NewPart);
        CHECK(p.off == 0x7D0000);
    CHECK(p.size == sizeFor(500000));
    std::string err;
    CHECK(check(p.next, err));
    CHECK(p.next.apps.size() == 3 && nameOf(p.next.apps[2]) == "ota_2");
    // 間に空きがあれば、その最初に入る所へ（first-fit）。小さい空きは飛ばす
    Layout g = withApps({{0x2E0000, 0x10000}, {0x300000, 0x100000}, {0x600000, 0x100000}});   // 0x2F0000 に 64KB、0x400000〜0x600000 に 2MB の空き
    Plan q = planInstall(g, -1, 40000);   // 50000 → 0x10000: 64KB の穴にちょうど入る
    CHECK(q.off == 0x2F0000);
    Plan q2 = planInstall(g, -1, 600000);   // 750000 → 0xB0000: 64KB の穴は飛ばして 0x400000
    CHECK(q2.kind == Kind::NewPart && q2.off == 0x400000);
    // 16 個
    Layout full = legacy();
    full.apps.clear();
    for (int i = 0; i < 16; i++) full.apps.push_back(app(0x2E0000 + i * 0x20000, 0x10000));
    renumber(full);
    CHECK(check(full, err));
    Plan r = planInstall(full, -1, 1000);
    CHECK(r.kind == Kind::Failed && !r.msg.empty());
    // 17 個は検査で落ちる
    full.apps.push_back(app(0x2E0000 + 16 * 0x20000, 0x10000));
    CHECK(!check(full, err));
  }

  SECTION("更新（入る・別の場所へ・入らない）");
  {
    Layout m = withApps({{0x2E0000, 0x440000}, {0x720000, 0xF0000}});
    // 今の区画に入る → その場
    Plan a = planInstall(m, 0x720000, 800000);
    CHECK(a.kind == Kind::InPlace && a.off == 0x720000 && !a.removesOld);
    CHECK(sameApps(a.next, m));
    // 余裕（25%）の中で大きくなっても同じ場所: 758144 → 900000 まで OK（0xF0000 = 983,040）
    Layout cw = withApps({{0x2E0000, sizeFor(758144)}});
    CHECK(planInstall(cw, 0x2E0000, 900000).kind == Kind::InPlace);
    // 入らない → 別の空きへ新しく入れ、成功後に古い区画を外す
    Plan b = planInstall(m, 0x720000, 2 * MB);
    CHECK(b.kind == Kind::NewPart && b.removesOld && b.oldOff == 0x720000);
    CHECK(b.off == 0x810000 && b.size == sizeFor(2 * MB));   // 古い区画（0x720000〜0x810000）の直後の空きへ。古い区画は書き終わるまで消さない
    // 古い区画が表から外れた表になる
    bool oldGone = true;
    for (auto &e : b.next.apps) oldGone &= e.offset != 0x720000;
    CHECK(oldGone);
    std::string err;
    CHECK(check(b.next, err));
    // 別の空きが無い（古い区画を消せば入るが、消すまでは入らない）
    Layout t = withApps({{0x2E0000, 0x440000}, {0x720000, 0x700000}});   // 残りの空き 0x720000+0x700000=0xE20000 → 末まで 0x1D0000
    Plan c = planInstall(t, 0x720000, 0x701000);   // 今の区画（0x700000）を超える。必要 0x8D0000・空きは 0x1D0000 だけ。古い区画を消せばちょうど入る
    CHECK(c.kind == Kind::Failed);
    CHECK(c.shortBytes > 0 && !c.hints.empty());
    bool hintOld = false;
    for (auto h : c.hints) hintOld |= h == 0x720000;
    CHECK(hintOld);   // 古い版自身を消せば入る
  }

  SECTION("入らない: あと何 MB・何を消せば入るか・細切れ");
  {
    // 領域 0x2E0000〜0xFF0000 = 13.06MB。2 つのアプリが端と真ん中にいて、空きが 2 つに割れている
    Layout f = withApps({{0x2E0000, 0x300000}, {0x7E0000, 0x300000}, {0xCE0000, 0x300000}});   // 空き: 0x5E0000〜0x7E0000(2MB)・0xAE0000〜0xCE0000(2MB)・0xFE0000〜0xFF0000(64KB)
    CHECK(totalFree(f) == 0x200000 + 0x200000 + 0x10000);
    Plan p = planInstall(f, -1, 3 * MB);   // 必要 3.75MB→ 0x3C0000。連続の最大は 2MB
    CHECK(p.kind == Kind::Failed);
    CHECK(p.fragmented);                                   // 合計 4.06MB は足りるが連続でない
    CHECK(p.freeLargest == 0x200000);
    CHECK(p.shortBytes == p.need - 0x200000);
    CHECK(p.hints.size() == 3);                            // どれを消しても連続が広がって入る
    Plan q = planInstall(f, -1, 12 * MB);
    CHECK(q.kind == Kind::Failed && !q.fragmented);        // 合計でも足りない
    CHECK(q.hints.empty());
    // 詰め直し（アプリを下へ移す）は今回は作らない: 試験は「細切れと分かって消す候補を返す」ところまで
  }

  SECTION("消す");
  {
    Layout m = withApps({{0x2E0000, 0x100000}, {0x400000, 0x100000}, {0x600000, 0x100000}});
    Plan r = planRemove(m, 0x400000);
    CHECK(r.kind == Kind::InPlace);
    CHECK(r.next.apps.size() == 2);
    CHECK(r.next.apps[1].offset == 0x600000 && nameOf(r.next.apps[1]) == "ota_1");   // 番号は詰まる（台帳は offset で引く）
    CHECK(planRemove(m, 0x123000).kind == Kind::Failed);
    CHECK(totalFree(r.next) == totalFree(m) + 0x100000);
  }

  SECTION("検査（重なり・境界・範囲・固定の変更）");
  {
    std::string err;
    Layout o = withApps({{0x2E0000, 0x100000}, {0x3E0000, 0x100000}});
    CHECK(check(o, err));    // 0x2E0000+0x100000 = 0x3E0000 ちょうど隣: 重ならない
    o = withApps({{0x2E0000, 0x100000}, {0x3D0000, 0x100000}});
    CHECK(!check(o, err));   // 重なる
    o = withApps({{0x2E0000, 0x100000}, {0x3E0000 + 0x1000, 0x100000}});
    CHECK(!check(o, err));   // 64KB 境界でない
    o = withApps({{0x2D0000, 0x100000}});
    CHECK(!check(o, err));   // 範囲の外（工場の面に食い込む）
    o = withApps({{0xF80000, 0x100000}});
    CHECK(!check(o, err));   // coredump に食い込む
    o = withApps({{0x2E0000, 0x18000}});
    CHECK(!check(o, err));   // 大きさが 64KB の倍数でない
    // 固定の区画を動かすと sameFixed が落ちる
    Layout y = legacy();
    Layout z = y;
    z.fixed[2].size -= 0x10000;
    CHECK(!sameFixed(y, z));
    CHECK(sameFixed(y, y));
  }

  SECTION("工場の面が無い機種（CoreS3）でも同じ部品で動く（範囲を引数で渡す）");
  {
    // CoreS3: nvs 0x9000 / otadata 0xe000 / app0 0x10000 / app1 0x650000 / app2 0xc90000 / coredump 0xff0000。範囲はアプリの 3 区画の全域
    const char *csv =
        "nvs,data,nvs,0x9000,0x5000\n"
        "otadata,data,ota,0xe000,0x2000\n"
        "app0,app,ota_0,0x10000,0x640000\n"
        "app1,app,ota_1,0x650000,0x640000\n"
        "app2,app,ota_2,0xc90000,0x360000\n"
        "coredump,data,coredump,0xff0000,0x10000\n";
    std::string b;
    gen(csv, b);
    std::vector<uint8_t> v = readFile(b);
    Layout l;
    std::string err;
    CHECK(parse(v.data(), v.size(), {0x10000, 0xFF0000}, true, l, err));
    CHECK(l.apps.size() == 3 && l.fixed.size() == 3);
    CHECK(check(l, err));
    CHECK(totalFree(l) == 0);
    Plan p = planRemove(l, 0x650000);
    CHECK(check(p.next, err));
    Plan q = planInstall(p.next, -1, 2 * MB);
    CHECK(q.kind == Kind::NewPart && q.off == 0x650000);
    std::vector<uint8_t> out = build(q.next);
    gen(toCsv(q.next), b);
    std::vector<uint8_t> ref = readFile(b);
    CHECK(memcmp(out.data(), ref.data(), ref.size()) == 0);
  }

  SECTION("画像の長さ（image.h）");
  {
    // 合成: 見出し 24B・セグメント 2 つ（100B・50B）→ 24+8+100+8+50 = 190 → 検査値の位置は 192-1 → 長さ 192 + SHA 32
    std::vector<uint8_t> img(4096, 0xFF);
    img[0] = 0xE9;
    img[1] = 2;
    img[23] = 1;
    uint32_t l1 = 100, l2 = 50;
    memcpy(&img[24 + 4], &l1, 4);
    memcpy(&img[24 + 8 + 100 + 4], &l2, 4);
    auto rd = [&](uint32_t o, uint8_t *b, size_t n) { if (o + n > img.size()) return false; memcpy(b, &img[o], n); return true; };
    CHECK(image::length(rd, 4096) == 192 + 32);
    img[23] = 0;
    CHECK(image::length(rd, 4096) == 192);
    img[0] = 0;
    CHECK(image::length(rd, 4096) == 0);                 // 画像ではない
    img[0] = 0xE9;
    l1 = 1u << 30;
    memcpy(&img[28], &l1, 4);
    CHECK(image::length(rd, 4096) == 0);                 // 区画より大きい長さは拒否
    // 実物: ビルドしたランチャーの firmware.bin（あれば）は、長さがファイルの大きさと一致する
    std::string fw = env("LAUNCHER_FW", ".pio/build/launcher-offline/firmware.bin");
    if (exists(fw)) {
      std::vector<uint8_t> f = readFile(fw);
      auto rd2 = [&](uint32_t o, uint8_t *b, size_t n) { if (o + n > f.size()) return false; memcpy(b, &f[o], n); return true; };
      CHECK(image::length(rd2, 0x2C0000) == f.size());
    } else {
      printf("  (firmware.bin が無いので実物の照合は省略)\n");
    }
  }
  DONE();
}
