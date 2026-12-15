// Compile this separately against exact StopWatch SDK; do not put in firmware.
#include "../os/ram_esp_cert_time.h"
#include <cassert>

extern "C" bool compile_esp_tls_probe(mbedtls_ssl_config &c,ramcert::Verification &v) {
    return ramcert::configure<true>(c,v);
}
int main() {
    mbedtls_x509_crt cert{};
    cert.valid_from={2024,1,1,0,0,0};
    cert.valid_to={2028,1,1,0,0,0};
    unsigned char dns[]="FIXTURE.verified.invalid", wild[]="*.verified.invalid";
    cert.subject_alt_names.buf={MBEDTLS_ASN1_CONTEXT_SPECIFIC|MBEDTLS_X509_SAN_DNS_NAME,sizeof(dns)-1,dns};
    ramcert::Verification v{{1800000000,1800000002},"fixture.verified.invalid"};
    uint32_t f=MBEDTLS_X509_BADCERT_FUTURE|MBEDTLS_X509_BADCERT_NOT_TRUSTED;
    assert(!ramcert::Verification::verify(&v,&cert,0,&f));
    assert(f==MBEDTLS_X509_BADCERT_NOT_TRUSTED);
    f=0;
    cert.subject_alt_names.buf.p=wild;
    cert.subject_alt_names.buf.len=sizeof(wild)-1;
    assert(!ramcert::Verification::verify(&v,&cert,0,&f));
    assert((f&MBEDTLS_X509_BADCERT_CN_MISMATCH)!=0);
    f=0;
    v.clock={0,0};
    assert(!ramcert::Verification::verify(&v,&cert,1,&f));
    assert((f&MBEDTLS_X509_BADCERT_OTHER)!=0);
    v.clock={1800000000,1800000040};
    assert(!v.clock.valid());
    v.clock={1800000000,1800000002};
    cert.valid_to={2025,12,1,0,0,0};
    assert(!ramcert::covered(v.clock,cert.valid_from,cert.valid_to));
}
