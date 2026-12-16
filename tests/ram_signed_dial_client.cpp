// Host-only socket/TLS integration proof. No firmware or production credentials.
#include "../os/ram_tls_download.h"
#include "../os/ramlaunch.h"
#include "../os/ram_trust_envelope.h"
#include <openssl/sha.h>
#include <cassert>
#include <vector>
#include <cstdio>
#include <cstring>
#include <string>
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
    if(argc!=10) return 2;
    auto number=[](std::string_view s,auto &val) {
        auto result=std::from_chars(s.data(),s.data()+s.size(),val);
        return result.ec==std::errc() && result.ptr==s.data()+s.size();
    };
    unsigned port=0;
    if(!number(v[1],port) || port<1 || port>65535) return 2;
    // One immutable admitted target drives both TLS and the socket. Loopback only.
    using X509Ptr=std::unique_ptr<X509,decltype(&X509_free)>;
    const auto target=[&] {
        struct Target { unsigned port; std::string host; std::array<uint8_t,4> ip; std::vector<uint8_t> der; };
        Target out{port,v[3],{127,0,0,1},{}};
        auto closer=[](FILE *f){fclose(f);}; std::unique_ptr<FILE,decltype(closer)> file(fopen(v[2],"rb"),closer);
        X509Ptr cert(file?PEM_read_X509(file.get(),nullptr,nullptr,nullptr):nullptr,X509_free);
        if(!cert) return out;
        auto n=i2d_X509(cert.get(),nullptr);
        if(n<1||n>8192) return out;
        out.der.resize(n);
        auto *cursor=out.der.data();
        if(i2d_X509(cert.get(),&cursor)!=n) out.der.clear();
        return out;
    }();
    auto hex=[](const uint8_t *bytes,size_t size){
        std::string out;
        for(size_t i=0;i<size;++i){out+="0123456789abcdef"[bytes[i]>>4];out+="0123456789abcdef"[bytes[i]&15];}
        return out;
    };
    std::string_view device(v[4]);
    if(target.der.empty() || target.host.size()<3 || target.host.size()>253 || device.size()!=64) return 2;
    std::string pre="M5TARGET01!";
    pre.push_back(1);
    for(size_t i=0;i<64;i+=2){
        unsigned byte=0;
        auto r=std::from_chars(device.data()+i,device.data()+i+2,byte,16);
        if(r.ec!=std::errc() || r.ptr!=device.data()+i+2) return 2;
        pre.push_back(static_cast<char>(byte));
    }
    pre.push_back(static_cast<char>(target.host.size()));
    pre+=target.host;
    pre.push_back(static_cast<char>(target.port>>8));pre.push_back(static_cast<char>(target.port));
    pre.append(reinterpret_cast<const char*>(target.ip.data()),target.ip.size());
    std::array<uint8_t,32> digest{};
    SHA256(target.der.data(),target.der.size(),digest.data());
    pre.append(reinterpret_cast<const char*>(digest.data()),digest.size());
    SHA256(reinterpret_cast<const uint8_t*>(pre.data()),pre.size(),digest.data());
    if(hex(digest.data(),digest.size())!=v[5]){std::puts("rejected before socket");return 9;}

    auto copyHex=[](std::string_view in, auto& bytes) {
        if(in.size()!=bytes.size()*2) return false;
        for(size_t i=0;i<bytes.size();++i){
            unsigned x=0; auto r=std::from_chars(in.data()+2*i,in.data()+2*i+2,x,16);
            if(r.ec!=std::errc()||r.ptr!=in.data()+2*i+2||x>255) return false;
            bytes[i]=uint8_t(x);
        }
        return true;
    };
    ramtrust::Digest signingKey{}, nonce{};
    ramtrust::EnvelopeAdmission::Body body{};
    ramtrust::Signature sig{};
    if(!copyHex(v[6],signingKey)||!copyHex(v[7],nonce)||!copyHex(v[8],body)||!copyHex(v[9],sig)) return 2;
    auto verify=[](const ramtrust::Digest& key,const ramtrust::EnvelopeAdmission::Body& wire,const ramtrust::Signature& signedBytes) {
        std::unique_ptr<EVP_PKEY,decltype(&EVP_PKEY_free)> pub(
            EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519,nullptr,key.data(),key.size()),EVP_PKEY_free);
        std::unique_ptr<EVP_MD_CTX,decltype(&EVP_MD_CTX_free)> context(EVP_MD_CTX_new(),EVP_MD_CTX_free);
        return pub && context && EVP_DigestVerifyInit(context.get(),nullptr,nullptr,nullptr,pub.get())==1
             && EVP_DigestVerify(context.get(),signedBytes.data(),signedBytes.size(),wire.data(),wire.size())==1;
    };
    auto ms=[] {return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
                         Clock::now().time_since_epoch()).count());};
    const auto receipt=ms();
    ramtrust::EnvelopeAdmission admission({ramtrust::Board::StopWatch,signingKey,digest},nonce,receipt-15);
    ramtrust::VerifiedProfile profile{};
    if(!admission.accept<true>(body,sig,receipt,verify,profile)){std::puts("signed trust rejected before socket");return 10;}
    ramtrust::VerifiedProfile replay{};
    assert(!admission.accept<true>(body,sig,receipt,verify,replay));
    ramtrust::LaunchLifetime lifetime(profile);
    ramtrust::UtcSpan span{};
    const auto deadline=ms()+900;
    if(!lifetime.claim(ms(),deadline,span)){std::puts("lease rejected before socket");return 11;}
    ramtrust::UtcSpan reused{};
    assert(!lifetime.claim(ms(),deadline,reused));
    using SSLContext=std::unique_ptr<SSL_CTX,decltype(&SSL_CTX_free)>;
    using SSLSession=std::unique_ptr<SSL,decltype(&SSL_free)>;
    SSLContext ctx(SSL_CTX_new(TLS_client_method()),SSL_CTX_free);
    const auto *cursor=target.der.data();
    X509Ptr anchor(d2i_X509(nullptr,&cursor,target.der.size()),X509_free);
    if(!ctx || !anchor || cursor!=target.der.data()+target.der.size()
       || !X509_STORE_add_cert(SSL_CTX_get_cert_store(ctx.get()),anchor.get())) return 2;
    SSL_CTX_set_verify(ctx.get(),SSL_VERIFY_PEER,nullptr);
    if(!SSL_CTX_set_min_proto_version(ctx.get(),TLS1_2_VERSION)) return 2;
    SSLSession tls(SSL_new(ctx.get()),SSL_free);
    if(!tls || !SSL_set1_host(tls.get(),target.host.c_str()) || !SSL_set_tlsext_host_name(tls.get(),target.host.c_str())) return 2;
    X509_VERIFY_PARAM_set_hostflags(SSL_get0_param(tls.get()),X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
    X509_VERIFY_PARAM_set_time(SSL_get0_param(tls.get()),static_cast<time_t>(span.earliest));

    struct Ops {
        SSL *tls;
        const decltype(target)& profile;
        const time_t upperUtc;
        const uint64_t deadline;
        int fd=-1;
        bool trustAttempted=false, trustVerified=false, checked=false, ran=false;
        std::vector<uint8_t> buffer;
        explicit Ops(SSL *ssl,const decltype(target)& p,time_t upper,uint64_t limit):tls(ssl),profile(p),upperUtc(upper),deadline(limit){}
        bool knownNoWritePin(const ramlaunch::LocalPin&) { return true; } // dummy runner only
        size_t contiguousPsram() { return 1024*1024; }
        uint8_t *allocateRam(size_t size) {buffer.resize(size);return buffer.data();}
        void releaseRam(uint8_t*) { buffer.clear(); }
        bool closeTransport() { close();return fd==-1; }
        void close(){ if(fd>=0){::close(fd);fd=-1;} }
        uint64_t monotonicMs(){return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now().time_since_epoch()).count();}
        ramdl::Signal error(int result) {
            switch(SSL_get_error(tls,result)) {
                case SSL_ERROR_WANT_READ: return ramdl::Signal::WantRead;
                case SSL_ERROR_WANT_WRITE: return ramdl::Signal::WantWrite;
                case SSL_ERROR_ZERO_RETURN: return ramdl::Signal::PeerClose;
                default: return ramdl::Signal::Error;
            }
        }
        bool wait(ramdl::Signal s,uint64_t deadline){
            return waitFor(fd,s==ramdl::Signal::WantRead?POLLIN:POLLOUT,Clock::time_point(std::chrono::milliseconds(deadline)));
        }
        ramdl::Signal handshake(){trustAttempted=true;int n=SSL_connect(tls);return n==1?ramdl::Signal::Ok:error(n);}
        bool verified(){
            auto *peer=SSL_get0_peer_certificate(tls);
            if(!peer||SSL_get_verify_result(tls)!=X509_V_OK)return false;
            std::unique_ptr<X509_STORE_CTX,decltype(&X509_STORE_CTX_free)> check(X509_STORE_CTX_new(),X509_STORE_CTX_free);
            if(!check||!X509_STORE_CTX_init(check.get(),SSL_CTX_get_cert_store(SSL_get_SSL_CTX(tls)),peer,
                                           SSL_get_peer_cert_chain(tls)))return false;
            auto *params=X509_STORE_CTX_get0_param(check.get());
            X509_VERIFY_PARAM_set_hostflags(params,X509_CHECK_FLAG_NEVER_CHECK_SUBJECT);
            if(!X509_VERIFY_PARAM_set1_host(params,profile.host.c_str(),0))return false;
            X509_VERIFY_PARAM_set_time(params,upperUtc);
            return trustVerified=X509_verify_cert(check.get())==1;
        }
        ramdl::Step read(unsigned char *p,size_t size){int n=SSL_read(tls,p,size);return n>0?ramdl::Step{ramdl::Signal::Ok,size_t(n)}:ramdl::Step{error(n)};}
        ramdl::Step write(const char *p,size_t size){assert(trustVerified);int n=SSL_write(tls,p,size);return n>0?ramdl::Step{ramdl::Signal::Ok,size_t(n)}:ramdl::Step{error(n)};}
        ramlaunch::Transfer getExact(std::string_view path,uint8_t *data,size_t size){
            if(monotonicMs()>=deadline)return {};
            fd=socket(AF_INET,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
            if(fd<0)return {};
            sockaddr_in peer{};
            peer.sin_family=AF_INET;std::memcpy(&peer.sin_addr,profile.ip.data(),profile.ip.size());peer.sin_port=htons(profile.port);
            if(connect(fd,reinterpret_cast<const sockaddr*>(&peer),sizeof(peer))!=0){
                if(errno!=EINPROGRESS||!wait(ramdl::Signal::WantWrite,deadline))return {};
                int e=0;socklen_t len=sizeof(e);if(getsockopt(fd,SOL_SOCKET,SO_ERROR,&e,&len)!=0||e)return {};
            }
            if(!SSL_set_fd(tls,fd))return {};
            const auto req=std::string("GET ")+std::string(path)+" HTTP/1.1\r\nHost: " + profile.host + "\r\nAuthorization: Bearer synthetic-only\r\nConnection: close\r\nAccept-Encoding: identity\r\n\r\n";
            if(!ramdl::download<true>(*this,req,data,size,deadline))return {};
            return {true,false,true,200,size,size};
        }
        bool verifySha(const uint8_t *data,size_t size,std::string_view hex){
            assert(fd==-1);checked=true;
            unsigned char digest[32];SHA256(data,size,digest);
            constexpr char alphabet[]="0123456789abcdef";
            for(size_t i=0;i<32;i++)if(hex[2*i]!=alphabet[digest[i]>>4]||hex[2*i+1]!=alphabet[digest[i]&15])return false;
            return true;
        }
        bool runPinnedNoWrite(const uint8_t *,size_t,std::string_view,std::string_view){assert(fd==-1&&checked);ran=true;return true;}
    } ops(tls.get(),target,static_cast<time_t>(span.latest),deadline);
    const std::string sha="2edc986847e209b4016e141a6dc8716d3207350f416969382d431539bf292e4a";
    const auto route=std::string("/api/v1/companion/device/apps/komugi/elf?board=stopwatch&sha256=")+sha;
    const auto result=ramlaunch::launchStopWatch<true>({"komugi","stopwatch",sha,route,1024},{"komugi","stopwatch",sha,1024},ops);
    assert(ops.fd==-1 && ops.buffer.empty());
    if(result==ramlaunch::Status::Ok){assert(ops.ran);return 0;}
    assert(!ops.ran);
    if(result==ramlaunch::Status::Integrity){assert(ops.checked);return 7;}
    assert(!ops.checked);
    return ops.trustVerified?6:4;
}
