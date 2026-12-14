#pragma once

// Candidate one-shot decoder. Not registered with UART, NVS, or the app ABI.
#include "fleet_pairing.h"

namespace fleet {
struct StageContext {
    View device_id; // 32 lowercase hex, from trusted USB registration
    View usb_serial; // ASCII 33..126, from device USB identity
    Role role;
    Mac mac;
    std::array<uint8_t,32> host_nonce;
    std::array<uint8_t,32> device_nonce;
    std::array<uint8_t,65> host_ephemeral;
    std::array<uint8_t,65> device_ephemeral;
};
using Scalar = std::array<uint8_t,32>;

// 12-byte IV || encrypted stage line || 16-byte GCM tag. Consumes and wipes
// the receiver's scalar on every return. Caller must never restore/reuse it.
// Only returns a parsed, authenticated stage command; performs no writes.
bool open_stage(const StageContext &, Scalar &ephemeral, View envelope,
                int (*rng)(void *, unsigned char *, size_t), void *rng_ctx,
                Command &out);
}
