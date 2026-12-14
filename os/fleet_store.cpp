#include "fleet_store.h"
#ifdef M5OS_FLEET_USB_ENABLE
#include <Arduino.h>
#include <esp_mac.h>
#include <nvs.h>
#include <mbedtls/platform_util.h>

namespace fleet {
namespace {
constexpr char ns[]="cdfleet";
constexpr char key[]="pair1";
#if defined(BOARD_CORES3)
constexpr char board[]="cores3";
constexpr Role local_role=Role::display;
#else
constexpr char board[]="stopwatch";
constexpr Role local_role=Role::watch;
#endif
const char *name(Code code) {
    switch (code) {
    case Code::ok: return "ok";
    case Code::unchanged: return "unchanged";
    case Code::invalid: return "invalid";
    case Code::wrong_device: return "wrong_device";
    case Code::wrong_role: return "wrong_role";
    case Code::stale: return "stale";
    case Code::mismatch: return "mismatch";
    case Code::reused_key: return "reused_key";
    }
    return "invalid";
}
void result(const char *status, const Record &r) {
    // Never send the blob, key, group identifier or MAC back through diagnostics.
    Serial.printf("fleet v=1 board=%s %s active=%lu staged=%lu floor=%lu\n",board,status,
                  (unsigned long)r.active.gen,(unsigned long)r.staged.gen,(unsigned long)r.floor);
}
}
bool own_mac(Mac &out) {
    return esp_efuse_mac_get_default(out.data())==ESP_OK && nonzero(out);
}
bool load(const Mac &local, Record &out) {
    out={};
    nvs_handle_t handle{};
    auto err=nvs_open(ns,NVS_READONLY,&handle);
    if (err==ESP_ERR_NVS_NOT_FOUND) return true;
    if (err!=ESP_OK) return false;
    Blob blob{};
    size_t len=blob.size();
    err=nvs_get_blob(handle,key,blob.data(),&len);
    nvs_close(handle);
    if (err==ESP_ERR_NVS_NOT_FOUND) return true;
    bool ok=err==ESP_OK && len==blob.size() && decode(blob,local,out);
    mbedtls_platform_zeroize(blob.data(),blob.size());
    return ok;
}
bool save(const Mac &local, const Record &record) {
    if (!valid(record,local)) return false;
    nvs_handle_t handle{};
    if (nvs_open(ns,NVS_READWRITE,&handle)!=ESP_OK) return false;
    auto blob=encode(record,local);
    bool ok=nvs_set_blob(handle,key,blob.data(),blob.size())==ESP_OK && nvs_commit(handle)==ESP_OK;
    nvs_close(handle);
    mbedtls_platform_zeroize(blob.data(),blob.size());
    return ok;
}
bool serial(View line) {
    if (line!="fleet" && line.substr(0,6)!="fleet ") return false;
    Mac local{};
    Record stored{};
    auto cmd=parse(line);
    if (cmd.op==Op::invalid) {
        result("invalid",stored);
    } else if (!own_mac(local) || !load(local,stored)) {
        result("storage_error",{});
    } else if (cmd.op==Op::status) {
        result("ok",stored);
    } else {
        auto code=apply(cmd,local,local_role,stored);
        if (code==Code::ok && !save(local,stored)) result("storage_error",{});
        else result(name(code),stored);
    }
    mbedtls_platform_zeroize(&cmd,sizeof(cmd));
    mbedtls_platform_zeroize(&stored,sizeof(stored));
    return true;
}
} // namespace fleet
#endif
