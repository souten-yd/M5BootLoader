#pragma once
#include <cstddef>
inline void mbedtls_platform_zeroize(void *ptr, std::size_t length) {
    auto *p=static_cast<volatile unsigned char *>(ptr);
    while (length--) *p++=0;
}
