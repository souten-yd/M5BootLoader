// Pure seam: no wall clock, socket, persistent storage, or firmware caller.
#pragma once
#include <cstdint>
namespace ramtrust {
struct UtcSpan { uint64_t earliest=0, latest=0; };
struct VerifiedProfile {
    UtcSpan received; // trusted signer uncertainty + response age already included
    uint64_t receiptMs=0;
    uint64_t expiresMs=0; // monotonic, admitted from signed profile
};
// Claim exactly once, even on failure. The owner must instantiate this only
// after pinned signature, nonce, board and origin have been verified.
class LaunchLifetime {
    const VerifiedProfile profile;
    bool used=false;
public:
    explicit LaunchLifetime(VerifiedProfile p):profile(p) {}
    LaunchLifetime(const LaunchLifetime&)=delete;
    LaunchLifetime& operator=(const LaunchLifetime&)=delete;
    bool claim(uint64_t now, uint64_t deadline, UtcSpan &out) {
        out={};
        if (used) return false;
        used=true;
        constexpr uint64_t minUtc=1700000000, endUtc=4102444800;
        const auto w=profile.received;
        if(w.earliest<minUtc||w.latest>=endUtc||w.earliest>w.latest||
           now<profile.receiptMs||deadline<=now||deadline-now>15000||
           deadline>=profile.expiresMs||deadline-profile.receiptMs>30000)
            return false;
        const uint64_t lower=w.earliest+(now-profile.receiptMs)/1000;
        const uint64_t upper=w.latest+(deadline-profile.receiptMs+999)/1000;
        if(upper>=endUtc||upper-lower>30) return false;
        out={lower,upper};
        return true;
    }
};
}
