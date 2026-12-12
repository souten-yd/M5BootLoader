// セーブの同期の純粋な部分（docs/savesync.md）。Arduino・ESP-IDF・NVS・HTTP に依らない（host 試験 test/test_savesync.cpp）。
//   - 束 CDSV の組み立て（Builder）と読み取り（Reader）・検査（validate）
//   - 判断の表（decide）: 手元・前回・ControlDeck の 3 つの印から「何もしない／PUT／PUT force／GET／記録だけ」を決める
//   - NVS ossave の値 "<rev>:<sha16>" の読み書き
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace savesync {

constexpr size_t kMaxBundle = 64 * 1024;   // 束の大きさの上限（NVS が小さいので十分）
constexpr size_t kMaxKey = 15;             // NVS の鍵の長さの上限
constexpr size_t kHeader = 8;              // "CDSV" ver reserved count(u16)

// ---------------------------------------------------------------- 束の形
enum Type : uint8_t { U8 = 1, I8, U16, I16, U32, I32, U64, I64, Str, Blob };
constexpr uint8_t kLastType = Blob;

// 数の型の幅（Str・Blob は 0＝可変）。不正な型は -1
inline int typeWidth(uint8_t t) {
  switch (t) {
    case U8: case I8: return 1;
    case U16: case I16: return 2;
    case U32: case I32: return 4;
    case U64: case I64: return 8;
    case Str: case Blob: return 0;
    default: return -1;
  }
}
inline bool validKey(const char *k, size_t n) {
  if (n == 0 || n > kMaxKey) return false;
  for (size_t i = 0; i < n; i++)
    if (k[i] == 0) return false;
  return true;
}

// 呼び出し側が持つ領域（PSRAM）へ直に組み立てる。値は add が返す場所へ書いてもらう（コピーを作らない）。
// 鍵は strcmp の昇順でしか足せない（同じ中身なら同じバイト列になる）。
class Builder {
 public:
  Builder(uint8_t *buf, size_t cap) : buf_(buf), cap_(cap < kMaxBundle ? cap : kMaxBundle) {
    if (cap_ >= kHeader) {
      memcpy(buf_, "CDSV", 4);
      buf_[4] = 1;
      buf_[5] = 0;
      buf_[6] = buf_[7] = 0;
      len_ = kHeader;
    } else {
      bad_ = true;
    }
  }
  // 値を書く場所を返す（vlen バイト）。型・鍵・順序・幅・大きさが不正なら nullptr
  uint8_t *add(uint8_t type, const char *key, uint32_t vlen) {
    if (bad_) return nullptr;
    size_t kl = strlen(key);
    int w = typeWidth(type);
    if (w < 0 || !validKey(key, kl) || (w && vlen != (uint32_t)w) || count_ == 0xffff) return fail();
    if (count_ && strcmp(key, last_) <= 0) return fail();
    size_t need = 2 + kl + 4 + (size_t)vlen;
    if (len_ + need > cap_) return fail();
    uint8_t *p = buf_ + len_;
    *p++ = type;
    *p++ = (uint8_t)kl;
    memcpy(p, key, kl);
    p += kl;
    p[0] = vlen & 0xff; p[1] = (vlen >> 8) & 0xff; p[2] = (vlen >> 16) & 0xff; p[3] = (vlen >> 24) & 0xff;
    p += 4;
    len_ += need;
    count_++;
    memcpy(last_, key, kl + 1);
    return p;
  }
  bool ok() const { return !bad_; }
  uint16_t count() const { return count_; }
  // 件数を書き込んで全体の大きさを返す。失敗していれば 0
  size_t finish() {
    if (bad_) return 0;
    buf_[6] = count_ & 0xff;
    buf_[7] = count_ >> 8;
    return len_;
  }

 private:
  uint8_t *fail() { bad_ = true; return nullptr; }
  uint8_t *buf_;
  size_t cap_;
  size_t len_ = 0;
  uint16_t count_ = 0;
  bool bad_ = false;
  char last_[kMaxKey + 1] = {0};
};

struct Item {
  uint8_t type = 0;
  char key[kMaxKey + 1] = {0};
  const uint8_t *val = nullptr;
  uint32_t vlen = 0;
};

// 束を 1 つずつ読む。始める前に validate で全体を確かめておくこと（next は境界だけ守る）
class Reader {
 public:
  Reader(const uint8_t *buf, size_t len) : buf_(buf), len_(len) {
    if (len >= kHeader && !memcmp(buf, "CDSV", 4)) { total_ = buf[6] | (buf[7] << 8); pos_ = kHeader; }
  }
  uint16_t count() const { return total_; }
  bool next(Item &it) {
    if (read_ >= total_ || pos_ + 2 > len_) return false;
    uint8_t type = buf_[pos_], kl = buf_[pos_ + 1];
    if (kl > kMaxKey || pos_ + 2 + kl + 4 > len_) return false;
    memcpy(it.key, buf_ + pos_ + 2, kl);
    it.key[kl] = 0;
    const uint8_t *q = buf_ + pos_ + 2 + kl;
    uint32_t vl = q[0] | (q[1] << 8) | (q[2] << 16) | ((uint32_t)q[3] << 24);
    if ((size_t)vl > len_ - (pos_ + 2 + kl + 4)) return false;
    it.type = type;
    it.val = q + 4;
    it.vlen = vl;
    pos_ += 2 + kl + 4 + vl;
    read_++;
    return true;
  }

 private:
  const uint8_t *buf_;
  size_t len_;
  size_t pos_ = kHeader;
  uint16_t total_ = 0, read_ = 0;
};

// 束が正しいか全部を確かめる。見出し・版・予約・件数・型と幅・鍵（1〜15 文字・昇順で重複なし）・長さがぴったり・上限。
inline bool validate(const uint8_t *buf, size_t len, uint16_t *countOut = nullptr) {
  if (!buf || len < kHeader || len > kMaxBundle || memcmp(buf, "CDSV", 4) || buf[4] != 1 || buf[5] != 0) return false;
  uint16_t count = buf[6] | (buf[7] << 8);
  size_t pos = kHeader;
  char last[kMaxKey + 1] = {0};
  for (uint16_t i = 0; i < count; i++) {
    if (pos + 2 > len) return false;
    uint8_t type = buf[pos], kl = buf[pos + 1];
    int w = typeWidth(type);
    if (w < 0 || kl == 0 || kl > kMaxKey || pos + 2 + kl + 4 > len) return false;
    char key[kMaxKey + 1];
    memcpy(key, buf + pos + 2, kl);
    key[kl] = 0;
    if (strlen(key) != kl) return false;   // 鍵の中の 0
    if (i && strcmp(key, last) <= 0) return false;
    memcpy(last, key, kl + 1);
    const uint8_t *q = buf + pos + 2 + kl;
    uint32_t vl = q[0] | (q[1] << 8) | (q[2] << 16) | ((uint32_t)q[3] << 24);
    if (w && vl != (uint32_t)w) return false;
    if ((size_t)vl > len - (pos + 2 + kl + 4)) return false;
    pos += 2 + kl + 4 + vl;
  }
  if (pos != len) return false;   // 後ろに余りがある
  if (countOut) *countOut = count;
  return true;
}

// ---- 便利な形（試験・PC 側向け。機器は Builder を直に使う）
struct Entry {
  uint8_t type = 0;
  std::string key;
  std::vector<uint8_t> val;
};
inline bool isExcluded(const std::vector<std::string> &ex, const std::string &k) {
  return std::find(ex.begin(), ex.end(), k) != ex.end();
}
// entries を鍵の順に並べ、exclude を除いて束にする。入れ物に収まらなければ false
inline bool build(std::vector<Entry> entries, const std::vector<std::string> &exclude, std::vector<uint8_t> &out) {
  std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) { return strcmp(a.key.c_str(), b.key.c_str()) < 0; });
  out.assign(kMaxBundle, 0);
  Builder b(out.data(), out.size());
  for (auto &e : entries) {
    if (isExcluded(exclude, e.key)) continue;
    uint8_t *p = b.add(e.type, e.key.c_str(), (uint32_t)e.val.size());
    if (!p) { out.clear(); return false; }
    if (!e.val.empty()) memcpy(p, e.val.data(), e.val.size());
  }
  size_t n = b.finish();
  if (!n) { out.clear(); return false; }
  out.resize(n);
  return true;
}
inline bool parse(const uint8_t *buf, size_t len, std::vector<Entry> &out) {
  out.clear();
  if (!validate(buf, len)) return false;
  Reader r(buf, len);
  Item it;
  while (r.next(it)) {
    Entry e;
    e.type = it.type;
    e.key = it.key;
    e.val.assign(it.val, it.val + it.vlen);
    out.push_back(std::move(e));
  }
  return true;
}

