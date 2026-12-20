// Compiles the real serial handler and NVS adapter; the serial terminal,
// fuse address and NVS transactions are deterministic host fixtures only.
#include <Arduino.h>
#include <esp_mac.h>
#include <nvs.h>
#include "../os/fleet_store.h"

#include <cassert>
#include <initializer_list>
#include <string>
#include <vector>

FakeSerial Serial;
namespace {
std::vector<uint8_t> durable, candidate;
unsigned opens=0, put_count=0, commits=0;
bool read_fail=false, set_fail=false, commit_fail=false;
constexpr auto local=fleet::Mac{0x02,0,0,0,0,0x01};
constexpr auto other=fleet::Mac{0x02,0,0,0,0,0x02};
const std::string own="020000000001", peer="020000000002";
const std::string id1="00112233445566778899aabbccddeeff", id2="ffeeddccbbaa99887766554433221100";
const std::string key1(64,'a'), key2(64,'b');
#ifdef BOARD_CORES3
constexpr const char *role="display";
constexpr const char *wrong_role="watch";
constexpr const char *board_name="cores3";
#else
constexpr const char *role="watch";
constexpr const char *wrong_role="display";
constexpr const char *board_name="stopwatch";
#endif
std::string stage(const std::string &target,const std::string &r,int gen,const std::string &id,const std::string &key) {
    return "fleet stage "+target+" "+r+" "+std::to_string(gen)+" "+id+" "+peer+" "+key;
}
std::string modify(const std::string &op,const std::string &target,int gen,const std::string &id) {
    return "fleet "+op+" "+target+" "+std::to_string(gen)+" "+id;
}
void reply(const std::string &command,const std::string &state) {
    Serial.last.clear();
    assert(fleet::serial(command));
    assert(Serial.last.find(std::string("fleet v=1 board=")+board_name+" "+state)!=std::string::npos);
    for (const auto &secret : {key1,key2,id1,id2,own,peer}) assert(Serial.last.find(secret)==std::string::npos);
}
}
int esp_efuse_mac_get_default(uint8_t *out) { std::memcpy(out,local.data(),local.size()); return ESP_OK; }
int nvs_open(const char *ns,int mode,nvs_handle_t *out) {
    assert(std::string(ns)=="cdfleet");
    ++opens;
    if (mode==NVS_READONLY && durable.empty()) return ESP_ERR_NVS_NOT_FOUND;
    *out=mode+1;
    return ESP_OK;
}
void nvs_close(nvs_handle_t) { candidate.clear(); }
int nvs_get_blob(nvs_handle_t handle,const char *name,void *out,size_t *len) {
    assert(handle==1 && std::string(name)=="pair1");
    if (read_fail) return 1;
    if (durable.empty()) return ESP_ERR_NVS_NOT_FOUND;
    if (*len<durable.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    *len=durable.size();
    std::memcpy(out,durable.data(),*len);
    return ESP_OK;
}
int nvs_set_blob(nvs_handle_t handle,const char *name,const void *data,size_t len) {
    assert(handle==2 && std::string(name)=="pair1" && len==fleet::Blob{}.size());
    ++put_count;
    if (set_fail) return 1;
    auto bytes=static_cast<const uint8_t *>(data);
    candidate.assign(bytes,bytes+len);
    return ESP_OK;
}
int nvs_commit(nvs_handle_t handle) {
    assert(handle==2 && !candidate.empty());
    if (commit_fail) return 1;
    ++commits;
    durable=candidate;
    return ESP_OK;
}

int main() {
    assert(!fleet::serial("prov status"));
    assert(opens==0);
    reply("fleet status", "ok active=0 staged=0 floor=0");
    const auto before=opens;
    reply("fleet "+std::string(180,'X'),"invalid");
    reply("fleet stage "+own+" "+role+" 0 "+id1+" "+peer+" "+key1,"invalid");
    reply("fleet stage "+own+" "+role+" 4294967296 "+id1+" "+peer+" "+key1,"invalid");
    reply(stage(own,role,1,id1,std::string(64,'0')),"invalid");
    assert(opens==before && put_count==0);
    reply(stage("020000000003",role,1,id1,key1),"wrong_device");
    reply(stage(own,wrong_role,1,id1,key1),"wrong_role");
    assert(put_count==0);

    reply(stage(own,role,1,id1,key1),"ok active=0 staged=1 floor=0");
    reply(stage(own,role,1,id1,key1),"unchanged active=0 staged=1 floor=0");
    assert(commits==1);
    reply(modify("commit",peer,1,id1),"wrong_device");
    reply(modify("commit",own,1,id2),"mismatch");
    reply(modify("commit",own,1,id1),"ok active=1 staged=0 floor=1");
    reply(modify("commit",own,1,id1),"unchanged active=1 staged=0 floor=1");

    reply(stage(own,role,2,id2,key1),"reused_key");
    reply(stage(own,role,2,id2,key2),"ok active=1 staged=2 floor=1");
    reply(stage(own,role,3,id2,key2),"reused_key");
    const auto old=durable;
    // An interrupted rekey protects the known active and pending snapshots.
    commit_fail=true;
    reply(modify("commit",own,2,id2),"storage_error");
    assert(durable==old);
    commit_fail=false;
    reply("fleet status","ok active=1 staged=2 floor=1");
    reply(modify("commit",own,2,id2),"ok active=2 staged=0 floor=2");
    reply(stage(own,role,1,id1,key1),"stale");
    reply(modify("commit",own,1,id1),"stale");
    reply(modify("clear",peer,2,id2),"wrong_device");
    reply(modify("clear",own,1,id1),"mismatch");
    reply(modify("clear",own,2,id2),"ok active=0 staged=0 floor=2");
    reply(modify("clear",own,2,id2),"unchanged");
    reply(stage(own,role,2,id2,key2),"stale");
    fleet::Record record{};
    assert(fleet::load(local,record) && fleet::empty(record.active) && fleet::empty(record.staged) && record.floor==2);
    assert(durable.size()==fleet::Blob{}.size());
    const fleet::Mac copy_target{0x02,0,0,0,0,0x99};
    assert(!fleet::load(copy_target,record)); // a copied blob must not become valid on a different board

    set_fail=true;
    reply(stage(own,role,3,id2,key1),"storage_error");
    set_fail=false; read_fail=true;
    reply(stage(own,role,3,id2,key1),"storage_error");
    read_fail=false;
    durable[3]=0xfe;
    reply("fleet status","storage_error");
    reply(stage(own,role,3,id2,key1),"storage_error");
}
