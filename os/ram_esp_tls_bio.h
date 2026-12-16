// Default-off ESP-IDF adapter over a dedicated, already connected socket.
// No DNS, Wi-Fi init, credential reads, RTC, NVS, filesystem or boot caller.
#pragma once
#include "ram_tls_download.h"
#include "ram_esp_cert_time.h"
#include <cerrno>
#include <climits>
#include <esp_timer.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <mbedtls/net_sockets.h>

namespace ramebio {
class Client {
    int fd_;
    mbedtls_ssl_context *ssl_;
    Client(const Client&)=delete;
    Client& operator=(const Client&)=delete;
    static int sendBio(void *p,const unsigned char *buf,size_t count) {
        auto &o=*static_cast<Client*>(p);
        const int n=send(o.fd_,buf,count,MSG_DONTWAIT);
        if(n>0) return n;
        if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR)) return MBEDTLS_ERR_SSL_WANT_WRITE;
        return MBEDTLS_ERR_NET_SEND_FAILED;
    }
    static int recvBio(void *p,unsigned char *buf,size_t count) {
        auto &o=*static_cast<Client*>(p);
        const int n=recv(o.fd_,buf,count,MSG_DONTWAIT);
        if(n>0) return n;
        if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR)) return MBEDTLS_ERR_SSL_WANT_READ;
        // Raw TCP EOF is an error, never authenticated close_notify.
        return MBEDTLS_ERR_NET_RECV_FAILED;
    }
    static ramdl::Signal signal(int n) {
        if(n==MBEDTLS_ERR_SSL_WANT_READ) return ramdl::Signal::WantRead;
        if(n==MBEDTLS_ERR_SSL_WANT_WRITE) return ramdl::Signal::WantWrite;
        if(n==MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return ramdl::Signal::PeerClose;
        return ramdl::Signal::Error;
    }
public:
    // After adoption the caller must not reuse this TLS session or descriptor.
    // Caller owns and frees ssl_/config/CA verification storage afterward.
    Client(int exclusiveFd,mbedtls_ssl_context &ssl) : fd_(exclusiveFd),ssl_(&ssl) {}
    ~Client() {close();}
    bool adopt() {
        if(fd_<0||fd_>=FD_SETSIZE) return false;
        const int flags=fcntl(fd_,F_GETFL,0);
        if(flags<0||!(flags&O_NONBLOCK)) return false;
#if LWIP_SO_LINGER
        const linger stop{0,0}; // don't leave a blocking linger inherited from caller
        if(setsockopt(fd_,SOL_SOCKET,SO_LINGER,&stop,sizeof(stop))!=0) return false;
#endif
        mbedtls_ssl_set_bio(ssl_,this,sendBio,recvBio,nullptr);
        return true;
    }
    void close() noexcept {
        if(fd_>=0) {
            // Don't try a potentially blocking TLS shutdown. Peer close is mandatory.
            ::close(fd_);
            fd_=-1;
        }
    }
    uint64_t monotonicMs() const {return static_cast<uint64_t>(esp_timer_get_time()/1000);}
    bool wait(ramdl::Signal s,uint64_t deadline) const {
        for(;;) {
            const auto now=monotonicMs();
            if(fd_<0||fd_>=FD_SETSIZE||now>=deadline||deadline-now>15000) return false;
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(fd_,&fds);
            const auto remaining=deadline-now;
            timeval timeout{static_cast<long>(remaining/1000),static_cast<long>((remaining%1000)*1000)};
            const int rc=select(fd_+1,s==ramdl::Signal::WantRead?&fds:nullptr,
                s==ramdl::Signal::WantWrite?&fds:nullptr,nullptr,&timeout);
            if(rc>0) return true;
            if(rc==0||errno!=EINTR) return false;
        }
    }
    ramdl::Signal handshake() {
        const int n=mbedtls_ssl_handshake(ssl_);
        return n==0?ramdl::Signal::Ok:signal(n);
    }
    bool verified() {
        return mbedtls_ssl_get_peer_cert(ssl_) && mbedtls_ssl_get_verify_result(ssl_)==0;
    }
    ramdl::Step write(const char *src,size_t len) {
        const auto n=mbedtls_ssl_write(ssl_,reinterpret_cast<const unsigned char*>(src),len);
        return n>0?ramdl::Step{ramdl::Signal::Ok,static_cast<size_t>(n)}:ramdl::Step{signal(n)};
    }
    ramdl::Step read(unsigned char *dst,size_t cap) {
        const auto n=mbedtls_ssl_read(ssl_,dst,cap);
        return n>0?ramdl::Step{ramdl::Signal::Ok,static_cast<size_t>(n)}:ramdl::Step{signal(n)};
    }
};
} // namespace ramebio