// ---------------------------------------------------------------- 前回の同期の記録（NVS ossave・鍵はアプリの id）
struct Prev {
  bool has = false;
  uint32_t rev = 0;
  std::string sha;   // 先頭 16 字（小文字の 16 進）
};
inline bool isHex16(const std::string &s) {
  if (s.size() != 16) return false;
  for (char c : s)
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
  return true;
}
inline std::string sha16Of(const std::string &hex) {   // 64 字などの 16 進から先頭 16 字（小文字）。不正なら空
  if (hex.size() < 16) return "";
  std::string s = hex.substr(0, 16);
  for (auto &c : s)
    if (c >= 'A' && c <= 'F') c = (char)(c - 'A' + 'a');
  return isHex16(s) ? s : "";
}
inline std::string formatPrev(uint32_t rev, const std::string &sha16) { return std::to_string(rev) + ":" + sha16; }
inline Prev parsePrev(const std::string &v) {
  Prev p;
  size_t c = v.find(':');
  if (c == std::string::npos || c == 0 || c > 10) return p;
  uint64_t r = 0;
  for (size_t i = 0; i < c; i++) {
    if (v[i] < '0' || v[i] > '9') return p;
    r = r * 10 + (uint64_t)(v[i] - '0');
  }
  if (r > 0xffffffffull) return p;
  std::string s = v.substr(c + 1);
  if (!isHex16(s)) return p;
  p.has = true;
  p.rev = (uint32_t)r;
  p.sha = s;
  return p;
}

