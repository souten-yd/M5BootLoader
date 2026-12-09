// 起動とアップデートの決まり（src/updplan.h）の試験。
// 目的: 「起動 1 つ・アップデート 1 つ・常に最新だけ」（利用者の決定 2026-12-09）。古い版で新しい版を上書きする道が、
//   どの組み合わせにも無いこと。古い物だけが新しくなること。根拠は実機の事故（CoreS3: 区画の 0.4.2 を SD の古い 0.4.0 が上書きした）。
#include "../src/updplan.h"
#include "check.h"
#include <vector>

using namespace updplan;
using sdcat::cmpVer;

static std::string A(64, 'a'), B(64, 'b');
static Input mk(const char *part, const char *sd, const char *cat, bool card = true, bool sameSha = true) {
  Input i;
  i.cardPresent = card;
  if (part) { i.hasPart = true; i.partVer = part; i.partSha = A; }
  if (sd) { i.hasSd = card; i.sdVer = sd; i.sdSha = (sameSha && part && std::string(part) == sd) ? A : B; }   // 版が違えば像も違う（sha も違う）
  if (cat) { i.hasCat = true; i.catVer = cat; }
  return i;
}

int main() {
  SECTION("起動の道");
  CHECK(bootWay(mk("0.4.2", "0.4.0", nullptr)) == Boot::Partition);      // SD が古い: 区画のまま（SD は書かない）
  CHECK(bootWay(mk("0.4.0", "0.4.2", nullptr)) == Boot::FromSd);         // SD が新しい
  CHECK(bootWay(mk("0.4.0", "0.4.0", nullptr, true, false)) == Boot::FromSd);   // 同じ版で sha 違い（作り直し）
  CHECK(bootWay(mk("0.4.0", "0.4.0", nullptr)) == Boot::Partition);      // 同じ
  CHECK(bootWay(mk(nullptr, "0.4.0", nullptr)) == Boot::FromSd);         // SD だけ
  CHECK(bootWay(mk("0.4.0", nullptr, "0.5.0")) == Boot::Partition);      // 目録だけ新しい: 通信しないので区画
  CHECK(bootWay(mk("0.4.0", nullptr, nullptr, false)) == Boot::Partition);   // SD 無し
  CHECK(bootWay(mk(nullptr, nullptr, "0.5.0")) == Boot::None);

  SECTION("アップデート: 場合ごと");
  Plan p;
  p = updatePlan(mk("0.4.0", "0.4.0", "0.4.2"));   // 目録が新しい
  CHECK(p.part == PartSrc::Catalog && p.writeSd);
  p = updatePlan(mk("0.4.2", "0.4.0", "0.4.2"));   // 区画が新しい（目録と同じ）: SD だけ書き直す
  CHECK(p.part == PartSrc::None && p.writeSd);
  p = updatePlan(mk("0.4.0", "0.4.2", "0.4.0"));   // SD が新しい: 区画へ写す。SD は書かない
  CHECK(p.part == PartSrc::Sd && !p.writeSd);
  p = updatePlan(mk("0.4.0", "0.4.0", "0.4.0", true, false));   // 同じ版で sha 違い: SD から区画へ
  CHECK(p.part == PartSrc::Sd && !p.writeSd);
  p = updatePlan(mk("0.4.2", nullptr, nullptr, false));   // SD 無し・目録未取得・最新
  CHECK(!p.any());
  p = updatePlan(mk("0.4.0", "0.4.0", nullptr, false));   // カードが無い（写しは見えない）・目録未取得
  CHECK(!p.any());
  p = updatePlan(mk("0.4.2", "0.4.0", nullptr));          // 目録未取得: 区画と SD だけで決める
  CHECK(p.part == PartSrc::None && p.writeSd);
  p = updatePlan(mk(nullptr, "0.4.2", nullptr));          // SD だけにある
  CHECK(p.part == PartSrc::Sd && !p.writeSd);
  p = updatePlan(mk(nullptr, "0.4.2", "0.4.2"));          // SD だけ・目録も同じ: 通信せず SD から
  CHECK(p.part == PartSrc::Sd && !p.writeSd);
  p = updatePlan(mk(nullptr, "0.4.0", "0.4.2"));          // 目録が新しい: 目録から入れ、SD も新しく
  CHECK(p.part == PartSrc::Catalog && p.writeSd);
  p = updatePlan(mk(nullptr, nullptr, "0.4.2"));          // 目録だけ（カード有り）: 入れて SD にも写す
  CHECK(p.part == PartSrc::Catalog && p.writeSd);
  p = updatePlan(mk(nullptr, nullptr, "0.4.2", false));   // カード無し: SD は書かない
  CHECK(p.part == PartSrc::Catalog && !p.writeSd);
  p = updatePlan(mk("0.4.2", "0.4.2", "0.4.0"));          // 目録の方が古い
  CHECK(!p.any());
  p = updatePlan(mk("0.4.0", "0.4.2", "0.5.0"));          // 目録が一番新しい・SD も区画も古い
  CHECK(p.part == PartSrc::Catalog && p.writeSd);
  p = updatePlan(mk("0.4.2", "0.5.0", "0.4.2"));          // SD が一番新しい
  CHECK(p.part == PartSrc::Sd && !p.writeSd);
  p = updatePlan(mk("0.4.2", nullptr, nullptr));          // カード有りで SD に写しが無い: 写しを作る
  CHECK(p.part == PartSrc::None && p.writeSd);

  SECTION("全組み合わせ: 古い版へ戻す結果が出ない");
  const char *vers[] = {nullptr, "0.4.0", "0.4.2", "0.5.0"};
  int n = 0;
  for (const char *pv : vers) for (const char *sv : vers) for (const char *cv : vers)
    for (int card = 0; card < 2; card++) for (int same = 0; same < 2; same++) {
      Input in = mk(pv, sv, cv, card, same);
      n++;
      // 最新（使えるもの全部のうち最大）
      std::string L;
      auto upd = [&](bool has, const std::string &v) { if (has && (L.empty() || cmpVer(v, L) > 0)) L = v; };
      upd(in.hasPart, in.partVer); upd(in.hasSd, in.sdVer); upd(in.hasCat, in.catVer);
      // 起動: 区画か SD、どちらも手元の最新（区画と SD の大きい方）。区画より古い SD では上書きしない
      Boot b = bootWay(in);
      if (b == Boot::FromSd) CHECK(!in.hasPart || cmpVer(in.sdVer, in.partVer) >= 0);
      if (b == Boot::Partition) CHECK(!in.hasSd || cmpVer(in.partVer, in.sdVer) >= 0);
      if (!in.hasPart && !in.hasSd) CHECK(b == Boot::None);
      // アップデート
      Plan pl = updatePlan(in);
      std::string finalPart = in.hasPart ? in.partVer : "";
      if (pl.part == PartSrc::Catalog) {
        CHECK(in.hasCat && (!in.hasPart || cmpVer(in.catVer, in.partVer) > 0) && (!in.hasSd || cmpVer(in.catVer, in.sdVer) > 0));
        finalPart = in.catVer;
      }
      if (pl.part == PartSrc::Sd) {
        CHECK(in.hasSd && (!in.hasPart || cmpVer(in.sdVer, in.partVer) >= 0));   // 古い SD で区画を書かない
        finalPart = in.sdVer;
      }
      if (pl.writeSd) {
        CHECK(in.cardPresent && pl.part != PartSrc::Sd);
        CHECK(!finalPart.empty() && (!in.hasSd || cmpVer(in.sdVer, finalPart) < 0));   // 新しい SD の写しを古い像で書かない
      }
      // 手元で使えるものの最新が、更新後に区画へ入る（目録を含む）。更新の後の区画は、更新前のどの区画・SD より古くならない
      if (in.hasPart && pl.part != PartSrc::None) CHECK(cmpVer(finalPart, in.partVer) >= 0);
      if (pl.part != PartSrc::None || pl.writeSd) {
        Input after = in;
        after.hasPart = true; after.partVer = finalPart; after.partSha = A;
        if (pl.part == PartSrc::Sd) { after.sdSha = A; }
        if (pl.writeSd) { after.hasSd = in.cardPresent; after.sdVer = finalPart; after.sdSha = A; }
        else if (pl.part == PartSrc::Catalog) { /* SD が目録以上のとき書かない決まりは writeSd の検査で済む */ }
        Plan p2 = updatePlan(after);
        CHECK(!p2.writeSd || (in.hasSd && cmpVer(in.sdVer, finalPart) > 0));
        CHECK(p2.part != PartSrc::Catalog || (in.hasCat && pl.part == PartSrc::None));
      }
    }
  CHECK(n == 4 * 4 * 4 * 4);

  DONE();
}
