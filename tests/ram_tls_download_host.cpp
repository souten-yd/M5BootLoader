#include "../os/ram_tls_download.h"
#include <cassert>
#include <cstring>
using namespace ramdl;
struct Fixture {
    uint64_t now=100;
    unsigned handshakes=0, waits=0, writes=0, reads=0, closures=0;
    bool peerVerified=true, deadWait=false, abrupt=false, late=false;
    const char *response="HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabc";
    uint64_t monotonicMs(){return now;}
    Signal handshake(){return ++handshakes==1?Signal::WantRead:Signal::Ok;}
    bool verified(){return peerVerified;}
    Step write(const char*,size_t len){return ++writes==1?Step{Signal::WantWrite}:Step{Signal::Ok,len};}
    Step read(unsigned char *out,size_t cap) {
        ++reads;
        if(reads==1) {const auto n=strlen(response); assert(n<=cap); memcpy(out,response,n); return {Signal::Ok,n};}
        if(late) now+=500;
        return {abrupt?Signal::Error:Signal::PeerClose};
    }
    bool wait(Signal,uint64_t deadline){++waits; now=deadWait?deadline:now+1; return !deadWait;}
    void close() noexcept {++closures;}
};
int main(){
    for(int i=0;i<7;++i) {
        Fixture x;
        if(i==1) x.peerVerified=false;
        if(i==2) x.deadWait=true;
        if(i==3) x.abrupt=true;
        if(i==4) x.late=true;
        if(i==5) x.response="HTTP/1.1 200 OK\r\nContent-Length: 3\r\n\r\nabcd";
        unsigned char bytes[3]{};
        const bool good=i==6?download(x,"mock GET",bytes,sizeof bytes,500):
                              download<true>(x,"mock GET",bytes,sizeof bytes,500);
        assert(good==(i==0));
        assert(x.closures==(i==6?0U:1U));
        if(i==1||i==2||i==6) assert(!x.writes);
        if(!i) assert(!memcmp(bytes,"abc",3)&&x.waits==2);
    }
}