// ---------------------------------------------------------------- 判断の表（docs/savesync.md 4 章）
struct Remote {
  bool exists = false;
  uint32_t rev = 0;
  std::string sha;   // 先頭 16 字
};
enum class Act : uint8_t {
  None,       // 何もしない
  Put,        // PUT base_rev=前回の rev（無ければ 0）。409 が返れば PutForce へ
  PutForce,   // PUT force=1（手元を最新にする。ControlDeck の前の版は履歴に残る）
  Get,        // GET して名前空間へ書き戻す
  Adopt,      // 中身は同じ。転送せず前回の記録だけ ControlDeck の rev・手元の sha にする
};
struct Decision {
  Act act = Act::None;
  bool conflict = false;   // 両方で変わっていた（台帳に「食い違い」を残す）
};

// 手元の鍵の数 keys は exclude を除いた数。localSha は今の束の sha の先頭 16 字
inline Decision decide(const std::string &localSha, int keys, const Prev &prev, const Remote &rem) {
  Decision d;
  // 空の束で ControlDeck の最新を上書きしない（NVS を消された機器が、持ち主のセーブを空にしてしまわない）
  if (keys <= 0) {
    d.act = rem.exists ? Act::Get : Act::None;
    return d;
  }
  if (!rem.exists) {   // ControlDeck に無い（初めて・または消えた）。手元の中身を最新にする
    d.act = prev.has ? Act::PutForce : Act::Put;
    return d;
  }
  if (!prev.has) {   // 初めて: 手元にも ControlDeck にも中身がある
    if (localSha == rem.sha) { d.act = Act::Adopt; return d; }
    d.act = Act::PutForce;
    d.conflict = true;
    return d;
  }
  bool localChanged = localSha != prev.sha;
  bool remoteChanged = rem.rev != prev.rev;
  if (!localChanged && !remoteChanged) { d.act = Act::None; return d; }
  if (localChanged && !remoteChanged) { d.act = Act::Put; return d; }
  if (!localChanged) { d.act = (localSha == rem.sha) ? Act::Adopt : Act::Get; return d; }
  if (localSha == rem.sha) { d.act = Act::Adopt; return d; }   // 両方で変わったが同じ中身になった
  d.act = Act::PutForce;
  d.conflict = true;
  return d;
}

}  // namespace savesync
