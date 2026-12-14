// Build-only ELF fixture. Do not run on an installed device; it never calls start.
#include "m5os_ble.h"
volatile int ble_fixture_result;
extern "C" __attribute__((visibility("default"))) void app_main() {
    uint8_t bytes[20]={};
    const int status=m5os_ble_status();
    if (status < 0) {
        // Emit relocations for the full ABI, even though this branch isn't executed.
        ble_fixture_result = m5os_ble_start(0, nullptr,nullptr,nullptr,0)
            + m5os_ble_set_state(bytes,sizeof bytes)
            + m5os_ble_take_order(bytes,sizeof bytes)
            + m5os_ble_send_order(bytes,sizeof bytes)
            + m5os_ble_take_state(bytes,sizeof bytes)
            + m5os_ble_stop();
    }
}
