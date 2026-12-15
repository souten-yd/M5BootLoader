// Separate SDK object only, no boot/UI/runtime caller.
#include "../os/ram_esp_tls_bio.h"
extern "C" bool compile_esp_bio_probe(int socket, mbedtls_ssl_context &ssl, unsigned char *out) {
    ramebio::Client client(socket,ssl);
    if(!client.adopt()) return false;
    return ramdl::download<true>(client,"fixture request only",out,3,client.monotonicMs()+1000);
}
