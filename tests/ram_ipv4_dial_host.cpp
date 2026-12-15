#include "../os/ram_ipv4_dial.h"
#include <cassert>
#include <chrono>
int main() {
    auto now=[](){return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());};
    int server=socket(AF_INET,SOCK_STREAM,0);
    assert(server>=0);
    sockaddr_in a{};
    a.sin_family=AF_INET;
    a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    assert(bind(server,reinterpret_cast<sockaddr*>(&a),sizeof(a))==0);
    socklen_t len=sizeof(a);
    assert(getsockname(server,reinterpret_cast<sockaddr*>(&a),&len)==0);
    const uint16_t port=ntohs(a.sin_port);
    constexpr std::array<uint8_t,4> peer{127,0,0,1};
    assert(ramdial::ipv4(peer,port,now,now()+1000)==-1);
    assert(listen(server,1)==0);
    assert(ramdial::ipv4<true>(peer,port,now,now())==-1);
    assert(ramdial::ipv4<true>(peer,port,now,now()+16000)==-1);
    assert(ramdial::ipv4<true>(peer,0,now,now()+1000)==-1);
    const int dial=ramdial::ipv4<true>(peer,port,now,now()+1000);
    assert(dial>=0 && (fcntl(dial,F_GETFL,0)&O_NONBLOCK));
    const int accepted=accept(server,nullptr,nullptr);
    assert(accepted>=0);
    close(accepted);
    close(dial);
    close(server);
    assert(ramdial::ipv4<true>(peer,port,now,now()+1000)==-1);
}
