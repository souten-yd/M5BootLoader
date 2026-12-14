#include "ram_starwake.h"

#if defined(M5OS_ENABLE_REVIEWED_STARWAKE_OFFLINE) && M5OS_ENABLE_REVIEWED_STARWAKE_OFFLINE
// Explicitly select the reviewed hardware. An absent, unexpected or cross-built
// target must never promote another board to StopWatch by default.
#if !defined(M5OS_STARWAKE_TARGET) || (M5OS_STARWAKE_TARGET != 1 && M5OS_STARWAKE_TARGET != 2)
#error "M5OS_STARWAKE_TARGET must be explicit: 1=CoreS3, 2=StopWatch"
#elif (M5OS_STARWAKE_TARGET == 1 && !defined(BOARD_CORES3)) || (M5OS_STARWAKE_TARGET == 2 && defined(BOARD_CORES3))
#error "M5OS_STARWAKE_TARGET does not match the compiled hardware"
#endif
#include "elfrun.h"
#include <esp_heap_caps.h>
#include <esp_memory_utils.h>
#include <mbedtls/sha256.h>

// Vendor getters only, no initialization, storage or Bluetooth lifecycle calls.
// The S3 prebuilt SDK exposes the status getter as a 32-bit C ABI symbol but
// the public header hides the declaration in this no-BLE configuration.
// esp_bt_controller_status_t IDLE=0, INITED=1 and ENABLED=2.
extern "C" uint32_t esp_bt_controller_get_status(void) __attribute__((weak));
extern "C" int ble_hs_is_enabled(void) __attribute__((weak));
// Any #30 game BLE host is deliberately unsupported here, including stubs, until
// a separately audited teardown receipt is actually wired; OFF status is insufficient.
extern "C" int m5os_ble_start(int,const char *,const char *,const char *,uint32_t) __attribute__((weak));

namespace {
struct Ops {
  uint32_t abi(){return elfrun::residentAbiRevision;}
  bool radioOff() {
    return !m5os_ble_start && esp_bt_controller_get_status && ble_hs_is_enabled
      && esp_bt_controller_get_status()==0 && ble_hs_is_enabled()==0;
  }
  size_t maxPsramBlock(){return heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);}
  bool psramOwned(const uint8_t *data,size_t len) {
    // The internal host caller owns the whole allocation; this confirms its memory region.
    const auto u=reinterpret_cast<uintptr_t>(data);
    return u<=UINTPTR_MAX-(len-1)&&esp_ptr_external_ram(data)&&
      esp_ptr_external_ram(reinterpret_cast<const void *>(u+len-1));
  }
  bool verifiedSha(const uint8_t *data,size_t len,std::string_view expected) {
    unsigned char hash[32]{};
    if(mbedtls_sha256(data,len,hash,0)!=0)return false;
    constexpr char hex[]="0123456789abcdef";
    for(size_t i=0;i<sizeof(hash);++i)
      if(expected[2*i]!=hex[hash[i]>>4]||expected[2*i+1]!=hex[hash[i]&15])return false;
    return true;
  }
  ramstarwake::Result runExact(const uint8_t *data,size_t len,const char *id,const char *board) {
    if(elfrun::appRunning())return {ramstarwake::Status::Loader,-1,0};
    const auto result=elfrun::runReturning(data,len,id,board);
    return {result.returned?ramstarwake::Status::App:ramstarwake::Status::Loader,
            result.loader.rc,result.appCode};
  }
};
}
extern "C" ramstarwake::Result m5os_run_reviewed_starwake_offline(const uint8_t *data,size_t len) {
  Ops ops;
#if M5OS_STARWAKE_TARGET == 1
  return ramstarwake::run<true,ramstarwake::Board::CoreS3>(data,len,ramstarwake::id,ramstarwake::Core.board,ops);
#else
  return ramstarwake::run<true,ramstarwake::Board::StopWatch>(data,len,ramstarwake::id,ramstarwake::Watch.board,ops);
#endif
}
#endif
