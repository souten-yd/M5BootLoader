// Default-off installless launch policy. No filesystem or network implementation.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace ramlaunch {
enum class Status { Disabled, Policy, Route, Capacity, Transport, Integrity, Close, Runner, Ok };

struct Asset {
  std::string_view id, board, sha, path;
  size_t size;
};
struct LocalPin {
  std::string_view id, board, sha;
  size_t size;
};
struct Transfer {
  bool trustedTls = false;
  bool redirected = false;
  bool identityEncoding = false;
  int status = 0;
  size_t declared = 0, received = 0;
};

inline bool validId(std::string_view id) {
  if (id.empty() || id.size()>12) return false;
  for (char c:id) if (!(c>='a'&&c<='z') && !(c>='0'&&c<='9') && c!='-' && c!='_') return false;
  return true;
}
inline bool validHash(std::string_view hash) {
  if (hash.size()!=64) return false;
  for (char c:hash) if (!(c>='0'&&c<='9') && !(c>='a'&&c<='f')) return false;
  return true;
}

// Ops must bind the configured HTTPS origin and its trust root, cap writes at
// the supplied buffer size, and close transport before execution. It must not
// persist anything. A LocalPin is bundled out-of-band, NEVER from a catalog.
template<bool Enabled=false, class Ops>
Status launchStopWatch(const Asset &a, const LocalPin &pin, Ops &ops) {
  if constexpr (!Enabled) {
    return Status::Disabled;
  } else {
    constexpr size_t cap=4U*1024*1024, reserve=512U*1024;
    if (!validId(a.id) || a.board!="stopwatch" || !validHash(a.sha) ||
        a.size<1024 || a.size>cap || a.id!=pin.id || a.board!=pin.board ||
        a.size!=pin.size || a.sha!=pin.sha || !ops.knownNoWritePin(pin)) return Status::Policy;
    const std::string path=std::string("/api/v1/companion/device/apps/")+std::string(a.id)
        +"/elf?board=stopwatch&sha256="+std::string(a.sha);
    if (a.path!=path) return Status::Route;
    if (ops.contiguousPsram()<a.size+reserve) return Status::Capacity;
    auto *bytes=ops.allocateRam(a.size);
    if (!bytes) return Status::Capacity;
    struct Release {
      Ops &ops;
      uint8_t *bytes;
      ~Release() { ops.releaseRam(bytes); }
    } release{ops,bytes};
    // closeTransport is required not to throw. A failed close never permits execution.
    struct Close {
      Ops &ops;
      bool pending=true;
      bool finish() { pending=false; return ops.closeTransport(); }
      ~Close() { if (pending) (void)ops.closeTransport(); }
    } close{ops};
    const Transfer t=ops.getExact(path,bytes,a.size);
    if (!close.finish()) return Status::Close;
    if (!t.trustedTls || t.redirected || !t.identityEncoding || t.status!=200 ||
        t.declared!=a.size || t.received!=a.size) return Status::Transport;
    if (!ops.verifySha(bytes,a.size,a.sha)) return Status::Integrity;
    // Do not wire untrusted native apps: a good hash authenticates bytes only.
    // Adapter must know the exact pinned binary's reviewed no-write runtime.
    if (!ops.runPinnedNoWrite(bytes,a.size,a.id,a.board)) return Status::Runner;
    return Status::Ok;
  }
}
} // namespace ramlaunch
