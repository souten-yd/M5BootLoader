# StopWatch: installless candidate (not enabled)
The candidate leaves the running OS, catalogue protocol and ordinary installation untouched.
The pure helper in `os/ramlaunch.h` compiles disabled even if no adapter exists. Its optional
execution is for one separately reviewed local pin (ID + StopWatch + byte count + digest).
A catalogue item never creates its own trusted pin. The adapter must confirm that its
exact artifact was built for a no-write runtime *before any download*. No adapter or
menu entry currently exists for arbitrary applications.

Supported future source: existing authenticated ControlDeck catalogue, exact relative
ELF route, a configured trusted HTTPS origin rooted in a verified CA, no redirects,
identity encoding with known exact length, full SHA verification before any code loads.
Never send the bearer to another origin and never install a frontend-specified URL.
The adapter must cap writes to the caller-owned PSRAM buffer, shut down the temporary
transport even after a failed read, verify bytes, own cleanup, and deallocate on return.
512 KiB is a conservative prototype RAM reserve, not validation for a full application’s
allocation profile, executable mapping, or stack. No image bytes are persisted.
The normal storage-install path is untouched and cannot become a fallback from the RAM action.

Before an optional UI route can become real:
- Implement and independently validate the scoped configured-origin TLS/paired-bearer
  adapter (CA and firmware clock/trust lifecycle), including bounded reads and guaranteed
  transport shutdown on failures; do not reuse any insecure transport variant.
- Define/review the exact native-app runtime contract. ELF markers and SHA identify bytes;
  they do not sandbox Xtensa code. A normal ELF can call existing OS exports or hardware
  and is not inherently prevented from writing flash/NVS or scheduling tasks. A fixed,
  audited no-import synthetic test is not approval of WatchCompanion or Chaos.
- Prove no storage mounts or writes, app task/resource close, and recovery to the OS home
  on success, network loss, rejection, or memory shortage. A native crash/hang needs
  separately verified recovery and boot-state ownership; the pure helper cannot enforce it.
- Integrate an opt-in catalogue UI action with explicit app and a clear error (no silent
  install), then verify on a target separately authorized for the OS change.

## Verified baseline and scope
The currently tested StopWatch M5OS 0.5.3 has no installless catalogue action:
`runInstall()` writes via `appstore::Writer` into its internal FFat and then
`osLaunch()` requests a restart. Do not use that route as an installless fallback.
For this candidate FFat must remain unmounted and unmodified, including no automatic
format, and the payload must be received and checked wholly in PSRAM. The QA test
does not flash or update the device.

Closing the one bounded executable download before running is not the same as
requiring an offline app. Tiny payload trials can turn Wi-Fi off, but a later large
game may use a separate, read-only, authenticated on-demand asset session. Such a
session needs its own scoped asset contract and teardown and cannot silently
install or cache to FFat; it is not implemented or validated here.

## Result-preserving compile gate (StopWatch, still disconnected)
The original ELF request API continues returning only the loader status. The new
`esp_elf_request_result()` writes the app's result separately, only after normal return.
`elfrun::runReturning()` calls the same relocation, constructors, and finalization logic
synchronously without calling any launcher, storage/ledger or reset entrypoint.
No menu, catalogue, USB command or OS setup path invokes this function.

A review build can link the exact `m5os_reviewed_komugi_ram` entry with
`-DM5OS_ENABLE_KOMUGI_RAM_ENTRY=1 -Wl,-u,m5os_reviewed_komugi_ram`. This admits only
the audited StopWatch Komugi artifact (11,308 B, SHA-256
`af4b202cfe6a04087092480b315b5dc63993081594aebe6867ea00beeef2c78e`)
from the caller-owned aligned PSRAM buffer; failed verification causes no relocation
or execution. Results 42/43/44/45 belong to the app, not the loader. The caller still
owns display recovery, allocation lifetime, exclusive execution, and crash recovery.
Do not flash this review build merely to obtain the entry, and do not treat this
single native allowlist as a sandbox or a general-purpose RAM app launcher.
