#include "../os/ram_trust_tls_prepare.h"
#include <cassert>

extern "C" bool compile_trust_tls_probe(ramtrust::TlsAttempt &attempt, mbedtls_ssl_config &cfg,
                                       mbedtls_ssl_context &ssl, mbedtls_x509_crt &ca,
                                       uint64_t clock, ramtrust::FixedPeer &out) {
    return attempt.prepare<true>(cfg,ssl,ca,[=]{return clock;},out);
}
int main() {
    using ramtrust::checkedSeconds;
    int32_t first,last;
    int64_t a,b;
    assert(checkedSeconds({2147483640,2147483647},first,last) && last==2147483647);
    assert(!checkedSeconds({2147483640,2147483648},first,last) && first==0 && last==0);
    assert(checkedSeconds({2147483640,2147483648},a,b) && b==2147483648);
    assert(!checkedSeconds({2147483641,2147483640},a,b));
}
