#include "fleet_sealed_stage.h"
#if defined(M5OS_FLEET_SEALED_STAGE_EXPERIMENT)
#include <mbedtls/ecdh.h>
#include <mbedtls/gcm.h>
#include <mbedtls/hkdf.h>
#include <mbedtls/platform_util.h>

namespace fleet {
namespace {
constexpr char domain[] = "ControlDeck/M5OS fleet USB sealed stage/v1";
constexpr char info[] = "ControlDeck/M5OS fleet USB AES-256-GCM stage key/v1";
template <class T> void wipe(T &value) { mbedtls_platform_zeroize(&value, sizeof(value)); }
bool transcript(const StageContext &c, std::array<uint8_t,400> &bytes, size_t &n) {
    std::array<uint8_t,16> id{};
    if (!exact_hex(c.device_id,id) || !nonzero(c.mac) || !nonzero(c.host_nonce) || !nonzero(c.device_nonce)
        || c.usb_serial.empty() || c.usb_serial.size()>96
        || c.host_ephemeral[0]!=4 || c.device_ephemeral[0]!=4 || c.host_ephemeral==c.device_ephemeral) return false;
    for (unsigned char ch : c.usb_serial) if (ch<33 || ch>126) return false;
    const auto board=c.role==Role::display ? View("cores3") : c.role==Role::watch ? View("stopwatch") : View{};
    if (board.empty()) return false;
    const auto add=[&](const auto &field) {
        bytes[n++]=field.size();
        for (unsigned char ch : field) bytes[n++]=ch;
    };
    for (unsigned char ch : domain) bytes[n++]=ch; // includes terminating NUL
    add(c.device_id);
    add(c.usb_serial);
    add(board);
    add(c.mac);
    add(c.host_nonce);
    add(c.device_nonce);
    add(c.host_ephemeral);
    add(c.device_ephemeral);
    return true;
}
}

bool open_stage(const StageContext &c, Scalar &ephemeral, View envelope,
                int (*rng)(void *, unsigned char *, size_t), void *rng_ctx,
                Command &out) {
    wipe(out);
    Scalar priv=ephemeral;
    wipe(ephemeral);
    std::array<uint8_t,400> msg{};
    size_t msg_size=0;
    if (!rng || !nonzero(priv) || !transcript(c,msg,msg_size) || envelope.size()<=28 || envelope.size()>188) {
        wipe(priv);
        return false;
    }
    std::array<uint8_t,32> hash{}, shared{}, key{};
    std::array<uint8_t,65> local_public{};
    std::array<uint8_t,160> plain{};
    const auto data=reinterpret_cast<const unsigned char *>(envelope.data());
    const auto length=envelope.size()-28;
    const auto md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_ecp_group group;
    mbedtls_ecp_point peer, own;
    mbedtls_mpi d, z;
    mbedtls_gcm_context gcm;
    mbedtls_ecp_group_init(&group); mbedtls_ecp_point_init(&peer); mbedtls_ecp_point_init(&own);
    mbedtls_mpi_init(&d); mbedtls_mpi_init(&z); mbedtls_gcm_init(&gcm);
    size_t own_len=0;
    const bool opened=md
        && !mbedtls_md(md,msg.data(),msg_size,hash.data())
        && !mbedtls_ecp_group_load(&group,MBEDTLS_ECP_DP_SECP256R1)
        && !mbedtls_mpi_read_binary(&d,priv.data(),priv.size())
        && !mbedtls_ecp_check_privkey(&group,&d)
        && !mbedtls_ecp_mul(&group,&own,&d,&group.G,rng,rng_ctx)
        && !mbedtls_ecp_point_write_binary(&group,&own,MBEDTLS_ECP_PF_UNCOMPRESSED,
                                           &own_len,local_public.data(),local_public.size())
        && own_len==c.device_ephemeral.size() && local_public==c.device_ephemeral
        && !mbedtls_ecp_point_read_binary(&group,&peer,c.host_ephemeral.data(),c.host_ephemeral.size())
        && !mbedtls_ecp_check_pubkey(&group,&peer)
        && !mbedtls_ecdh_compute_shared(&group,&z,&peer,&d,rng,rng_ctx)
        && !mbedtls_mpi_write_binary(&z,shared.data(),shared.size())
        && !mbedtls_hkdf(md,hash.data(),hash.size(),shared.data(),shared.size(),
                         reinterpret_cast<const unsigned char *>(info),sizeof(info)-1,key.data(),key.size())
        && !mbedtls_gcm_setkey(&gcm,MBEDTLS_CIPHER_ID_AES,key.data(),256)
        && !mbedtls_gcm_auth_decrypt(&gcm,length,data,12,msg.data(),msg_size,
                                      data+12+length,16,data+12,plain.data());
    if (opened) {
        auto cmd=parse(View(reinterpret_cast<const char *>(plain.data()),length));
        if (cmd.op==Op::stage && cmd.role==c.role && cmd.target==c.mac) out=cmd;
        wipe(cmd);
    }
    wipe(priv); wipe(shared); wipe(key); wipe(plain);
    mbedtls_gcm_free(&gcm); mbedtls_mpi_free(&z); mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&own); mbedtls_ecp_point_free(&peer); mbedtls_ecp_group_free(&group);
    return out.op==Op::stage;
}
}
#endif
