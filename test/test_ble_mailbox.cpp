// Host transport fixture: no Bluetooth adapter needed.
#include "../os/ble_mailbox.h"
#include <cassert>

int main() {
    osble::Mailbox link;
    uint8_t packet[M5OS_BLE_PACKET_MAX]{0x11};
    uint8_t out[M5OS_BLE_PACKET_MAX]{};
    assert(link.status == M5OS_BLE_OFF);
    assert(!link.enqueue(nullptr, 1));
    assert(!link.enqueue(packet, 0));
    assert(!link.enqueue(packet, M5OS_BLE_PACKET_MAX + 1));
    for (int i=0; i<4; ++i) {
        packet[0]=i+1;
        assert(link.enqueue(packet, sizeof packet));
    }
    assert(!link.enqueue(packet, sizeof packet));
    assert(link.take_order(out, 2) == M5OS_BLE_INVALID);
    assert(link.take_order(out, sizeof out) == M5OS_BLE_PACKET_MAX && out[0]==1);
    packet[0]=5;
    assert(link.enqueue(packet, sizeof packet)); // queue wraps without reordering
    for (int i=2; i<=5; ++i) assert(link.take_order(out, sizeof out) == M5OS_BLE_PACKET_MAX && out[0]==i);
    assert(link.take_order(out, sizeof out)==0);

    link.state.set(packet, 18);
    link.latest.set(packet, 18);
    link.outgoing.set(packet, 11);
    link.enqueue(packet, 11);
    link.drop_peer();
    assert(link.state.len==18); // display's broadcast snapshot survives a peer change
    assert(link.outgoing.len==0 && link.latest.len==0 && link.count==0);
    assert(link.take_order(out, sizeof out)==0); // cannot apply an old watch command after reconnect
    assert(link.latest.take(out, sizeof out)==0);
    packet[0]=7; link.latest.set(packet, 18);
    packet[0]=8; link.latest.set(packet, 18);
    assert(link.latest.take(out, sizeof out)==18 && out[0]==8); // latest-only state
    assert(link.latest.take(out, sizeof out)==0);
}
