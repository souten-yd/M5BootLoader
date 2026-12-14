#pragma once
#include "../shim/m5os_ble.h"
#include <cstring>

namespace osble {
struct Packet {
    uint8_t len = 0;
    uint8_t data[M5OS_BLE_PACKET_MAX]{};
    static bool valid(const void *src, size_t n) {
        return src && n > 0 && n <= M5OS_BLE_PACKET_MAX;
    }
    void set(const void *src, size_t n) {
        std::memcpy(data, src, n);
        len = static_cast<uint8_t>(n);
    }
    int take(void *out, size_t cap) {
        if (!out || cap == 0) return M5OS_BLE_INVALID;
        if (len > cap) return M5OS_BLE_INVALID;
        auto n = len;
        if (n) std::memcpy(out, data, n);
        clear();
        return n;
    }
    void clear() { len = 0; std::memset(data, 0, sizeof(data)); }
};

struct Mailbox {
    int role = 0;
    int status = M5OS_BLE_OFF;
    static constexpr size_t queue_capacity = 4;
    Packet state, outgoing, latest;
    Packet orders[queue_capacity];
    size_t first = 0, count = 0;
    void drop_peer() {
        outgoing.clear();
        latest.clear();
        for (auto &order : orders) order.clear();
        first = count = 0;
    }
    bool enqueue(const void *data, size_t n) {
        if (!Packet::valid(data, n) || count == queue_capacity) return false;
        orders[(first + count) % queue_capacity].set(data, n);
        ++count;
        return true;
    }
    int take_order(void *data, size_t n) {
        if (!data || n == 0) return M5OS_BLE_INVALID;
        if (!count) return 0;
        int result = orders[first].take(data, n);
        if (result > 0) { first = (first+1)%queue_capacity; --count; }
        return result;
    }
};
}
