#pragma once
// Fixed-size state machine shared by firmware and its host fixtures. No I/O here.
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string_view>

namespace fleet {
using Mac = std::array<uint8_t, 6>;
using Id = std::array<uint8_t, 16>;
using Secret = std::array<uint8_t, 32>;
using View = std::string_view;

template <typename T> bool nonzero(const T &bytes) {
    for (auto b : bytes) if (b) return true;
    return false;
}

template <typename T> bool exact_hex(View text, T &out) {
    if (text.size() != out.size()*2) return false;
    auto dig=[](uint8_t c) -> int { return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : -1; };
    for (size_t i=0; i<out.size(); ++i) {
        int high=dig(text[2*i]), low=dig(text[2*i+1]);
        if (high<0 || low<0) return false;
        out[i]=static_cast<uint8_t>(high*16+low);
    }
    return true;
}

inline bool generation(View text, uint32_t &n) {
    if (text.empty() || text.size()>10 || text.front()<'1' || text.front()>'9') return false;
    uint64_t value=0;
    for (auto c : text) {
        if (c<'0' || c>'9') return false;
        value=value*10+static_cast<uint64_t>(c-'0');
        if (value>std::numeric_limits<uint32_t>::max()) return false;
    }
    n=static_cast<uint32_t>(value);
    return true;
}

struct Pair {
    uint32_t gen{};
    Id id{};
    Mac peer{};
    Secret key{};
};

inline bool valid(const Pair &p, const Mac &local) {
    return p.gen && nonzero(p.id) && nonzero(p.peer) && p.peer != local && nonzero(p.key);
}
inline bool empty(const Pair &p) {
    return !p.gen && !nonzero(p.id) && !nonzero(p.peer) && !nonzero(p.key);
}
inline bool matches(const Pair &p, uint32_t gen, const Id &id) { return p.gen && p.gen==gen && p.id==id; }
inline bool same_key(const Secret &a, const Secret &b) {
    uint8_t diff=0;
    for (size_t i=0; i<a.size(); ++i) diff|=a[i]^b[i];
    return diff==0;
}
inline bool same(const Pair &a, const Pair &b) {
    return a.gen==b.gen && a.id==b.id && a.peer==b.peer && same_key(a.key,b.key);
}

struct Record {
    uint32_t floor{}; // last committed or explicitly cleared generation, prevents stale reprovisioning
    Pair active{}, staged{};
};
inline bool valid(const Record &r, const Mac &local) {
    return (empty(r.active) || (valid(r.active,local) && r.active.gen==r.floor)) &&
        (empty(r.staged) || (valid(r.staged,local) && r.staged.gen>r.floor));
}

enum class Role { unknown, display, watch };
enum class Op { invalid, status, stage, commit, clear };
enum class Code { ok, unchanged, invalid, wrong_device, wrong_role, stale, mismatch, reused_key };
struct Command {
    Op op=Op::invalid;
    Mac target{};
    Role role=Role::unknown;
    Pair pair{};
};
inline Command parse(View line) {
    Command result{};
    // Bounded before tokenizing. The longest, staged, command is under 160 bytes.
    if (line.size()>160 || line.empty() || line.back()==' ') return {};
    auto next=[&]() {
        auto split=line.find(' ');
        auto word=line.substr(0,split);
        if (split==View::npos) line={}; else line.remove_prefix(split+1);
        return word;
    };
    if (next()!="fleet") return {};
    const auto verb=next();
    if (verb=="status" && line.empty()) { result.op=Op::status; return result; }
    if (verb!="stage" && verb!="commit" && verb!="clear") return {};
    if (!exact_hex(next(),result.target) || !nonzero(result.target)) return {};
    if (verb=="stage") {
        const auto role=next();
        result.role=role=="display" ? Role::display : role=="watch" ? Role::watch : Role::unknown;
        if (result.role==Role::unknown) return {};
    }
    if (!generation(next(),result.pair.gen) || !exact_hex(next(),result.pair.id) || !nonzero(result.pair.id)) return {};
    if (verb=="stage") {
        if (!exact_hex(next(),result.pair.peer) || !exact_hex(next(),result.pair.key) ||
            !valid(result.pair,result.target) || !line.empty()) return {};
        result.op=Op::stage;
    } else {
        if (!line.empty()) return {};
        result.op=verb=="commit" ? Op::commit : Op::clear;
    }
    return result;
}

inline Code apply(const Command &cmd, const Mac &local, Role local_role, Record &next) {
    if (cmd.op==Op::status) return Code::unchanged;
    if (cmd.op==Op::invalid || !valid(next,local)) return Code::invalid;
    if (cmd.target!=local) return Code::wrong_device;
    const auto &p=cmd.pair;
    if (cmd.op==Op::stage) {
        if (local_role==Role::unknown || local_role!=cmd.role) return Code::wrong_role;
        if (!valid(p,local)) return Code::invalid;
        if (same(p,next.staged) || same(p,next.active)) return Code::unchanged;
        if (p.gen<=next.floor || p.gen<=next.staged.gen) return Code::stale;
        if ((next.active.gen && same_key(p.key,next.active.key)) ||
            (next.staged.gen && same_key(p.key,next.staged.key))) return Code::reused_key;
        next.staged=p;
    } else if (cmd.op==Op::commit) {
        if (matches(next.active,p.gen,p.id)) return Code::unchanged;
        if (p.gen<=next.floor) return Code::stale;
        if (!matches(next.staged,p.gen,p.id)) return Code::mismatch;
        next.active=next.staged;
        next.staged={};
        next.floor=p.gen;
    } else if (cmd.op==Op::clear) {
        // Target the active record, or the uncommitted record if nothing is active.
        const auto &victim=next.active.gen ? next.active : next.staged;
        if (!victim.gen && next.floor==p.gen) return Code::unchanged;
        if (!matches(victim,p.gen,p.id)) return Code::mismatch;
        if (next.staged.gen>next.floor) next.floor=next.staged.gen;
        next.active={}; next.staged={};
    }
    return Code::ok;
}

// Canonical little-endian blob, not raw C++ object representation or padding.
using Blob = std::array<uint8_t, 130>;
inline Blob encode(const Record &record, const Mac &local) {
    Blob blob{0x46,0x4c,0x54,0x01};
    size_t at=4;
    auto put32=[&](uint32_t u) { for (unsigned i=0; i<4; ++i) blob[at++]=static_cast<uint8_t>(u>>(8*i)); };
    auto put=[&](const auto &arr) { for (auto b : arr) blob[at++]=b; };
    put(local);
    put32(record.floor);
    for (const auto *p : {&record.active,&record.staged}) {
        put32(p->gen); put(p->id); put(p->peer); put(p->key);
    }
    return blob;
}
inline bool decode(const Blob &blob, const Mac &local, Record &result) {
    if (blob[0]!=0x46 || blob[1]!=0x4c || blob[2]!=0x54 || blob[3]!=1) return false;
    Record proposed{};
    size_t at=4;
    auto get32=[&]() {
        uint32_t u=0;
        for (unsigned i=0; i<4; ++i) u|=static_cast<uint32_t>(blob[at++])<<(8*i);
        return u;
    };
    auto get=[&](auto &arr) { for (auto &b : arr) b=blob[at++]; };
    Mac target{};
    get(target);
    if (target!=local) return false;
    proposed.floor=get32();
    for (auto *p : {&proposed.active,&proposed.staged}) {
        p->gen=get32(); get(p->id); get(p->peer); get(p->key);
    }
    if (!valid(proposed, local)) return false;
    result=proposed;
    return true;
}
} // namespace fleet
