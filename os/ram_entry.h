// Explicit entry for one offline-reviewed StopWatch binary. No store/ledger APIs.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ramentry {
enum class Code { Disabled, Identity, Integrity, Loader, App };
struct Result { Code code; int loaderStatus; int appStatus; };
inline constexpr std::string_view id="komugiram", board="stopwatch";
inline constexpr std::string_view sha="af4b202cfe6a04087092480b315b5dc63993081594aebe6867ea00beeef2c78e";
inline constexpr size_t size=11308;

template<bool Enabled=false, class Ops>
Result run(const uint8_t *data, size_t len, std::string_view app, std::string_view target, Ops &ops) {
  if constexpr (!Enabled) {
    return {Code::Disabled,0,0};
  } else {
    if (!data || (reinterpret_cast<uintptr_t>(data)&3) || len!=size || app!=id || target!=board)
      return {Code::Identity,0,0};
    if (!ops.verifiedRam(data,len,sha)) return {Code::Integrity,0,0};
    // runExact returns only when entry and finalization have returned to this task.
    return ops.runExact(data,len,id.data(),board.data());
  }
}
}
