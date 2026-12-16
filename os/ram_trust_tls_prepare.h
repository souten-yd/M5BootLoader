// Unlinked preparation seam only. No socket, storage or clock writes.
#pragma once
#include "ram_esp_cert_time.h"
#include "ram_trust_lifetime.h"
#include <limits>
#include <string>

namespace ramtrust {
template<class Integer>
bool checkedSeconds(UtcSpan span, Integer &first, Integer &last) {
    static_assert(std::numeric_limits<Integer>::is_integer);
    first=last=0;
    constexpr auto limit=static_cast<uint64_t>(std::numeric_limits<Integer>::max());
    if (span.earliest>span.latest || span.latest>limit) return false;
    first=static_cast<Integer>(span.earliest);
    last=static_cast<Integer>(span.latest);
    return true;
}

struct FixedPeer {
    std::array<uint8_t,4> address;
    uint16_t port;
    uint64_t deadlineMs;
};

class TlsAttempt {
    LaunchLifetime &lifetime;
    const std::string dns;
    const FixedPeer pin;
    ramcert::Verification verifier{};
public:
    // Caller supplies canonical DNS, pinned peer and parsed CA from a verified
    // policy bundle. Use fresh client config/context, and discard both on any
    // failure. Keep this object, config, CA and SSL alive for the attempt.
    TlsAttempt(LaunchLifetime &life, std::string canonicalDns, FixedPeer peer):
        lifetime(life), dns(canonicalDns), pin(peer) {}
    TlsAttempt(const TlsAttempt&)=delete;
    TlsAttempt& operator=(const TlsAttempt&)=delete;

    template<bool Enabled=false, class Clock>
    bool prepare(mbedtls_ssl_config &cfg, mbedtls_ssl_context &ssl,
                 mbedtls_x509_crt &trustedCa, Clock now, FixedPeer &approved) {
        approved={};
        if constexpr (!Enabled) return false;
        const auto start=now();
        UtcSpan span;
        if (!lifetime.claim(start,pin.deadlineMs,span) || !pin.port ||
            dns.empty() || dns.size()>253 || !trustedCa.raw.p || !trustedCa.raw.len)
            return false;
        for(char c:dns) if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='.')) return false;
        if (!checkedSeconds(span,verifier.clock.earliest,verifier.clock.latest)) return false;
        verifier.expectedDns=dns;
        if (!ramcert::configure<true>(cfg,verifier)) return false;
        mbedtls_ssl_conf_ca_chain(&cfg,&trustedCa,nullptr);
        if (mbedtls_ssl_setup(&ssl,&cfg) || mbedtls_ssl_set_hostname(&ssl,dns.c_str())) return false;
        const auto finish=now();
        if (finish<start || finish>=pin.deadlineMs) return false;
        approved=pin; // The dial and BIO must reuse this absolute deadline.
        return true;
    }
};
}
