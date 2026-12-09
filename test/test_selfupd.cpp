// 目的: ランチャーの自己更新（src/selfupd.h）が、どの段で電源が切れても USB なしで戻れること・別の像を拒むことを確かめる。
// 根拠: docs/design.md 19 章。機器の状態（factory・写しの面・区画表・otadata・NVS の記録・bootloader）を模して、
//   main.cpp の selfUpdate* と同じ順の操作を 1 つずつ進め、k 番目の操作の後で電源を切る（k を全部試す）。
//   bootloader は 2 種（ロールバックあり = pioarduino 55.03 の既定・なし = 古い bootloader）を両方試す。
// 合格の条件: 一度も「起動できる像が無い」「書きかけの factory を起動」にならず、最後は factory が新しい版・記録なし・写しは片づいている。
#include <functional>
#include <string>
#include <vector>
#include "check.h"
#include "../src/selfupd.h"
#include "../src/instplan.h"
using namespace selfupd;

// ---------------------------------------------------------------- 機器の模型
enum class Img { None, Partial, Old, New };
struct Dev {
  bool rollbackBoot = true;   // bootloader がロールバックに対応する
  Img factory = Img::Old;
  Img staging = Img::None;
  bool inTable = false;
  bool otaStaging = false;     // otadata が写しを指す（false = 消えている = factory）
  enum { Valid, New_, Pending } otaState = Valid;
  std::string rec;             // NVS の "su"
  bool newCrashes = false;     // 新しい版が起動の途中で落ちる（setup に入った後）
  bool lowPower = false;
  // 計数
  int ops = 0, cutAt = -1;     // cutAt 番目の操作の後で電源が切れる
  bool bricked = false;
  std::string result;          // Finish の結果
  int boots = 0;
};
struct PowerCut {};
static void op(Dev &d) {
  d.ops++;
  if (d.cutAt >= 0 && d.ops == d.cutAt) throw PowerCut{};
}
struct Reboot {};

static Rec load(const Dev &d) { Rec r; if (!decode(d.rec, r)) r = Rec(); return r; }
static void save(Dev &d, const Rec &r) { d.rec = r.ph == Phase::Idle ? "" : encode(r); op(d); }

static const std::string kSha(64, 'a');

// 利用者が「ランチャーの更新」を選んだ（factory で動く）。main.cpp の selfUpdateRun と同じ順
static void userStart(Dev &d, bool tmp = true) {
  Rec r;
  r.ph = Phase::Staged; r.off = 0x600000; r.size = 0x280000; r.part = 0x280000; r.tmp = tmp; r.sha = kSha; r.ver = "0.4.1"; r.from = "0.4.0";
  if (!tmp) d.inTable = true;   // もとからある空の面を借りる
  save(d, r);                   // 1. 記録（先に書く）
  d.staging = Img::Partial; op(d);   // 2. 消して書き始める
  d.staging = Img::New; op(d);       // 3. 書き終わり・照合
  if (tmp) { d.inTable = true; d.otaStaging = false; op(d); }   // 4. 区画表に載せる（applyTable は otadata も消す）
  throw Reboot{};
}

