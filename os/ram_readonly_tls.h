// Isolated RAM transport policy; no Arduino, filesystem, provisioning or network dependency.
#pragma once
#include "ramlaunch.h"
#include <limits>

namespace ramreadonly {
struct Config {
  std::string ssid, password, origin, bearer;
  Config()=default;
  Config(const Config&)=delete;
  Config &operator=(const Config&)=delete;
  ~Config() { clear(); }
  void clear() {
    // Clear this object's live buffers. Drivers and allocators may hold their own copies.
    for (auto *s:{&password,&bearer}) {
      volatile char *p=s->data();
      for (size_t i=0;i<s->size();++i) p[i]=0;
      s->clear();
    }
    ssid.clear();
    origin.clear();
  }
};

// Reader supplies a read-only namespace handle internally and closes it on every call.
// No legacy import, migration, auto-connect, or factory-default persistence.
template<bool Enabled=false, class Reader>
bool readConfig(Reader &reader, Config &result) {
  if constexpr (!Enabled) {
    return false;
  } else {
    result.clear();  // Failure must never expose an earlier device's credentials.
    Config tmp;
    if (!reader.readOnly("cdwifi","ssid",tmp.ssid,32) ||
        !reader.readOnly("cdwifi","pass",tmp.password,64) ||
        !reader.readOnly("cdctl","url",tmp.origin,320) ||
        !reader.readOnly("cdctl","key",tmp.bearer,256) ||
        tmp.ssid.empty() || tmp.ssid.size()>32 || tmp.password.size()>64 ||
        tmp.origin.size()>320 || tmp.bearer.empty() || tmp.bearer.size()>256) return false;
    struct ClearIncomplete {
      Config &out;
      bool complete=false;
      ~ClearIncomplete() { if (!complete) out.clear(); }
    } copy{result};
    result.ssid=tmp.ssid;
    result.origin=tmp.origin;
    result.password=tmp.password;
    result.bearer=tmp.bearer;
    copy.complete=true;
    return true;
  }
}

struct Trust {
  std::string_view httpsOrigin;  // Independently supplied, canonical HTTPS origin, no path.
  std::string_view anchor;       // Trusted CA bytes from caller, never from catalogue.
  uint64_t verifiedEpochSeconds=0;
  bool clockTrusted=false;      // Platform clock source deliberately not chosen here.
};
struct Headers {
  int code=0;
  bool redirected=false;
  bool identity=false;
  bool fixedLength=false;       // Reject absent, ambiguous, duplicate or chunked length.
  size_t length=0;
  size_t headerBytes=0;           // Parsed raw bytes, bounded while reading.

};

inline bool validOrigin(std::string_view uri) {
  constexpr std::string_view prefix="https://";
  if (uri.substr(0,prefix.size())!=prefix) return false;
  uri.remove_prefix(prefix.size());
  const auto colon=uri.find(':');
  auto host=uri.substr(0,colon);
  if (host.empty() || host.size()>253 || host.front()=='.' || host.back()=='.') return false;
  bool numeric=true;
  unsigned labels=0;
  std::string_view rest=host;
  while (!rest.empty()) {
    const auto dot=rest.find('.');
    const auto label=rest.substr(0,dot);
    if (label.empty() || label.size()>63 || label.front()=='-' || label.back()=='-') return false;
    for (char c:label) {
      if (!(c>='a'&&c<='z') && !(c>='0'&&c<='9') && c!='-') return false;
      if (c<'0'||c>'9') numeric=false;
    }
    ++labels;
    if (dot==rest.npos) break;
    rest.remove_prefix(dot+1);
  }
  if (numeric) {
    if (labels!=4) return false;
    rest=host;
    while (!rest.empty()) {
      const auto dot=rest.find('.');
      const auto label=rest.substr(0,dot);
      if (label.size()>3 || (label.size()>1 && label.front()=='0')) return false;
      unsigned octet=0;
      for (char c:label) octet=octet*10+unsigned(c-'0');
      if (octet>255) return false;
      if (dot==rest.npos) break;
      rest.remove_prefix(dot+1);
    }
  } else {
    // Reject non-canonical numeric-looking terminal labels (e.g. 0x7f.0.0.1).
    const auto tail=host.substr(host.rfind('.')==host.npos ? 0 : host.rfind('.')+1);
    bool decimal=true;
    for (char c:tail) if (c<'0'||c>'9') decimal=false;
    if (decimal || (labels==1 && tail.size()>2 && tail.substr(0,2)=="0x")) return false;
  }
  if (colon==uri.npos) return true;
  auto port=uri.substr(colon+1);
  if (port.empty() || port.size()>5 || port.front()=='0') return false;
  unsigned n=0;
  for (char c:port) { if (c<'0'||c>'9') return false; n=n*10+unsigned(c-'0'); }
  return n<=65535 && n!=443; // canonical default omits the port
}
inline bool validBearer(std::string_view s) {
  if (s.empty() || s.size()>256) return false;
  for (char c:s) if (!(c>='A'&&c<='Z') && !(c>='a'&&c<='z') && !(c>='0'&&c<='9') &&
                    c!='_' && c!='-' && c!='.' && c!='~') return false;
  return true;
}

// Client establishes and validates the certificate chain, configured hostname and trusted time
// on an exclusive TLS session in connectVerified, without receiving the bearer. It must disable
// redirects, verify headers strictly, enforce total deadlines, and honor the given output span.
// Caller uses #34's launchStopWatch and unconditionally closes the same client before execution,
// including on rejection or a partially read body. No platform Client is supplied by this file.
template<bool Enabled=false, class Client>
ramlaunch::Transfer fetch(Client &cl, const Config &cfg, const Trust &trust,
                          const ramlaunch::Asset &asset, uint8_t *out, size_t cap) {
  if constexpr (!Enabled) {
    return {};
  } else {
    if (!out || cap!=asset.size || cap<1024 || cap>4U*1024*1024 ||
        !trust.clockTrusted || !trust.verifiedEpochSeconds || trust.anchor.empty() ||
        !validOrigin(trust.httpsOrigin) || cfg.origin!=trust.httpsOrigin || !validBearer(cfg.bearer) ||
        asset.board!="stopwatch" || !ramlaunch::validId(asset.id) || !ramlaunch::validHash(asset.sha)) return {};
    const std::string route=std::string("/api/v1/companion/device/apps/")+std::string(asset.id)
      +"/elf?board=stopwatch&sha256="+std::string(asset.sha);
    if (asset.path!=route) return {};
    constexpr uint64_t totalMs=15000;
    constexpr size_t maxHeaderBytes=8192;
    const uint64_t started=cl.monotonicMs();
    if (started>std::numeric_limits<uint64_t>::max()-totalMs) return {};
    const uint64_t deadline=started+totalMs;
    auto live=[&]() { const auto now=cl.monotonicMs(); return now>=started && now<deadline; };
    if (!cl.connectVerified(trust,deadline) || !live()) return {};
    const Headers h=cl.getNoRedirect(route,cfg.bearer,"identity",maxHeaderBytes,deadline);
    ramlaunch::Transfer result{true,h.redirected,h.identity,h.code,h.length,0};
    if (!live() || h.code!=200 || h.redirected || !h.identity || !h.fixedLength || h.length!=cap ||
        !h.headerBytes || h.headerBytes>maxHeaderBytes) return result;
    while (result.received<cap) {
      const size_t available=cap-result.received;
      const size_t count=cl.read(out+result.received,available,deadline);
      if (!live() || !count || count>available) { result.received=0; return result; }
      result.received+=count;
    }
    if (!cl.endOfBody(deadline) || !live()) result.received=0;
    return result;
  }
}
} // namespace ramreadonly
