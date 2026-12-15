// Host-only socket/TLS integration proof. No firmware or production credentials.
#include "../os/ram_http_response.h"
#include <arpa/inet.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <poll.h>
#include <unistd.h>
#include <array>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <memory>
#include <string_view>

using Clock=std::chrono::steady_clock;

static bool waitFor(int fd,short events,Clock::time_point deadline) {
    for(;;) {
        const auto left=std::chrono::duration_cast<std::chrono::milliseconds>(deadline-Clock::now()).count();
        if(left<=0) return false;
        pollfd p{fd,events,0};
        const auto ret=poll(&p,1,static_cast<int>(left));
        if(ret>0) return !(p.revents&POLLNVAL);
        if(ret==0 || errno!=EINTR) return false;
    }
}

int main(int argc,char **v) {
    if(argc!=5) return 2;
    auto number=[](std::string_view s,auto &val) {
        auto result=std::from_chars(s.data(),s.data()+s.size(),val);
        return result.ec==std::errc() && result.ptr==s.data()+s.size();
    };
    unsigned port=0;
    time_t utc=0;
    if(!number(v[1],port) || port<1 || port>65535 || !number(v[4],utc) || utc<1700000000) return 2;
    using SSLContext=std::unique_ptr<SSL_CTX,decltype(&SSL_CTX_free)>;
    using SSLSession=std::unique_ptr<SSL,decltype(&SSL_free)>;
    SSLContext ctx(SSL_CTX_new(TLS_client_method()),SSL_CTX_free);
    if(!ctx || !SSL_CTX_load_verify_locations(ctx.get(),v[2],nullptr)) return 2;
    SSL_CTX_set_verify(ctx.get(),SSL_VERIFY_PEER,nullptr);
    if(!SSL_CTX_set_min_proto_version(ctx.get(),TLS1_2_VERSION)) return 2;
    SSLSession tls(SSL_new(ctx.get()),SSL_free);
    if(!tls || !SSL_set1_host(tls.get(),v[3]) || !SSL_set_tlsext_host_name(tls.get(),v[3])) return 2;
    X509_VERIFY_PARAM_set_hostflags(SSL_get0_param(tls.get()),X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
    X509_VERIFY_PARAM_set_time(SSL_get0_param(tls.get()),utc);

    const auto deadline=Clock::now()+std::chrono::milliseconds(900);
    const int fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0) return 3;
    struct Socket {int fd; ~Socket(){close(fd);}} sock{fd};
    sockaddr_in peer{};
    peer.sin_family=AF_INET;
    peer.sin_addr.s_addr=htonl(INADDR_LOOPBACK); // intentionally no DNS/network beyond fixture
    peer.sin_port=htons(static_cast<unsigned short>(port));
    if(connect(fd,reinterpret_cast<const sockaddr*>(&peer),sizeof(peer))!=0) {
        if(errno!=EINPROGRESS || !waitFor(fd,POLLOUT,deadline)) return 3;
        int error=0; socklen_t len=sizeof(error);
        if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&error,&len)!=0 || error) return 3;
    }
    if(!SSL_set_fd(tls.get(),fd)) return 3;
    auto want=[&](int error) {
        return error==SSL_ERROR_WANT_READ ? waitFor(fd,POLLIN,deadline) :
               error==SSL_ERROR_WANT_WRITE && waitFor(fd,POLLOUT,deadline);
    };
    while(true) {
        if(Clock::now()>=deadline) return 4;
        const int rc=SSL_connect(tls.get());
        if(rc==1) break;
        if(!want(SSL_get_error(tls.get(),rc))) return 4;
    }
    if(SSL_get_verify_result(tls.get())!=X509_V_OK || !SSL_get0_peer_certificate(tls.get())) return 4;
    constexpr std::string_view get="GET /fixture HTTP/1.1\r\nHost: fixture.verified.invalid\r\n"
      "Authorization: Bearer synthetic-only\r\nConnection: close\r\nAccept-Encoding: identity\r\n\r\n";
    for(size_t sent=0;sent<get.size();) {
        if(Clock::now()>=deadline) return 5;
        const int n=SSL_write(tls.get(),get.data()+sent,static_cast<int>(get.size()-sent));
        if(n>0) sent+=static_cast<size_t>(n);
        else if(!want(SSL_get_error(tls.get(),n))) return 5;
    }
    std::array<unsigned char,3> out{};
    std::array<unsigned char,512> chunk{};
    ramhttp::Response response(out.data(),out.size());
    while(true) {
        if(Clock::now()>=deadline) return 6;
        const int n=SSL_read(tls.get(),chunk.data(),static_cast<int>(chunk.size()));
        if(n>0) {
            if(!response.feed(chunk.data(),static_cast<size_t>(n))) return 6;
            continue;
        }
        const int e=SSL_get_error(tls.get(),n);
        if(e==SSL_ERROR_ZERO_RETURN)
            return response.finish(true) && out==std::array<unsigned char,3>{'a','b','c'} ? 0 : 6;
        if(!want(e)) return 6;
    }
}
