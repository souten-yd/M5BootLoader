#pragma once
#include "ram_entry.h"
#include <string_view>

namespace ramstarwake {
enum class Board { CoreS3, StopWatch };
enum class Status { Disabled, Identity, Abi, Radio, RamCapacity, Integrity, Loader, App };
struct Result { Status status; int loaderStatus=0; int appStatus=0; };
struct Pin { std::string_view board, marker, sha; size_t size; };
inline constexpr uint32_t requiredAbi=1;
inline constexpr size_t reservePsram=512*1024;
inline constexpr char id[]="starwake";
inline constexpr Pin Core{"cores3","M5OS-APP:1|starwake|cores3|",
  "28dda4683dd266d1fecb79cdabe23f4a4693d76abbea9f389b23cae6f4192727",13576};
inline constexpr Pin Watch{"stopwatch","M5OS-APP:1|starwake|stopwatch|",
  "0295c92b0819f58bd244b986def0d847da3e64f0934d1e61d71fc3b7bd91a2a8",12296};

inline bool exactMarker(const uint8_t *data,size_t len,std::string_view target) {
  // ELF32 little-endian Xtensa shared image; deep structural validation is the loader's job.
  if(len<52||data[0]!=0x7f||data[1]!='E'||data[2]!='L'||data[3]!='F'||
      data[4]!=1||data[5]!=1||data[16]!=3||data[17]!=0||data[18]!=94||data[19]!=0)return false;
  constexpr std::string_view prefix="M5OS-APP:";
  bool found=false;
  for(size_t i=0;i+prefix.size()<len;++i) {
    if(std::string_view(reinterpret_cast<const char *>(data+i),prefix.size())!=prefix)continue;
    if(found||i+target.size()>=len||data[i+target.size()]!=0||
        std::string_view(reinterpret_cast<const char *>(data+i),target.size())!=target)return false;
    found=true;
  }
  return found;
}

template<bool Enabled=false, Board BoardType=Board::StopWatch, class Ops>
Result run(const uint8_t *data,size_t len,std::string_view app,std::string_view target,Ops &ops) {
  if constexpr(!Enabled) return {Status::Disabled};
  else {
    constexpr const Pin &pin=BoardType==Board::CoreS3?Core:Watch;
    if(!data||(reinterpret_cast<uintptr_t>(data)&3)||app!=id||target!=pin.board||len!=pin.size)
      return {Status::Identity};
    if(ops.abi()!=requiredAbi)return {Status::Abi};
    if(!ops.radioOff())return {Status::Radio};
    // Verify pointer attributes & available memory before dereferencing the payload.
    if(!ops.psramOwned(data,len)||ops.maxPsramBlock()<reservePsram)return {Status::RamCapacity};
    if(!exactMarker(data,len,pin.marker))return {Status::Identity};
    if(!ops.verifiedSha(data,len,pin.sha))return {Status::Integrity};
    if(!ops.radioOff())return {Status::Radio};
    return ops.runExact(data,len,id,pin.board.data());
  }
}
}
