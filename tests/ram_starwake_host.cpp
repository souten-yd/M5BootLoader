#include "../os/ram_starwake.h"
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>
extern "C" unsigned char *SHA256(const unsigned char *, size_t, unsigned char *);
using namespace ramstarwake;
struct Ops {
  uint32_t rev=requiredAbi;
  unsigned radioChecks=0,run=0;
  bool active=false,activeAfterVerify=false,external=true;
  size_t contiguous=reservePsram;
  int result=42;
  uint32_t abi(){return rev;}
  bool radioOff(){return ++radioChecks<2?!active:!active&&!activeAfterVerify;}
  bool psramOwned(const uint8_t*, size_t){return external;}
  size_t maxPsramBlock(){return contiguous;}
  bool verifiedSha(const uint8_t *b,size_t n,std::string_view want){
    unsigned char hash[32]{};
    SHA256(b,n,hash);
    const char hex[]="0123456789abcdef";
    for(size_t i=0;i<sizeof(hash);++i)
      if(want[2*i]!=hex[hash[i]>>4]||want[2*i+1]!=hex[hash[i]&15])return false;
    return true;
  }
  Result runExact(const uint8_t*,size_t,const char *app,const char *board){
    assert(app==id&&(board==Core.board||board==Watch.board));++run;
    return {Status::App,0,result};
  }
};
template<Board board> void cases(const char *path){
  constexpr Pin pin=board==Board::CoreS3?Core:Watch;
  constexpr Pin other=board==Board::CoreS3?Watch:Core;
  std::ifstream fh(path,std::ios::binary);
  std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(fh),{}};
  assert(bytes.size()==pin.size);
  struct NoOps{} off;
  assert(ramstarwake::run(bytes.data(),bytes.size(),id,pin.board,off).status==Status::Disabled);
  auto call=[&](Ops &o){return ramstarwake::run<true,board>(bytes.data(),bytes.size(),id,pin.board,o);};
  Ops good;assert(call(good).status==Status::App&&good.run==1&&good.radioChecks==2);
  Ops oom;oom.contiguous=reservePsram-1;assert(call(oom).status==Status::RamCapacity&&!oom.run);
  Ops internal;internal.external=false;assert(call(internal).status==Status::RamCapacity&&!internal.run);
  Ops stale;stale.rev=2;assert(call(stale).status==Status::Abi&&!stale.run);
  Ops live;live.active=true;assert(call(live).status==Status::Radio&&!live.run);
  Ops race;race.activeAfterVerify=true;assert(call(race).status==Status::Radio&&!race.run);
  Ops wrong;
  assert((ramstarwake::run<true,board>(bytes.data(),bytes.size(),id,other.board,wrong).status==Status::Identity));
  assert((ramstarwake::run<true,board>(bytes.data(),bytes.size(),"starwakeble",pin.board,wrong).status==Status::Identity));
  assert((ramstarwake::run<true,board>(bytes.data(),bytes.size()-1,id,pin.board,wrong).status==Status::Identity));
  bytes.back()^=1;
  assert(call(wrong).status==Status::Integrity&&!wrong.run);
  bytes.back()^=1;
  bytes[18]=0;
  assert(call(wrong).status==Status::Identity&&!wrong.run);
}
int main(int argc,char **argv){
  assert(argc==3);
  cases<Board::CoreS3>(argv[1]); cases<Board::StopWatch>(argv[2]);
}
