// Unlinked RAM-only proof. No network, storage, wall clock, private key, or hardware caller.
#pragma once
#include "ram_trust_lifetime.h"
#include <algorithm>
#include <array>
#include <limits>
#include <string_view>

namespace ramtrust {
using Digest = std::array<uint8_t,32>;
using Signature = std::array<uint8_t,64>;
enum class Board : uint8_t { StopWatch=1, CoreS3=2 };

struct ProvisioningPin {
    Board board;
    Digest signerPublicKey; // Trusted input, never parsed from an incoming payload.
    Digest targetDigest; // Digest of configured exact host+port+IPv4+CA, computed by trusted caller.
};

class EnvelopeAdmission {
public:
    // M5RTC01! | board:u8 | nonce:32 | targetDigest:32 | earliest,latest,validForMs:u64 BE.
    using Body=std::array<uint8_t,97>;
    // Ed25519 verification of exact byte string with this pinned raw key.
    using Verify=bool(*)(const Digest&,const Body&,const Signature&);
private:
    const ProvisioningPin pin;
    const Digest nonce;
    const uint64_t sentMs;
    bool spent=false;

    static bool any(const Digest &value) {
        return std::any_of(value.begin(),value.end(),[](uint8_t b){return b!=0;});
    }
    static uint64_t read(const Body &body,size_t offset) {
        uint64_t n=0;
        for(size_t i=0;i<8;++i) n=(n<<8)|body[offset+i];
        return n;
    }
public:
    // The caller must create a fresh non-zero CSPRNG challenge and ensure a single
    // admission object owns it. Call synchronously; ownership must not be reset by a reply.
    EnvelopeAdmission(ProvisioningPin p,Digest challenge,uint64_t requestMs)
        :pin(p),nonce(challenge),sentMs(requestMs) {}
    EnvelopeAdmission(const EnvelopeAdmission&)=delete;
    EnvelopeAdmission& operator=(const EnvelopeAdmission&)=delete;

    template<bool Enabled=false>
    bool accept(const Body &body,const Signature &signature,uint64_t now,Verify verify,VerifiedProfile &out) {
        out={};
        if constexpr (!Enabled) return false;
        constexpr std::string_view magic="M5RTC01!";
        if (spent || !verify || !any(pin.signerPublicKey) || !any(pin.targetDigest) || !any(nonce) ||
            (pin.board!=Board::StopWatch && pin.board!=Board::CoreS3) ||
            now<sentMs || now-sentMs>3000 ||
            !std::equal(magic.begin(),magic.end(),body.begin()) ||
            body[8]!=static_cast<uint8_t>(pin.board) ||
            !std::equal(nonce.begin(),nonce.end(),body.begin()+9) ||
            !std::equal(pin.targetDigest.begin(),pin.targetDigest.end(),body.begin()+41)) return false;
        const auto earliest=read(body,73), latest=read(body,81), lease=read(body,89), rtt=now-sentMs;
        constexpr uint64_t minUtc=1700000000, endUtc=4102444800;
        if (earliest<minUtc || latest>=endUtc || earliest>latest || latest-earliest>3 ||
            lease<=rtt || lease>30000 || sentMs>std::numeric_limits<uint64_t>::max()-lease ||
            latest+(rtt+999)/1000>=endUtc) return false;
        if (!verify(pin.signerPublicKey,body,signature)) return false;
        spent=true;
        // At receipt the actual time could advance by at most the full RTT.
        // Expire relative to request, not receipt, to avoid extending the lease.
        out={{earliest,latest+(rtt+999)/1000},now,sentMs+lease};
        return true;
    }
};
}
