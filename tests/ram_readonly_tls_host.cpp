#include "../os/ram_readonly_tls.h"
#include <array>
#include <cassert>
#include <cstring>

using namespace ramreadonly;
struct Reader {
  int reads=0;
  bool allowed=true;
  bool readOnly(std::string_view space, std::string_view key, std::string &out, size_t cap) {
    ++reads;
    if (!allowed) return false;
    if (space=="cdwifi" && key=="ssid") out="fixture";
    else if (space=="cdwifi" && key=="pass") out="";
    else if (space=="cdctl" && key=="url") out="https://fixture.example:8443";
    else if (space=="cdctl" && key=="key") out="synthetic-key";
    else return false;
    return out.size()<=cap;
  }
};
struct Client {
  int tls=0, sent=0, reads=0;
  bool allow=true, exact=true, premature=false;
  Headers headers{200,false,true,true,1024,128};
  uint64_t tick=100;
  bool handshakeTimeout=false, bodyTimeout=false;
  uint64_t monotonicMs(){return tick;}
  bool connectVerified(const Trust &trust,uint64_t deadline) {
    assert(deadline==15100);
    if (handshakeTimeout) tick=deadline;
    ++tls;
    assert(trust.httpsOrigin=="https://fixture.example:8443" && trust.anchor=="synthetic CA");
    return allow;
  }
  Headers getNoRedirect(std::string_view route, std::string_view bearer,std::string_view encoding,size_t maxHeaders,uint64_t deadline) {
    assert(maxHeaders==8192 && deadline==15100);
    ++sent;
    assert(tls==1 && route.find("/api/v1/companion/device/apps/demo/elf?board=stopwatch&sha256=")==0);
    assert(bearer=="synthetic-key" && encoding=="identity");
    return headers;
  }
  size_t read(uint8_t *out,size_t available,uint64_t deadline) {
    if (bodyTimeout) tick=deadline;
    ++reads;
    const size_t n=available>512?512:available;
    if (premature && reads==2) return 0;
    memset(out,1,n);
    return n;
  }
  bool endOfBody(uint64_t deadline){assert(deadline==15100);return exact;}
};

int main() {
  struct NoPlatform {};
  Reader reader;
  NoPlatform unlinked;
  Config config;
  assert(!readConfig(unlinked,config) && !reader.reads);
  assert(readConfig<true>(reader,config) && reader.reads==4);
  Reader blocked; blocked.allowed=false;
  assert(!readConfig<true>(blocked,config) && config.origin.empty() && config.bearer.empty() && config.password.empty());
  assert(readConfig<true>(reader,config));
  const auto sha=std::string(64,'a');
  const auto path=std::string("/api/v1/companion/device/apps/demo/elf?board=stopwatch&sha256=")+sha;
  const ramlaunch::Asset asset{"demo","stopwatch",sha,path,1024};
  const Trust good{config.origin,"synthetic CA",1800000000,true};
  std::array<uint8_t,1026> out{};
  auto run=[&](Client &c, const Trust &t) {return fetch<true>(c,config,t,asset,out.data()+1,1024);};
  assert(!fetch(unlinked,config,good,asset,out.data()+1,1024).trustedTls);
  Client bare;
  assert(!run(bare,{good.httpsOrigin,"",good.verifiedEpochSeconds,true}).trustedTls && !bare.tls);
  assert(!run(bare,{good.httpsOrigin,good.anchor,0,false}).trustedTls && !bare.tls);
  assert(!run(bare,{"https://other.example",good.anchor,good.verifiedEpochSeconds,true}).trustedTls && !bare.tls);
  for (auto origin:{"http://fixture.example","https://fixture.example/foo","https://user@fixture.example","https://fixture.example:65536","https://fixture.example?x=1","https://near..fixture","https://-near.fixture","https://127.0.00.1","https://0x7f.0.0.1","https://fixture.example:443"})
    assert(!validOrigin(origin));
  auto altered=asset;
  altered.path="/redirect";
  assert(!fetch<true>(bare,config,good,altered,out.data()+1,1024).trustedTls && !bare.tls);
  assert(!fetch<true>(bare,config,good,asset,out.data()+1,1000).trustedTls && !bare.tls);
  config.bearer="unsafe\r\nheader";
  assert(!run(bare,good).trustedTls && !bare.tls);
  config.bearer="synthetic-key";
  Client reject; reject.allow=false;
  assert(!run(reject,good).trustedTls && reject.tls==1 && !reject.sent);
  auto rejectBeforeRead=[&](Headers headers){Client c; c.headers=headers; auto t=run(c,good); assert(!t.received && !c.reads);};
  rejectBeforeRead({302,true,true,true,1024});
  rejectBeforeRead({401,false,true,true,1024});
  rejectBeforeRead({200,false,false,true,1024});
  rejectBeforeRead({200,false,true,false,1024});
  rejectBeforeRead({200,false,true,true,1025});
  assert(validOrigin("https://127.0.0.1") && validOrigin("https://test-device.example:8443"));
  rejectBeforeRead({200,false,true,true,1024,8193});
  Client timedHandshake; timedHandshake.handshakeTimeout=true;
  assert(!run(timedHandshake,good).trustedTls && !timedHandshake.sent);
  Client timedBody; timedBody.bodyTimeout=true;
  assert(!run(timedBody,good).received && timedBody.reads==1);
  Client shortRead; shortRead.premature=true;
  assert(!run(shortRead,good).received);
  Client extra; extra.exact=false;
  assert(!run(extra,good).received);
  Client success; const auto rc=run(success,good);
  assert(rc.trustedTls && rc.received==1024 && success.reads==2);
  assert(!out.front() && !out.back() && out[1]==1 && out[1024]==1);
}
