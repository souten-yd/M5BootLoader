// Host-only ABI for the OpenSSL-driven synthetic test.
#include "../os/ram_trust_envelope.h"
#include <algorithm>
using namespace ramtrust;
namespace {
using Fn=bool(*)(const uint8_t*,const uint8_t*,const uint8_t*);
Fn testVerifier=nullptr; // serialized host test only, not firmware
bool verify(const Digest& key,const EnvelopeAdmission::Body& body,const Signature& sig) {
    return testVerifier(key.data(),body.data(),sig.data());
}
}
extern "C" void* create_envelope(uint8_t board,const uint8_t* signer,const uint8_t* target,
                                 const uint8_t* nonce,uint64_t now) {
    ProvisioningPin pin{static_cast<Board>(board),{},{}};
    Digest n{};
    std::copy_n(signer,32,pin.signerPublicKey.begin());
    std::copy_n(target,32,pin.targetDigest.begin());
    std::copy_n(nonce,32,n.begin());
    return new EnvelopeAdmission(pin,n,now);
}
extern "C" bool accept_envelope(void* state,const uint8_t* data,const uint8_t* sig,uint64_t now,
                                bool enabled,Fn callback,uint64_t* profile) {
    testVerifier=callback;
    EnvelopeAdmission::Body body{};
    Signature signature{};
    std::copy_n(data,body.size(),body.begin());
    std::copy_n(sig,signature.size(),signature.begin());
    VerifiedProfile out;
    auto& admission=*static_cast<EnvelopeAdmission*>(state);
    bool ok=enabled?admission.accept<true>(body,signature,now,verify,out):
                    admission.accept(body,signature,now,verify,out);
    profile[0]=out.received.earliest; profile[1]=out.received.latest;
    profile[2]=out.receiptMs; profile[3]=out.expiresMs;
    return ok;
}
extern "C" void destroy_envelope(void* state) { delete static_cast<EnvelopeAdmission*>(state); }
