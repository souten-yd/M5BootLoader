// Separate SDK object only, no boot/UI/runtime caller.
#include "../os/ram_esp_tls_bio.h"
extern "C" bool compile_esp_bio_probe(int socket, mbedtls_ssl_context &ssl, unsigned char *out) {
    ramebio::Client client(socket,ssl);
    if(!client.adopt()) return false;
    return ramdl::download<true>(client,"fixture request only",out,3,client.monotonicMs()+1000);
}

#include "../os/ram_ipv4_dial.h"
extern "C" bool compile_esp_dial_probe(const std::array<uint8_t,4>& fixturePeer,
    uint16_t fixturePort, mbedtls_ssl_context &configuredFixture, unsigned char *out) {
    auto now=[](){return static_cast<uint64_t>(esp_timer_get_time()/1000);};
    const auto deadline=now()+1000;
    const int fd=ramdial::ipv4<true>(fixturePeer,fixturePort,now,deadline);
    if(fd<0) return false;
    ramebio::Client client(fd,configuredFixture);
    if(!client.adopt()) return false;
    return ramdl::download<true>(client,"fixture request only",out,3,deadline);
}
