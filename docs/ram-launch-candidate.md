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
The returning path does not print the relocated entry address; ordinary startup still logs it.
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

## Starwake offline entry (separate compile/link experiment)
`m5os_run_reviewed_starwake_offline` is linked only in an explicit
`M5OS_ENABLE_REVIEWED_STARWAKE_OFFLINE` review image; no boot, USB, Wi-Fi,
catalogue or UI caller invokes it. The board is selected by the compiled OS,
not by untrusted caller arguments. The pinned offline artifacts from Starwake
`66ec60ab9f2542832cd2c89a4c3fef736e52fdd0` are:

| Board | ID | ELF bytes | SHA-256 |
| --- | --- | ---: | --- |
| CoreS3 | starwake | 13576 | 28dda4683dd266d1fecb79cdabe23f4a4693d76abbea9f389b23cae6f4192727 |
| StopWatch | starwake | 12296 | 0295c92b0819f58bd244b986def0d847da3e64f0934d1e61d71fc3b7bd91a2a8 |

The entry rejects missing radio status getters, an initialized Bluetooth
controller, enabled NimBLE host, **any linked #30 game BLE host/stub**, a board
or native ABI mismatch, nonaligned/non-PSRAM bytes, insufficient contiguous
memory, or a different marker/digest. It double-checks radio state immediately
before relocation. The getter ABI is verified against the ESP32-S3 SDK object:
the controller getter reads a status variable; the host getter null-checks its
host pointer. Neither initializes the radio. Their states are not used as
evidence of a successful #30 teardown; that integration remains disabled.
The build explicitly links only these getters with the offline entry:

```sh
PLATFORMIO_BUILD_FLAGS='-DM5OS_ENABLE_REVIEWED_STARWAKE_OFFLINE=1 -DM5OS_STARWAKE_TARGET=2 -Wl,-u,m5os_run_reviewed_starwake_offline -Wl,-u,esp_bt_controller_get_status -Wl,-u,ble_hs_is_enabled' \
   bash tools/build_os.sh stopwatch # use M5OS_STARWAKE_TARGET=1 with cores3
```

Flag value 0 or an undefined feature flag does not compile the entry. Opt-in
requires an explicit known target matching the compiled board; unknown targets
fail the build. The radio checks mean Bluetooth controller IDLE and NimBLE
disabled, not Wi-Fi disabled. An existing trusted Wi-Fi streaming transport may
bring bytes to PSRAM; the offline Starwake app never calls Wi-Fi itself.

The real artifact imports are compared with the OS export list for each board.
The trusted caller must own the aligned PSRAM allocation for the entire
execution and provide exclusion with other native/radio lifecycles. Pointer
checks show the memory region, not ownership. The 512 KiB contiguous reserve
is a conservative provisional gate, not a guarantee of sufficient runtime memory.
Failures return statuses; no FFat/SD/NVS, OTA, provisioning, reboot, or diagnostics
path is called. No download or token handling is added. These exact builds are
engineering review artifacts, not images for physical flashing; the native
applications and radios have not run in device QA.

## Source-only transport seam (still not linked to a device)
`os/ram_readonly_tls.h` is default-disabled, including when the reader and
client provide no platform APIs. It reads only the existing `cdwifi` and
`cdctl` fields through a caller's explicitly read-only adapter; unlike
`store::load`, it does not use the legacy namespace or migrate anything. A failed read clears
the previous Config; the owned password/bearer buffers are overwritten before
release. This does not guarantee clearing separate driver/allocator copies.
The configuration's URL is not a trust root. A separately supplied canonical
HTTPS origin must match it exactly. The caller must also provide a trusted
CA and verified current time; how those are supplied on a real device is
not decided here. No runtime provisioning or forced clock adjustment is added.

The transport client must check CA, hostname, certificate time and a finite
deadline before seeing the bearer, then accept only the exact pinned route,
HTTP 200, identity encoding, unambiguous length and a body that fits the
provided PSRAM span. An absolute 15-second budget and 8 KiB header cap are
passed to the adapter; it still must enforce both while blocked in I/O.
`launchStopWatch` closes the same transport before SHA/entry and on scope exit
if transfer throws, using the required non-throwing close operation. This seam
cannot verify a platform
TLS client or prevent a defective Client implementation from misusing memory.
The supported origin syntax here is lowercase DNS/IPv4 with optional port,
no path, trailing slash or explicit default port. DNS labels and numeric IPv4
are checked without normalizing aliases into the configured trust origin. An actual trust/time policy, Arduino adapter and
physical verification must be separately agreed and reviewed. The existing
insecure launcher HTTP client must not implement the adapter. No default or
opt-in firmware entry, API, or active network connection is added.

