#pragma once
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* M5OS ELF ABI v1, one authenticated BLE game peer. Call from the app's main
 * task, not an interrupt. The radio is off until start; stop releases it.
 * UUIDs are canonical 128-bit strings (8-4-4-4-12). The display shows a fresh
 * random six-digit code that the watch user enters. Never hard-code a code. */
enum { M5OS_BLE_DISPLAY = 1, M5OS_BLE_WATCH = 2, M5OS_BLE_PACKET_MAX = 20 };
enum { M5OS_BLE_OFF = 0, M5OS_BLE_CONNECTING = 1, M5OS_BLE_READY = 2 };
enum { M5OS_BLE_INVALID = -1, M5OS_BLE_BUSY = -2, M5OS_BLE_UNAVAILABLE = -3 };

int m5os_ble_start(int role, const char *service_uuid, const char *order_uuid, const char *state_uuid, uint32_t passkey);
int m5os_ble_stop(void);
int m5os_ble_status(void);
/* Display: publish newest state; take one command (or 0 if no packet).
 * Watch: enqueue one acknowledged ATT write; take newest unread state.
 * A successful enqueue is not confirmation that the game accepted an order.
 * These operations have bounded storage and never wait on the radio. */
int m5os_ble_set_state(const void *data, size_t len);
int m5os_ble_take_order(void *out, size_t cap);
int m5os_ble_send_order(const void *data, size_t len);
int m5os_ble_take_state(void *out, size_t cap);

#ifdef __cplusplus
}
#endif
