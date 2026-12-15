// Isolated RAM transport policy; no Arduino, filesystem, provisioning or network dependency.
#pragma once
#include "ramlaunch.h"
#include <utility>

namespace ramreadonly {
struct Config {
  std::string ssid, password, origin, bearer;
};

// Reader supplies a read-only namespace handle internally and closes it on every call.
// No legacy import, migration, auto-connect, or factory-default persistence.
template<bool Enabled=false, class Reader>
bool readConfig(Reader &reader, Config &result) {
  if constexpr (!Enabled) {
    return false;
  } else {
    Config tmp;
    if (!reader.readOnly("cdwifi","ssid",tmp.ssid,32) ||
        !reader.readOnly("cdwifi","pass",tmp.password,64) ||
        !reader.readOnly("cdctl","url",tmp.origin,320) ||
        !reader.readOnly("cdctl","key",tmp.bearer,256) ||
        tmp.ssid.empty() || tmp.ssid.size()>32 || tmp.password.size()>64 ||
        tmp.origin.size()>320 || tmp.bearer.empty() || tmp.bearer.size()>256) return false;
    result=std::move(tmp);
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
};

inline bool validOrigin(std::string_view uri) {
  constexpr std::string_view prefix="https://";
  if (uri.substr(0,prefix.size())!=prefix) return false;
  uri.remove_prefix(prefix.size());
  const auto colon=uri.find(':');
  auto host=uri.substr(0,colon);
  if (host.empty() || host.size()>253 || host.front()=='.' || host.back()=='.') return false;
  for (char c:host) if (!(c>='a'&&c<='z') && !(c>='0'&&c<='9') && c!='.' && c!='-') return false;
  if (colon==uri.npos) return true;
  auto port=uri.substr(colon+1);
  if (port.empty() || port.size()>5 || port.front()=='0') return false;
  unsigned n=0;
  for (char c:port) { if (c<'0'||c>'9') return false; n=n*10+unsigned(c-'0'); }
  return n<=65535;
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
    if (asset.path!=route || !cl.connectVerified(trust)) return {};
    const Headers h=cl.getNoRedirect(route,cfg.bearer,"identity");
    ramlaunch::Transfer result{true,h.redirected,h.identity,h.code,h.length,0};
    if (h.code!=200 || h.redirected || !h.identity || !h.fixedLength || h.length!=cap) return result;
    while (result.received<cap) {
      const size_t available=cap-result.received;
      const size_t count=cl.read(out+result.received,available);
      if (!count || count>available) { result.received=0; return result; }
      result.received+=count;
    }
    if (!cl.endOfBody()) result.received=0;
    return result;
  }
}
} // namespace ramreadonly