// 起動。bootloader → ランチャー（setup の selfUpdateOnBoot）
static void bootOnce(Dev &d) {
  d.boots++;
  bool runStaging = false;
  if (d.otaStaging && d.inTable && d.staging == Img::New) {
    if (d.rollbackBoot && d.otaState == Dev::Pending) { d.otaStaging = false; d.otaState = Dev::Valid; }   // 確かめられないまま再起動 → 戻す
    else { if (d.rollbackBoot && d.otaState == Dev::New_) d.otaState = Dev::Pending; runStaging = true; }
  }
  if (!runStaging) {
    if (d.factory == Img::Partial || d.factory == Img::None) {
      // 書きかけの factory は bootloader の検査で落ち、ほかの ota（アプリかもしれない）を探す。ランチャーへは戻れない = 失敗とする
      d.bricked = true;
      return;
    }
  }
  Rec r = load(d);
  Facts f;
  f.running = runStaging ? Running::Staging : Running::Factory;
  f.inTable = d.inTable;
  f.stagingOk = d.inTable && d.staging == Img::New;
  f.factoryNew = d.factory == Img::New;
  f.powerOk = !d.lowPower;
  if (runStaging) {   // setup の最初（画面の前）
    Step e = early(r, f.running);
    if (e.next.ph != r.ph || e.next.boots != r.boots) save(d, e.next);
    if (e.act == Act::BootFactory) { d.otaStaging = false; op(d); throw Reboot{}; }
    r = e.next;
    if (d.newCrashes) throw Reboot{};   // 新しい版が画面の初期化などで落ちた
  }
  Step s = decide(r, f);
  if (s.act == Act::None) return;
  if (s.act == Act::Forget || s.act == Act::Finish) {
    if (s.act == Act::Finish && d.inTable && !r.tmp) { d.staging = Img::None; op(d); }   // 借りた面を無効に
    d.result = s.act == Act::Finish ? (s.ok ? "ok" : "fail") : "forget";
    Rec idle; save(d, idle);
    return;
  }
  save(d, s.next);
  switch (s.act) {
    case Act::SwitchToStaging: d.otaStaging = true; d.otaState = Dev::New_; op(d); throw Reboot{};
    case Act::Cleanup: d.staging = Img::None; op(d); d.inTable = false; d.otaStaging = false; op(d); throw Reboot{};
    case Act::WaitPower: d.lowPower = false; throw Reboot{};   // 模型: 充電されて再判断（実機は待ってから決め直す）
    case Act::CopyToFactory: {
      d.otaState = Dev::Valid; op(d);         // bootloader へ「起動できた」
      d.factory = Img::Partial; op(d);        // 消す
      op(d);                                  // 半分
      d.factory = Img::New; op(d);            // 書き終わり・読み戻しの照合
      Rec c = s.next; c.ph = Phase::Clean; save(d, c);
      d.otaStaging = false; op(d);            // otadata を消す
      throw Reboot{};
    }
    case Act::BootFactory: d.otaStaging = false; op(d); throw Reboot{};
    default: return;
  }
}

// 最後まで回す。true = 落ち着いた（記録なし）
static bool run(Dev &d, bool start, bool tmp = true) {
  try { if (start) userStart(d, tmp); } catch (PowerCut &) {} catch (Reboot &) {}
  for (int i = 0; i < 60; i++) {
    try { bootOnce(d); } catch (PowerCut &) { continue; } catch (Reboot &) { continue; }
    if (d.bricked) return false;
    if (d.rec.empty()) return true;
  }
  return false;
}

static int countOps(bool rollback, bool tmp) {
  Dev d; d.rollbackBoot = rollback;
  run(d, true, tmp);
  return d.ops;
}

