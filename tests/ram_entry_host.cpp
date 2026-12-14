#include "../os/ram_entry.h"
extern "C" unsigned char *SHA256(const unsigned char *, size_t, unsigned char *);
#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>

using namespace ramentry;
struct Ops {
  int returns=42, calls=0, checked=0;
  bool loaderOk=true;
  bool verifiedRam(const uint8_t *data,size_t len,std::string_view want) {
    ++checked;
    unsigned char h[32]{};
    SHA256(data,len,h);
    const char alpha[]="0123456789abcdef";
    for (size_t i=0;i<sizeof(h);++i)
      if(want[2*i]!=alpha[h[i]>>4] || want[2*i+1]!=alpha[h[i]&15]) return false;
    return true;
  }
  Result runExact(const uint8_t *,size_t,const char *a,const char *b) {
    ++calls; assert(a==id && b==board);
    return loaderOk?Result{Code::App,0,returns}:Result{Code::Loader,-22,0};
  }
};
int main(int argc,char **argv) {
  assert(argc==2);
  std::ifstream s(argv[1],std::ios::binary);
  std::vector<uint8_t> file{std::istreambuf_iterator<char>(s),{}};
  assert(file.size()==size);
  uint8_t *buf=file.data();
  struct None {} off;
  assert(run(buf,size,id,board,off).code==Code::Disabled);
  Ops o;
  assert(run<true>(buf,size-1,id,board,o).code==Code::Identity);
  assert(run<true>(buf,size,"other",board,o).code==Code::Identity);
  assert(run<true>(buf,size,id,"cores3",o).code==Code::Identity);
  assert(run<true>(buf+1,size,id,board,o).code==Code::Identity);
  assert(!o.calls&&!o.checked);
  buf[size/2]^=1;
  assert(run<true>(buf,size,id,board,o).code==Code::Integrity && !o.calls);
  buf[size/2]^=1;
  for(int rc:{42,43,44,45}){
    o.returns=rc;
    auto r=run<true>(buf,size,id,board,o);
    assert(r.code==Code::App && r.loaderStatus==0 && r.appStatus==rc);
  }
  o.loaderOk=false;
  auto r=run<true>(buf,size,id,board,o);
  assert(r.code==Code::Loader && r.loaderStatus==-22 && r.appStatus==0);
}
