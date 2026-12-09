// 「起動」と「アップデート」の決まり（純粋な関数。host の単体試験: test/test_updplan.cpp）。
// 利用者の決定（2026-12-09）: CoreS3 の詳細は「起動 1 つ・アップデート 1 つ・常に最新だけ」。古い版へ戻す道は作らない。
//   起動   = 手元にある最新（区画と SD の写しのうち新しい方）で起動する。通信しない。SD の写しが古くても起動では SD を書かない。
//   更新   = 最新の版 L（目録・区画・SD のうち最も新しい）より古い物だけを新しくする。区画 → SD の写しの順。
// 版の比べ方は sdcat::cmpVer。同じ版で sha256 が違うときは SD の方を新しいとみなす（作り直し。sdcat::needsUpdate の決まり）。
#pragma once
#include <string>
#include "sdcat.h"

namespace updplan {

struct Input {
  bool hasPart = false;              // 区画（フラッシュ）にそのアプリの像がある
  std::string partVer, partSha;      // その版・入れたときの sha256（台帳。無ければ空）
  bool hasSd = false;                // SD に写しがある（カードが無ければ false）
  std::string sdVer, sdSha;
  bool cardPresent = false;          // SD カードが入っている（CoreS3 だけ。写しを書けるか）
  bool hasCat = false;               // 使える目録の版がある（読めていて・ランチャーの版が足りていて・Wi-Fi の設定がある）
  std::string catVer;
};

// SD の写しが区画より新しいか（入れ替えが要る）
inline bool sdNewer(const Input &in) {
  return in.hasPart && in.hasSd && sdcat::needsUpdate(true, in.partSha, in.partVer, in.sdSha, in.sdVer);
}

enum class Boot { None, Partition, FromSd };
// 起動の道。SD の方が新しい（または区画が無く SD だけにある）ときだけ SD から区画へ写して起動する。それ以外は区画をそのまま起動
inline Boot bootWay(const Input &in) {
  if (in.hasSd && (!in.hasPart || sdNewer(in))) return Boot::FromSd;
  if (in.hasPart) return Boot::Partition;
  return Boot::None;
}

enum class PartSrc { None, Catalog, Sd };
struct Plan {
  PartSrc part = PartSrc::None;   // 区画を新しくするなら、その元（目録から入れる／SD から写す。写しても起動はしない）
  bool writeSd = false;           // SD の写しを区画の像で書き直す（part の後）
  bool any() const { return part != PartSrc::None || writeSd; }
};

inline Plan updatePlan(const Input &in) {
  Plan p;
  // (a) 区画: 目録が区画より新しく、SD の写しより厳密に新しいときだけ目録から。SD が同じ版以上なら手元の SD から写す（通信しない）
  if (in.hasCat && (!in.hasPart || sdcat::cmpVer(in.catVer, in.partVer) > 0) && (!in.hasSd || sdcat::cmpVer(in.catVer, in.sdVer) > 0)) p.part = PartSrc::Catalog;
  else if (in.hasSd && (!in.hasPart || sdNewer(in))) p.part = PartSrc::Sd;
  // (b) SD の写し: 区画が（更新の後）持つ版より古い・無いとき。SD が元のときは書かない
  bool partAfter = in.hasPart || p.part != PartSrc::None;
  if (in.cardPresent && partAfter && p.part != PartSrc::Sd) {
    const std::string &ver = p.part == PartSrc::Catalog ? in.catVer : in.partVer;
    if (!in.hasSd || sdcat::cmpVer(in.sdVer, ver) < 0) p.writeSd = true;
  }
  return p;
}

}  // namespace updplan