Host proof: `tests/ram_readonly_tls_host.cpp` with C++17, warnings-as-errors,
ASan and UBSan. The same header/fixture compiles to unlinked Xtensa objects
with the StopWatch and CoreS3 board defines; this is not a firmware link or
hardware test.

## Trusted time and nonblocking I/O: platform acceptance gate

For the current StopWatch, `clockKnown()` is a minimum-year check, not
evidence of validated time. `restoreClockFromRtc()` trusts a local RTC read,
and `syncTime()` uses ordinary SNTP or time from the existing unsecured
ControlDeck transport; the successful route also updates RTC and the ledger.
No existing pairing field provides an independently trusted CA or validated
clock. Do not call these routines for a no-write RAM transport, nor treat the
existing bearer or a catalogue hash as the server trust anchor.

A future scoped adapter needs independent CA + exact DNS origin, and trusted
current UTC bound to this session (for example, supplied out of band by an
approved authenticated local host). A pre-issued timestamp without freshness
is insufficient. Establish the time without the TLS request whose validation
depends on it, and do not set or write the board RTC or NVS for this path.
A pre-selected numeric peer can avoid resolving DNS in the critical interval,
but must not replace validation of the independently configured DNS SAN/SNI.
Use bounded nonblocking socket, TLS and HTTP operations against one monotonic
deadline including closure, finite header limits, no redirects, and no
cleartext fallback. SDK `esp_tls_conn_new_async` and read/write APIs are
available; those declarations alone do not demonstrate a fully bounded DNS,
handshake, application-I/O and close path or integration of external time into
certificate validation. An actual implementation must prove those properties
before adding a caller or a hardware test.

Run `python3 tests/ram_tls_trusted_time_host.py` on a Linux host with OpenSSL and memfd.
The generated synthetic CA/certificate/keys stay in anonymous memory descriptors;
no application configuration, credentials, certificates, or generated images
are written to a persistent store. It uses a temporary loopback TLS server,
numeric connection address, exact DNS
SAN and SNI, explicit `-attime`, and real OpenSSL validation. Wrong CA and DNS
name, and a certificate outside its validity at the supplied time, are
rejected. Missing/invalid trusted UTC is rejected before the socket is opened,
and a deliberately nonresponsive loopback handshake is killed within the
short host subprocess deadline. The test supplies no bearer or real endpoint.
It is a host control, not a trusted-time provider or MCU TLS/deadline evidence.

### Unlinked signed time admission experiment

`ram_trust_envelope.h` admits an exact fixed-size, domain-tagged synthetic Ed25519 envelope. The key is pinned outside the received body. The signed body binds the board, fresh challenge, target digest, UTC interval and a bounded lease. It has no socket, clock setter, files, device caller, provisioner, or fallback. One synchronous noncopyable owner can admit a valid reply once; this does **not** claim boot-wide replay safety if a caller reuses the nonce or creates multiple owners. Receipt time, expiry, and the conservative RTT adjustment use that owner's monotonic clock. An authorized issuer must timestamp the response to the nonce, not replay a signed clock sample. The proof rejects RTT above three seconds and begins expiry at the request, not receipt.

Before linking: define the canonical board-specific endpoint/CA digest and retain the exact same verified endpoint and CA through dial and TLS setup; prove independent signer-key provisioning, CSPRNG-and-one-owner boot lifetime, reliable delay bound, bounded embedded Ed25519 verification without network reads or persistence, and actual no-write execution on StopWatch. The Linux test generates temporary synthetic keys and uses OpenSSL for actual verification; it does not choose a production signer or change device pairing. No firmware or catalog delivery from this draft.

### 署名付き時刻から TLS までのホスト結合試験

合成の機器ID・接続先・CA証明書と一時 Ed25519 鍵を用意し、署名応答の
単回受付、単回の通信許可、同じ接続先による実TLS、受信サイズ・終端とSHAを
まとめて試験する。TLSは受付で得た時刻範囲の両端を検証する。試験の接続先は
ループバックのみで、端末の設定やシリアルは使わない。25件（TLS系12、
接続先差し替え6、署名・期限7）。後者13件はソケットを開く前に拒否し、
サーバーが通信を受けていないことも確認する。

最後の実行器はダミー。実機のペアリングからの公開鍵供給、失効、RAM上の
実行、内蔵ストレージに書かない性質を証明するものではなく、ファームウェアに
試験をリンクしない。
