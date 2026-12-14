#pragma once
#include "fleet_pairing.h"

#ifdef M5OS_FLEET_USB_ENABLE
namespace fleet {
// Local fuse identity, not a variable network interface address.
bool own_mac(Mac &out);
// Empty NVS is a valid unprovisioned record. Malformed/unknown blobs fail closed.
bool load(const Mac &local, Record &out);
bool save(const Mac &local, const Record &record);
// Physical USB shell only. Returns true if the line was recognized; replies are redacted.
bool serial(View line);
}
#endif
