// ESP32-S3 platform verification seam. No device configuration, RTC or NVS writes.
#pragma once
#include <array>
#include <cstdint>
#include <ctime>
#include <string_view>
#include <mbedtls/asn1.h>
#include <mbedtls/ssl.h>
#include <mbedtls/x509_crt.h>

namespace ramcert {
struct TrustWindow {
    std::time_t earliest=0;
    std::time_t latest=0;
    // Trusted nonce/time bootstrap must supply this window for the whole handshake,
    // including signer error and monotonic delay. The certificate cannot supply it.
    bool valid() const {
        return earliest>=1700000000 && latest>=earliest &&
               static_cast<uint64_t>(latest)<4102444800ULL && latest-earliest<=30;
    }
};
using Fields=std::array<int,6>;
inline Fields fields(const mbedtls_x509_time &x) {
    return {x.year,x.mon,x.day,x.hour,x.min,x.sec};
}
inline Fields fields(const std::tm &x) {
    return {1900+x.tm_year,1+x.tm_mon,x.tm_mday,x.tm_hour,x.tm_min,x.tm_sec};
}
inline bool covered(const TrustWindow &w, const mbedtls_x509_time &before,
                    const mbedtls_x509_time &after) {
    if(!w.valid()) return false;
    std::tm a{},b{};
    if(!gmtime_r(&w.earliest,&a)||!gmtime_r(&w.latest,&b)) return false;
    return fields(before)<=fields(a) && fields(b)<=fields(after);
}
inline char lower(char c) {
    return c>='A'&&c<='Z' ? static_cast<char>(c+('a'-'A')) : c;
}
inline bool exactDnsSan(const mbedtls_x509_crt &crt,std::string_view name) {
    if(name.empty()||name.size()>253) return false;
    for(char c:name) if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='.')) return false;
    for(auto *p=&crt.subject_alt_names;p;p=p->next) {
        const auto &b=p->buf;
        if(b.tag!=(MBEDTLS_ASN1_CONTEXT_SPECIFIC|MBEDTLS_X509_SAN_DNS_NAME) ||
            !b.p || b.len!=name.size()) continue;
        bool same=true;
        for(size_t i=0;i<b.len;++i) if(lower(static_cast<char>(b.p[i]))!=name[i]) {same=false; break;}
        if(same) return true;
    }
    return false;
}
struct Verification {
    TrustWindow clock;
    std::string_view expectedDns;
    static int verify(void *opaque,mbedtls_x509_crt *cert,int depth,uint32_t *flags) {
        if(!opaque || !cert || !flags || depth<0) return MBEDTLS_ERR_X509_FATAL_ERROR;
        auto &self=*static_cast<Verification*>(opaque);
        // Only system-clock-derived flags are replaced. Keep ALL chain policy,
        // key usage, name, algorithm, revocation and untrusted-issuer flags.
        constexpr uint32_t times=MBEDTLS_X509_BADCERT_EXPIRED|MBEDTLS_X509_BADCERT_FUTURE;
        if(covered(self.clock,cert->valid_from,cert->valid_to)) *flags&=~times;
        else *flags|=MBEDTLS_X509_BADCERT_OTHER;
        if(!depth && !exactDnsSan(*cert,self.expectedDns)) *flags|=MBEDTLS_X509_BADCERT_CN_MISMATCH;
        return 0;
    }
};
// Compile-gated seam only. Caller must set CA chain, exact hostname/SNI,
// bounded BIO, verified time and deadline. No callable path in stock builds.
template<bool Enabled=false>
bool configure(mbedtls_ssl_config &conf,Verification &v) {
    if constexpr (!Enabled) return false;
    else {
        if(!v.clock.valid()||v.expectedDns.empty()) return false;
        mbedtls_ssl_conf_authmode(&conf,MBEDTLS_SSL_VERIFY_REQUIRED);
        mbedtls_ssl_conf_verify(&conf,Verification::verify,&v);
        return true;
    }
}
} // namespace ramcert
