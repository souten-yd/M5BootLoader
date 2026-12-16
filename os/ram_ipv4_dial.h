// Isolated QA seam. Address must come from the separately approved LAN peer
// policy, never an HTTP redirect or model output. Does not authenticate it.
#pragma once
#include <array>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#ifdef ESP_PLATFORM
#include <lwip/sockets.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <unistd.h>
#endif

namespace ramdial {
template<bool Enabled=false, class Clock>
int ipv4(const std::array<uint8_t,4>& pinnedPeer, uint16_t port, Clock now, uint64_t deadline) {
    if constexpr (!Enabled) return -1;
    const auto start=now();
    auto remaining=[&]() -> uint64_t {
        const auto t=now();
        return t>=start && t<deadline ? deadline-t : 0;
    };
    if(!port||deadline<=start||deadline-start>15000||!remaining()) return -1;
    const int fd=socket(AF_INET,SOCK_STREAM,IPPROTO_TCP);
    if(fd<0) return -1;
    struct Owner {
        int fd;
        ~Owner(){if(fd>=0) ::close(fd);}
        int release(){const int n=fd; fd=-1; return n;}
    } owner{fd};
    if(fd>=FD_SETSIZE) return -1;
    const int flags=fcntl(fd,F_GETFL,0);
    if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0||!remaining()) return -1;
    sockaddr_in addr{};
    addr.sin_family=AF_INET;
    addr.sin_port=htons(port);
    std::memcpy(&addr.sin_addr.s_addr,pinnedPeer.data(),4);
    if(connect(fd,reinterpret_cast<const sockaddr*>(&addr),sizeof(addr))==0)
        return remaining()?owner.release():-1;
    if(errno!=EINPROGRESS && errno!=EWOULDBLOCK && errno!=EINTR) return -1;
    while(const auto left=remaining()) {
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(fd,&fds);
        timeval timeout{static_cast<long>(left/1000),static_cast<long>((left%1000)*1000)};
        const int n=select(fd+1,nullptr,&fds,nullptr,&timeout);
        if(n<0&&errno==EINTR) continue;
        if(n<=0||!FD_ISSET(fd,&fds)||!remaining()) return -1;
        int error=0;
        socklen_t len=sizeof(error);
        if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len)!=0||len!=sizeof(error)||error!=0)
            return -1;
        return remaining()?owner.release():-1;
    }
    return -1;
}
} // namespace ramdial
