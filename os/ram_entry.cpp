#include "ram_entry.h"

#if defined(M5OS_ENABLE_KOMUGI_RAM_ENTRY) && M5OS_ENABLE_KOMUGI_RAM_ENTRY && !defined(BOARD_CORES3)
#include "elfrun.h"
#include <esp_memory_utils.h>
#include <mbedtls/sha256.h>
#include <stdint.h>

namespace {
struct StopWatchOps {
  bool verifiedRam(const uint8_t *data,size_t len,std::string_view hex) {
    const auto base=reinterpret_cast<uintptr_t>(data);
    if (base>UINTPTR_MAX-(len-1) || !esp_ptr_external_ram(data) ||
        !esp_ptr_external_ram(reinterpret_cast<const void *>(base+len-1))) return false;
    unsigned char digest[32]{};
    if (mbedtls_sha256(data,len,digest,0)!=0) return false;
    constexpr char alphabet[]="0123456789abcdef";
    for (size_t i=0;i<sizeof(digest);++i)
      if (hex[2*i]!=alphabet[digest[i]>>4] || hex[2*i+1]!=alphabet[digest[i]&15]) return false;
    return true;
  }
  ramentry::Result runExact(const uint8_t *data,size_t len,const char *id,const char *board) {
    if (elfrun::appRunning()) return {ramentry::Code::Loader,-1,0};
    const auto r=elfrun::runReturning(data,len,id,board);
    return {r.returned?ramentry::Code::App:ramentry::Code::Loader,r.loader.rc,r.appCode};
  }
};
}
// Compile/link gate only; no caller in setup(), UI or serial, and no storage/restart.
// Caller must own the PSRAM allocation exclusively and tear it down on return.
extern "C" ramentry::Result m5os_reviewed_komugi_ram(const uint8_t *data,size_t len) {
  StopWatchOps ops;
  return ramentry::run<true>(data,len,ramentry::id,ramentry::board,ops);
}
#endif
