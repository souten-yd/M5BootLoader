#include "../os/ramlaunch.h"
#include <cassert>
#include <vector>
using namespace ramlaunch;
struct Ops {
  size_t free=800000;
  bool allowed=true, alloc=true, close=true, hash=true, run=true;
  int gets=0, closes=0, runs=0, frees=0;
  std::vector<uint8_t> data;
  Transfer t={true,false,true,200,1176,1176};
  bool knownNoWritePin(const LocalPin &){ return allowed; }
  size_t contiguousPsram(){return free;}
  uint8_t *allocateRam(size_t n){if(!alloc)return nullptr;data.resize(n);return data.data();}
  void releaseRam(uint8_t *p){assert(p==data.data());++frees;data.clear();}
  Transfer getExact(const std::string &p,uint8_t *buf,size_t n){assert(p[0]=='/' && n==data.size() && buf==data.data());++gets;return t;}
  bool closeTransport(){++closes;return close;}
  bool verifySha(uint8_t *,size_t,std::string_view){assert(closes==1);return hash;}
  bool runPinnedNoWrite(uint8_t *,size_t,std::string_view id,std::string_view board){assert(closes==1&&hash&&id=="cdswqa"&&board=="stopwatch");++runs;return run;}
};
int main(){
  const std::string digest(64,'a');
  const std::string path="/api/v1/companion/device/apps/cdswqa/elf?board=stopwatch&sha256="+digest;
  const Asset a{"cdswqa","stopwatch",digest,path,1176};
  const LocalPin pin{"cdswqa","stopwatch",digest,1176};
  struct NotAnAdapter{} disabled; assert(launchStopWatch(a,pin,disabled)==Status::Disabled);
#if defined(__cpp_exceptions)
  struct Throws : Ops {
    Transfer getExact(const std::string &,uint8_t *,size_t) { throw 1; }
  } interrupted;
  try {
    (void)launchStopWatch<true>(a,pin,interrupted);
    assert(false);
  } catch (int) {
    assert(interrupted.closes==1 && interrupted.frees==1 && !interrupted.runs);
  }
#endif
  Ops good; assert(launchStopWatch<true>(a,pin,good)==Status::Ok && good.runs==1 && good.frees==1);
  auto reject=[&](Asset x,LocalPin p,Ops &o,Status s){assert(launchStopWatch<true>(x,p,o)==s && !o.runs);};
  Ops untrusted; reject(a,{"cdswqa","stopwatch",std::string(64,'b'),1176},untrusted,Status::Policy);
  Ops noRuntime; noRuntime.allowed=false; reject(a,pin,noRuntime,Status::Policy); assert(!noRuntime.gets);
  Ops routed; auto x=a; x.path="https://evil.example/no"; reject(x,pin,routed,Status::Route);
  x=a;x.board="cores3"; reject(x,pin,routed,Status::Policy); assert(!routed.gets);
  Ops small;small.free=1000;reject(a,pin,small,Status::Capacity); assert(!small.gets);
  Ops noMem;noMem.alloc=false;reject(a,pin,noMem,Status::Capacity); assert(!noMem.gets);
  for(int fault=0;fault<7;++fault){Ops o;
    if(fault==0)o.t.trustedTls=false;
    if(fault==1)o.t.redirected=true;
    if(fault==2)o.t.identityEncoding=false;
    if(fault==3)o.t.status=302;
    if(fault==4)o.t.declared=1175;
    if(fault==5)o.t.received=1177;
    if(fault==6)o.t.received=1175;
    reject(a,pin,o,Status::Transport); assert(o.closes==1&&o.frees==1);
  }
  Ops failedClose;failedClose.close=false;reject(a,pin,failedClose,Status::Close); assert(failedClose.frees==1);
  Ops bad;bad.hash=false;reject(a,pin,bad,Status::Integrity); assert(bad.frees==1);
  Ops runner;runner.run=false;assert(launchStopWatch<true>(a,pin,runner)==Status::Runner && runner.frees==1);
}