int main() {
  SECTION("記録の読み書き");
  {
    Rec r; r.ph = Phase::Copy; r.off = 0x6e0000; r.size = 2555904; r.part = 0x280000; r.tmp = true; r.tries = 2; r.boots = 1; r.sha = kSha; r.ver = "0.4.1"; r.from = "0.4.0";
    Rec b;
    CHECK(decode(encode(r), b));
    CHECK(b.ph == Phase::Copy && b.off == 0x6e0000 && b.size == 2555904 && b.part == 0x280000 && b.tmp && b.tries == 2 && b.boots == 1);
    CHECK(b.sha == kSha && b.ver == "0.4.1" && b.from == "0.4.0" && !b.fail);
    std::string e = encode(r);
    CHECK(!decode("", b));
    CHECK(!decode(e.substr(0, e.size() - 10), b));                // 途中で切れた記録
    CHECK(!decode("2" + e.substr(1), b));                         // 版の違う記録
    std::string badSha = e; badSha.replace(badSha.find(kSha), 1, "Z");
    CHECK(!decode(badSha, b));
    Rec small = r; small.part = r.size - 1;
    CHECK(!decode(encode(small), b));                              // 面が像より小さい
    CHECK(b.ph == Phase::Idle);                                    // 読めなければ Idle（factory を触らない）
  }

  SECTION("判断: 代表の場面");
  {
    Rec r; r.ph = Phase::Staged; r.tmp = true; r.sha = kSha; r.ver = "0.4.1"; r.size = 1; r.part = 1;
    Facts f; f.running = Running::Factory; f.powerOk = true;
    CHECK(decide(r, f).act == Act::Forget);                        // 表に載る前に切れた
    f.inTable = true; f.stagingOk = true;
    Step s = decide(r, f);
    CHECK(s.act == Act::SwitchToStaging && s.next.ph == Phase::Trial && s.next.tries == 1);
    f.stagingOk = false;
    s = decide(r, f);
    CHECK(s.act == Act::Cleanup && s.next.ph == Phase::Abort && s.next.fail);   // 写しが壊れている: 片づけて中止
    f.stagingOk = true; f.powerOk = false;
    CHECK(decide(r, f).act == Act::Cleanup);                       // factory で電池が足りない: 中止（factory は無傷）
    r.ph = Phase::Trial; r.tries = kMaxTries; f.powerOk = true;
    CHECK(decide(r, f).next.ph == Phase::Abort);                   // 何度も戻ってきた: 中止
    // 写しで動く
    r.ph = Phase::Trial; r.tries = 1; r.boots = 0;
    f.running = Running::Staging;
    s = decide(r, f);
    CHECK(s.act == Act::CopyToFactory && s.next.ph == Phase::Copy);
    s = early(r, Running::Staging);
    CHECK(s.act == Act::None && s.next.boots == 1);
    r.boots = kMaxBoots;
    s = early(r, Running::Staging);
    CHECK(s.act == Act::BootFactory && s.next.ph == Phase::Abort);  // Trial の間に落ち続けた: factory へ戻す
    CHECK(early(r, Running::Factory).act == Act::None);
    r.ph = Phase::Copy; r.boots = 200;
    CHECK(early(r, Running::Staging).act == Act::None);            // Copy は中止しない（factory が書きかけかもしれない）
    CHECK(decide(r, f).act == Act::CopyToFactory);
    f.powerOk = false;
    CHECK(decide(r, f).act == Act::WaitPower);
    r.ph = Phase::Clean; f.powerOk = true;
    CHECK(decide(r, f).act == Act::BootFactory);
    CHECK(early(r, Running::Staging).act == Act::BootFactory);
    f.running = Running::Other;
    CHECK(decide(r, f).act == Act::None);
    Rec idle;
    f.running = Running::Factory;
    CHECK(decide(idle, f).act == Act::None);
  }

  for (int rb = 0; rb < 2; rb++)
    for (int tmp = 1; tmp >= 0; tmp--) {
      char title[200];
      snprintf(title, sizeof(title), "電源断の全段（bootloader のロールバック %s・写しは%s）", rb ? "あり" : "なし", tmp ? "足した区画" : "空の面を借りる");
      SECTION(title);
      Dev base; base.rollbackBoot = rb;
      CHECK(run(base, true, tmp));
      CHECK(base.factory == Img::New && base.result == "ok" && base.staging == Img::None);
      CHECK(tmp ? !base.inTable : base.inTable);
      int total = countOps(rb, tmp);
      CHECK(total >= 10);
      int good = 0;
      for (int k = 1; k <= total; k++) {
        Dev d; d.rollbackBoot = rb; d.cutAt = k;
        bool settled = run(d, true, tmp);
        // 表に載る前に切れた写しは、空きに残るだけ（区画ではないので害が無い）
        bool ok = settled && !d.bricked && d.rec.empty() && (d.staging == Img::None || !d.inTable) && (tmp ? !d.inTable : true) &&
                  (d.factory == Img::New || (d.factory == Img::Old && (d.result == "forget" || d.result == "fail")));
        if (!ok) printf("  切断 %d/%d: settled=%d bricked=%d factory=%d staging=%d inTable=%d result=%s\n", k, total, settled, d.bricked, (int)d.factory, (int)d.staging, d.inTable, d.result.c_str());
        CHECK(ok);
        good += ok;
      }
      printf("  %d 通りの切断のうち %d 通りで戻った\n", total, good);
      // 2 回続けて切れる（同じ段で 2 回）
      for (int k = 1; k <= total; k++)
        for (int k2 = 1; k2 <= 6; k2++) {
          Dev d; d.rollbackBoot = rb; d.cutAt = k;
          try { userStart(d, tmp); } catch (...) {}
          bool settled = false;
          int cuts = 0;
          for (int i = 0; i < 60 && !settled; i++) {
            try { bootOnce(d); } catch (PowerCut &) { d.cutAt = ++cuts == 1 ? d.ops + k2 : -1; continue; } catch (Reboot &) { continue; }
            if (d.bricked) break;
            settled = d.rec.empty();
          }
          CHECK(settled && !d.bricked && d.factory != Img::Partial);
        }
    }

  SECTION("新しい版が起動の途中で落ちる（setup に入った後）");
  for (int rb = 0; rb < 2; rb++) {
    Dev d; d.rollbackBoot = rb; d.newCrashes = true;
    CHECK(run(d, true));
    CHECK(!d.bricked && d.factory == Img::Old && d.result == "fail" && d.staging == Img::None && !d.inTable);
  }

  SECTION("Copy の途中で電池が足りない: 待ってから続ける");
  {
    Dev d; d.cutAt = -1;
    try { userStart(d); } catch (...) {}
    // 写しで Copy まで進めて、factory を書きかけで切る
    d.cutAt = d.ops + 6;   // Switch → 起動 → Copy の記録・valid・消す・半分
    for (int i = 0; i < 4; i++) { try { bootOnce(d); } catch (PowerCut &) { break; } catch (Reboot &) {} }
    d.cutAt = -1;
    d.lowPower = true;
    bool settled = false;
    for (int i = 0; i < 20 && !settled; i++) { try { bootOnce(d); } catch (...) {} settled = d.rec.empty() && !d.bricked; }
    CHECK(settled && d.factory == Img::New);
  }

  SECTION("照合: 目録の項目");
  {
    Offer o; o.version = "0.4.1"; o.sha256 = kSha; o.size = 0x280000;
    CHECK(checkOffer(o, "stopwatch", "0.4.0", 0x2C0000) == Reject::Ok);
    CHECK(checkOffer(o, "stopwatch", "0.4.1", 0x2C0000) == Reject::NotNewer);
    CHECK(checkOffer(o, "stopwatch", "0.4.1", 0x2C0000, true) == Reject::Ok);
    CHECK(checkOffer(o, "stopwatch", "0.10.0", 0x2C0000) == Reject::NotNewer);
    Offer big = o; big.size = 0x2C0001;
    CHECK(checkOffer(big, "stopwatch", "0.4.0", 0x2C0000) == Reject::TooLarge);   // factory に入らない
    Offer small = o; small.size = 1000;
    CHECK(checkOffer(small, "stopwatch", "0.4.0", 0x2C0000) == Reject::TooSmall);
    Offer badSha = o; badSha.sha256 = "abc";
    CHECK(checkOffer(badSha, "stopwatch", "0.4.0", 0x2C0000) == Reject::BadOffer);
    Offer other = o; other.board = "cores3";
    CHECK(checkOffer(other, "stopwatch", "0.4.0", 0x2C0000) == Reject::WrongBoard);
    other.board = "stopwatch";
    CHECK(checkOffer(other, "stopwatch", "0.4.0", 0x2C0000) == Reject::Ok);
  }

  SECTION("照合: 取り寄せた像");
  {
    Offer o; o.version = "0.4.1"; o.sha256 = kSha; o.size = 0x280000;
    ImageInfo im; im.sha = kSha; im.size = 0x280000; im.imgLen = 0x27F000; im.chip = kChipEsp32S3; im.hashAppended = true; im.markFound = true;
    im.mark.board = "stopwatch"; im.mark.ver = "0.4.1";
    CHECK(checkImage(o, im, "stopwatch") == Reject::Ok);
    CHECK(checkImage(o, im, "cores3") == Reject::WrongBoard);                    // 別の機種のランチャー
    ImageInfo x = im; x.sha = std::string(64, 'b');
    CHECK(checkImage(o, x, "stopwatch") == Reject::ShaMismatch);
    x = im; x.size = 0x270000;
    CHECK(checkImage(o, x, "stopwatch") == Reject::BadOffer);                    // 大きさ違い
    x = im; x.imgLen = 0x290000;
    CHECK(checkImage(o, x, "stopwatch") == Reject::NotImage);                    // 像の長さが大きさを超える
    x = im; x.imgLen = 0;
    CHECK(checkImage(o, x, "stopwatch") == Reject::NotImage);
    x = im; x.hashAppended = false;
    CHECK(checkImage(o, x, "stopwatch") == Reject::NoHash);
    x = im; x.chip = 0x0005;
    CHECK(checkImage(o, x, "stopwatch") == Reject::WrongChip);
    x = im; x.markFound = false;
    CHECK(checkImage(o, x, "stopwatch") == Reject::NoMark);                      // アプリの像
    x = im; x.mark.ver = "0.4.2";
    CHECK(checkImage(o, x, "stopwatch") == Reject::WrongVersion);
  }

  SECTION("見出しと印を像から読む");
  {
    uint8_t h[24] = {0xE9, 4};
    h[12] = 0x09; h[23] = 1;
    uint16_t chip; bool ha;
    CHECK(readHeader(h, chip, ha) && chip == 0x0009 && ha);
    h[0] = 0;
    CHECK(!readHeader(h, chip, ha));
    for (uint32_t at : {100u, 4096u - 10u, 4096u - 30u, 4096u * 3 - 18u, 4096u * 5 - 40u}) {   // 4KB の境目をまたぐ位置を含む
      std::vector<uint8_t> img(4096 * 5, 0x5A);
      std::string m = std::string(kMarkPrefix) + "cores3|0.4.1|";
      memcpy(img.data() + at, m.data(), m.size());
      auto rd = [&](uint32_t o, uint8_t *b, size_t n) { if (o + n > img.size()) return false; memcpy(b, img.data() + o, n); return true; };
      Mark mk;
      bool found = findMark(rd, (uint32_t)img.size(), mk);
      if (!found) printf("  印が見つからない: at=%u\n", at);
      CHECK(found && mk.board == "cores3" && mk.ver == "0.4.1");
    }
    std::vector<uint8_t> none(10000, 0);
    auto rd0 = [&](uint32_t o, uint8_t *b, size_t n) { memcpy(b, none.data() + o, n); return true; };
    Mark mk;
    CHECK(!findMark(rd0, (uint32_t)none.size(), mk));
    CHECK(!parseMark("Stop|0.4|", 9, mk));     // 大文字は機種名に使わない
    CHECK(!parseMark("stopwatch|", 10, mk));
    CHECK(parseMark("stopwatch|0.4.1|xyz", 19, mk) && mk.board == "stopwatch" && mk.ver == "0.4.1");
  }

  SECTION("写しの場所: 空きが無く、SD に元があるアプリを LRU で外して置く（CoreS3 の実機の配置に近い形）");
  {
    // CoreS3: アプリの領域 0x2D0000〜0xFF0000。すき間は 2MB と 1.7MB（合計 3.7MB）で、2.5MB の写し（余裕込み 3.2MB）は入らない
    ptable::Layout l;
    l.area = {0x2D0000, 0xFF0000};
    auto ent = [](uint8_t type, uint8_t sub, uint32_t off, uint32_t size) { ptable::Entry e; e.type = type; e.subtype = sub; e.offset = off; e.size = size; return e; };
    l.fixed = {ent(1, 0x02, 0x9000, 0x5000), ent(1, 0x00, 0xe000, 0x2000), ent(0, 0x00, 0x10000, 0x2C0000), ent(1, 0x03, 0xFF0000, 0x10000)};
    l.apps = {ent(0, 0x10, 0x2D0000, 0x300000), ent(0, 0x11, 0x7D0000, 0x300000), ent(0, 0x12, 0xAD0000, 0x280000), ent(0, 0x13, 0xF00000, 0xF0000)};
    const uint32_t img = 3100000;   // 余裕込み 0x3D0000。合計 0x3B0000 を越えるので詰め直しでは入らない（LRU）。実際の 2515088 は下で別に試す
    CHECK(ptable::largestFree(l) == 0x200000);
    //            off       valid  sameId used backed
    std::vector<instplan::Slot> sl = {{0x2D0000, true, false, 5, true},    // 新しめ・SD にある
                                      {0x7D0000, true, false, 0, false},   // 一番古いが SD に無い（コンパニオンなど）: 外さない
                                      {0xAD0000, true, false, 1, true},    // SD にあり一番古い: 外す
                                      {0xF00000, true, false, 9, true}};
    instplan::Decision d = instplan::decide(l, sl, -1, img, true);
    CHECK(d.plan.kind == ptable::Kind::NewPart);
    CHECK(d.victims.size() == 1 && d.victims[0] == 0xAD0000);
    CHECK(d.plan.off == 0xAD0000 && d.plan.size >= img);
    std::string why;
    CHECK(instplan::safe(l, d, why));
    CHECK(!instplan::has(d.victims, 0x7D0000) && !instplan::has(d.victims, 0x2D0000));
    // 表に載せた後の写しの面で、判断が切り替えへ進む（記録の面の大きさ ≥ 像）
    Rec r; r.ph = Phase::Staged; r.off = d.plan.off; r.size = img; r.part = d.plan.size; r.tmp = true; r.sha = kSha; r.ver = "0.4.2";
    Rec back;
    CHECK(decode(encode(r), back));
    Facts f; f.running = Running::Factory; f.inTable = true; f.stagingOk = true; f.powerOk = true;
    CHECK(decide(back, f).act == Act::SwitchToStaging);
    // SD の無い機種（LRU を使わない）: 入らない。何も書かない。「次のどれかを削除すると入ります」の候補がある
    instplan::Decision n = instplan::decide(l, sl, -1, img, false);
    CHECK(n.plan.kind == ptable::Kind::Failed && n.writes().empty() && !n.plan.hints.empty());
    CHECK(n.plan.freeTotal == 0x200000 + 0x1B0000 && n.plan.freeLargest == 0x200000 && n.plan.need >= img);
    // SD に元があるアプリが無い: LRU でも入らない
    std::vector<instplan::Slot> nb = sl;
    for (auto &x : nb) x.backed = false;
    CHECK(instplan::decide(l, nb, -1, img, true).plan.kind == ptable::Kind::Failed);
    // 実際の CoreS3 の firmware.bin（2515088・余裕込み 0x300000）は、合計が足りる細切れなので、アプリを外さず詰め直す
    {
      instplan::Decision c = instplan::decide(l, sl, -1, 2515088, true);
      CHECK(c.plan.kind == ptable::Kind::NewPart && c.victims.empty() && !c.moves.empty());
      CHECK(instplan::safe(l, c, why));
    }
    // 中身の無い面は、LRU より先に空きとして数える（アプリを外さない）
    std::vector<instplan::Slot> em = sl;
    em[2].valid = false;
    instplan::Decision e = instplan::decide(l, em, -1, img, true);
    CHECK(e.plan.kind == ptable::Kind::NewPart && e.victims.empty() && e.reclaimed.size() == 1 && e.plan.off == 0xAD0000);
    CHECK(instplan::safe(l, e, why));
  }

  SECTION("止める段の名前");
  CHECK(parseStop("half") == Stop::Half && parseStop("download") == Stop::Download && parseStop("x") == Stop::None);
  CHECK(std::string(stopName(Stop::Copied)) == "copied");
  DONE();
}
