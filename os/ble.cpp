// Narrow M5OS game link; this is the only direct consumer of NimBLE.
#include "../shim/m5os_ble.h"

#ifdef M5OS_NO_BLE
extern "C" int m5os_ble_start(int, const char *, const char *, const char *, uint32_t) { return M5OS_BLE_UNAVAILABLE; }
extern "C" int m5os_ble_stop(void) { return 0; }
extern "C" int m5os_ble_status(void) { return M5OS_BLE_UNAVAILABLE; }
extern "C" int m5os_ble_set_state(const void *, size_t) { return M5OS_BLE_UNAVAILABLE; }
extern "C" int m5os_ble_take_order(void *, size_t) { return M5OS_BLE_UNAVAILABLE; }
extern "C" int m5os_ble_send_order(const void *, size_t) { return M5OS_BLE_UNAVAILABLE; }
extern "C" int m5os_ble_take_state(void *, size_t) { return M5OS_BLE_UNAVAILABLE; }
#else
#include "ble_mailbox.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <esp_timer.h>
#include <host/ble_hs.h>
#include <host/ble_gap.h>
#include <host/ble_gatt.h>
#include <host/ble_sm.h>
#include <nimble/nimble_port.h>
#include <os/os_mbuf.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>

namespace {
portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
struct Lock {
    Lock() { portENTER_CRITICAL(&mux); }
    ~Lock() { portEXIT_CRITICAL(&mux); }
};
osble::Mailbox box;
ble_uuid_any_t service_id{}, order_id{}, state_id{};
ble_gatt_chr_def characteristics[3]{};
ble_gatt_svc_def services[2]{};
ble_npl_callout timer;
StaticSemaphore_t stopped_memory;
SemaphoreHandle_t stopped = nullptr;
bool running = false; // main-task lifecycle only
bool host_ready = false; // host callbacks only
bool dialing = false, pending = false;
uint16_t conn = BLE_HS_CONN_HANDLE_NONE, order_handle = 0, state_handle = 0;
uint8_t own_addr;
uint32_t code;
unsigned reject_count;
int64_t retry_after;
int64_t last_read, connected_at;
constexpr int64_t poll_us = 250000;

bool active() { Lock guard; return box.status > M5OS_BLE_OFF; }
bool peripheral() { Lock guard; return box.role == M5OS_BLE_DISPLAY; }
void status(int value) {
    Lock guard;
    if (box.status > M5OS_BLE_OFF) box.status = value;
}
bool secure(uint16_t id) {
    ble_gap_conn_desc desc{};
    return ble_gap_conn_find(id, &desc) == 0 && desc.sec_state.encrypted && desc.sec_state.authenticated;
}
void clear_link() {
    dialing = pending = false;
    conn = BLE_HS_CONN_HANDLE_NONE;
    order_handle = state_handle = 0;
    Lock guard;
    box.drop_peer();
    if (box.status > M5OS_BLE_OFF) box.status = M5OS_BLE_CONNECTING;
}
void bad_peer(uint16_t id) {
    if (reject_count < 5) ++reject_count;
    retry_after = esp_timer_get_time() + (2000000LL << reject_count);
    ble_gap_terminate(id, BLE_ERR_REM_USER_CONN_TERM);
}
bool read_mbuf(os_mbuf *om, osble::Packet &p) {
    if (!om) return false;
    auto len = OS_MBUF_PKTLEN(om);
    if (len == 0 || len > M5OS_BLE_PACKET_MAX || os_mbuf_copydata(om, 0, len, p.data)) return false;
    p.len = len;
    return true;
}
int server_access(uint16_t id, uint16_t, ble_gatt_access_ctxt *context, void *) {
    if (id != conn || !secure(id)) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
    if (context->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        osble::Packet p;
        if (!read_mbuf(context->om, p)) return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        Lock guard;
        if (box.status != M5OS_BLE_READY) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN;
        return box.enqueue(p.data, p.len) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (context->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        osble::Packet p;
        { Lock guard; if (box.status != M5OS_BLE_READY) return BLE_ATT_ERR_INSUFFICIENT_AUTHEN; p = box.state; }
        return p.len && os_mbuf_append(context->om, p.data, p.len) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}
int read_state(uint16_t id, const ble_gatt_error *err, ble_gatt_attr *attr, void *) {
    if (id != conn) return 0;
    pending = false;
    if (!err->status && attr && secure(id)) {
        osble::Packet p;
        if (read_mbuf(attr->om, p)) {
            Lock guard;
            if (box.status == M5OS_BLE_READY) box.latest = p;
        }
    }
    return 0;
}
int wrote_order(uint16_t id, const ble_gatt_error *, ble_gatt_attr *, void *) {
    if (id == conn) pending = false;
    return 0;
}
int found_chr(uint16_t id, const ble_gatt_error *err, const ble_gatt_chr *chr, void *) {
    if (id != conn || !active()) return 0;
    if (!err->status && chr) {
        if (ble_uuid_cmp(&chr->uuid.u, &order_id.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_WRITE)) order_handle = chr->val_handle;
        if (ble_uuid_cmp(&chr->uuid.u, &state_id.u) == 0 && (chr->properties & BLE_GATT_CHR_PROP_READ)) state_handle = chr->val_handle;
    } else if (err->status == BLE_HS_EDONE && order_handle && state_handle && secure(id)) {
        status(M5OS_BLE_READY);
        reject_count = 0;
    } else {
        bad_peer(id);
    }
    return 0;
}
uint16_t first_handle, last_handle;
int found_service(uint16_t id, const ble_gatt_error *err, const ble_gatt_svc *svc, void *) {
    if (id != conn || !active()) return 0;
    if (!err->status && svc) {
        first_handle = svc->start_handle;
        last_handle = svc->end_handle;
    } else if (err->status == BLE_HS_EDONE && first_handle && secure(id)) {
        if (ble_gattc_disc_all_chrs(id, first_handle, last_handle, found_chr, nullptr)) bad_peer(id);
    } else {
        bad_peer(id);
    }
    return 0;
}
int gap_event(ble_gap_event *ev, void *) {
    if (!active()) return 0;
    switch (ev->type) {
    case BLE_GAP_EVENT_DISC: {
        if (dialing || conn != BLE_HS_CONN_HANDLE_NONE) break;
        ble_hs_adv_fields fields{};
        if (ble_hs_adv_parse_fields(&fields, ev->disc.data, ev->disc.length_data)) break;
        for (int i=0; i<fields.num_uuids128; ++i) {
            if (ble_uuid_cmp(&fields.uuids128[i].u, &service_id.u)) continue;
            auto peer = ev->disc.addr;
            if (!ble_gap_disc_cancel() && !ble_gap_connect(own_addr, &peer, 8000, nullptr, gap_event, nullptr)) dialing = true;
            break;
        }
        break;
    }
    case BLE_GAP_EVENT_CONNECT:
        dialing = false;
        if (ev->connect.status != 0) { clear_link(); retry_after=esp_timer_get_time()+1000000; break; }
        if (conn != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(ev->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM); break;
        }
        conn = ev->connect.conn_handle;
        connected_at = esp_timer_get_time();
        if (!peripheral() && ble_gap_security_initiate(conn)) bad_peer(conn);
        break;
    case BLE_GAP_EVENT_PASSKEY_ACTION: {
        auto id=ev->passkey.conn_handle;
        if (id != conn) break;
        auto action=ev->passkey.params.action;
        auto expected=peripheral() ? BLE_SM_IOACT_DISP : BLE_SM_IOACT_INPUT;
        if (action != expected) { bad_peer(id); break; }
        ble_sm_io io{};
        io.action=action; io.passkey=code;
        if (ble_sm_inject_io(id, &io)) bad_peer(id);
        break;
    }
    case BLE_GAP_EVENT_ENC_CHANGE: {
        auto id=ev->enc_change.conn_handle;
        if (id != conn) break;
        if (ev->enc_change.status || !secure(id)) { bad_peer(id); break; }
        if (peripheral()) { status(M5OS_BLE_READY); reject_count=0; }
        else {
            first_handle=last_handle=0;
            if (ble_gattc_disc_svc_by_uuid(id,&service_id.u,found_service,nullptr)) bad_peer(id);
        }
        break;
    }
    case BLE_GAP_EVENT_DISCONNECT:
        if (ev->disconnect.conn.conn_handle == conn) clear_link();
        break;
    }
    return 0;
}
void tick(ble_npl_event *) {
    if (!active()) return;
    const int64_t now=esp_timer_get_time();
    if (host_ready && now >= retry_after) {
        if (conn == BLE_HS_CONN_HANDLE_NONE) {
            if (peripheral()) {
                if (!ble_gap_adv_active()) {
                    ble_gap_adv_params cfg{};
                    cfg.conn_mode=BLE_GAP_CONN_MODE_UND; cfg.disc_mode=BLE_GAP_DISC_MODE_GEN;
                    ble_gap_adv_start(own_addr, nullptr, BLE_HS_FOREVER, &cfg, gap_event, nullptr);
                }
            } else if (!dialing && !ble_gap_disc_active()) {
                ble_gap_disc_params cfg{};
                cfg.passive=1; cfg.filter_duplicates=1;
                ble_gap_disc(own_addr, 4000, &cfg, gap_event, nullptr);
            }
        } else if (m5os_ble_status() != M5OS_BLE_READY && now-connected_at > 15000000) {
            bad_peer(conn);
        } else if (!peripheral() && !pending && m5os_ble_status() == M5OS_BLE_READY && secure(conn)) {
            osble::Packet p;
            { Lock guard; p=box.outgoing; box.outgoing.clear(); }
            if (p.len) pending=ble_gattc_write_flat(conn,order_handle,p.data,p.len,wrote_order,nullptr) == 0;
            else if (now-last_read >= poll_us) {
                last_read=now;
                pending=ble_gattc_read(conn,state_handle,read_state,nullptr) == 0;
            }
        }
    }
    ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(100));
}
void on_sync() {
    ble_addr_t random_addr{};
    host_ready=ble_hs_id_gen_rnd(0,&random_addr) == 0
        && ble_hs_id_set_rnd(random_addr.val) == 0
        && ble_hs_id_infer_auto(0,&own_addr) == 0;
    if (!host_ready) { status(M5OS_BLE_UNAVAILABLE); return; }
    if (peripheral()) {
        ble_hs_adv_fields adv{};
        adv.flags=BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
        adv.uuids128=&service_id.u128; adv.num_uuids128=1; adv.uuids128_is_complete=1;
        host_ready=ble_gap_adv_set_fields(&adv) == 0;
        if (!host_ready) status(M5OS_BLE_UNAVAILABLE);
    }
}
void on_reset(int) { host_ready=false; clear_link(); }
void host_task(void *) {
    nimble_port_run();
    xSemaphoreGive(stopped);
    vTaskDelete(nullptr);
}
bool uuid(ble_uuid_any_t &out, const char *text) {
    return text && strnlen(text,37)==36 && ble_uuid_from_str(&out,text)==0 && out.u.type==BLE_UUID_TYPE_128;
}
}

extern "C" int m5os_ble_start(int role, const char *svc, const char *order, const char *state, uint32_t passkey) {
    if (running) return M5OS_BLE_BUSY;
    if ((role != M5OS_BLE_DISPLAY && role != M5OS_BLE_WATCH) || passkey < 100000 || passkey > 999999 ||
        !uuid(service_id, svc) || !uuid(order_id, order) || !uuid(state_id, state) ||
        !ble_uuid_cmp(&service_id.u, &order_id.u) || !ble_uuid_cmp(&service_id.u, &state_id.u)
        || !ble_uuid_cmp(&order_id.u, &state_id.u)) return M5OS_BLE_INVALID;

    stopped=xSemaphoreCreateBinaryStatic(&stopped_memory);
    if (!stopped || nimble_port_init() != ESP_OK) return M5OS_BLE_UNAVAILABLE;
    code=passkey;
    reject_count=0; retry_after=last_read=0;
    host_ready=false;
    clear_link();
    ble_hs_cfg.sync_cb=on_sync;
    ble_hs_cfg.reset_cb=on_reset;
    ble_hs_cfg.sm_io_cap=role == M5OS_BLE_DISPLAY ? BLE_HS_IO_DISPLAY_ONLY : BLE_HS_IO_KEYBOARD_ONLY;
    ble_hs_cfg.sm_bonding=0;
    ble_hs_cfg.sm_mitm=1;
    ble_hs_cfg.sm_sc=1;
    ble_hs_cfg.sm_sc_only=1;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    if (role == M5OS_BLE_DISPLAY) {
        characteristics[0]={};
        characteristics[0].uuid=&order_id.u;
        characteristics[0].access_cb=server_access;
        characteristics[0].flags=BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_WRITE_AUTHEN;
        characteristics[1]={};
        characteristics[1].uuid=&state_id.u;
        characteristics[1].access_cb=server_access;
        characteristics[1].flags=BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_READ_AUTHEN;
        services[0]={};
        services[0].type=BLE_GATT_SVC_TYPE_PRIMARY;
        services[0].uuid=&service_id.u;
        services[0].characteristics=characteristics;
        if (ble_gatts_count_cfg(services) || ble_gatts_add_svcs(services)) {
            nimble_port_deinit(); code=0; return M5OS_BLE_UNAVAILABLE;
        }
    }
    ble_npl_callout_init(&timer, nimble_port_get_dflt_eventq(), tick, nullptr);
    { Lock guard; box.role=role; box.status=M5OS_BLE_CONNECTING; }
    if (xTaskCreatePinnedToCore(host_task, "m5os_ble", CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE, nullptr, 5, nullptr,
                                CONFIG_BT_NIMBLE_PINNED_TO_CORE) != pdPASS) {
        ble_npl_callout_deinit(&timer);
        nimble_port_deinit();
        code=0;
        { Lock guard; box={}; }
        return M5OS_BLE_UNAVAILABLE;
    }
    running=true;
    ble_npl_callout_reset(&timer, ble_npl_time_ms_to_ticks32(100));
    return 0;
}
extern "C" int m5os_ble_stop(void) {
    if (!running) return 0;
    { Lock guard; box={}; }
    // Do not free the host while its task is still using the shared stack.
    // If the SDK rejects stop, keep the link disabled and let the app return
    // to the existing M5OS launcher reboot.
    if (nimble_port_stop() != 0 || xSemaphoreTake(stopped, pdMS_TO_TICKS(2500)) != pdTRUE) return M5OS_BLE_UNAVAILABLE;
    ble_npl_callout_stop(&timer);
    ble_npl_callout_deinit(&timer);
    if (nimble_port_deinit() != ESP_OK) return M5OS_BLE_UNAVAILABLE;
    running=false;
    code=0;
    return 0;
}
extern "C" int m5os_ble_status(void) {
    Lock guard;
    return box.status;
}
extern "C" int m5os_ble_set_state(const void *data, size_t len) {
    if (!osble::Packet::valid(data,len)) return M5OS_BLE_INVALID;
    Lock guard;
    if (box.role != M5OS_BLE_DISPLAY) return M5OS_BLE_UNAVAILABLE;
    box.state.set(data,len);
    return 0;
}
extern "C" int m5os_ble_take_order(void *out, size_t cap) {
    Lock guard;
    return box.role == M5OS_BLE_DISPLAY ? box.take_order(out,cap) : M5OS_BLE_UNAVAILABLE;
}
extern "C" int m5os_ble_send_order(const void *data, size_t len) {
    if (!osble::Packet::valid(data,len)) return M5OS_BLE_INVALID;
    Lock guard;
    if (box.role != M5OS_BLE_WATCH || box.status != M5OS_BLE_READY) return M5OS_BLE_UNAVAILABLE;
    if (box.outgoing.len) return M5OS_BLE_BUSY;
    box.outgoing.set(data,len);
    return 0;
}
extern "C" int m5os_ble_take_state(void *out, size_t cap) {
    Lock guard;
    return box.role == M5OS_BLE_WATCH ? box.latest.take(out,cap) : M5OS_BLE_UNAVAILABLE;
}

#endif // M5OS_NO_BLE
