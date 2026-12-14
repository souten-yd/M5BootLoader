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
