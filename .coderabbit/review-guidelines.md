# Coding guidelines

Use this guide with [CONTRIBUTING.md](../CONTRIBUTING.md).
The implementation, `platformio.ini`, and CI workflow are the source of truth
when a dependency, board, or task changes.

## Architecture and message flow

- `src/main.cpp` initializes configuration, displays, network services, and
  managers, then starts their enabled FreeRTOS tasks.
- `ApplicationManager` coordinates application state through an `AppMessage`
  queue. `loop()` calls `processMessages()` to dispatch queued events.
- `NFCManager` detects and classifies tags, parses their contents, maintains
  tag snapshots, and processes queued writes through `NFCConnectionI`.
- Reader implementations are `HardwareNFCConnection` (PN5180),
  `HardwareNFCConnectionPN532`, and `HardwareNFCConnectionRC522`.
- `DisplayI` separates application display requests from LCD and TFT rendering.
- `SpoolmanManager` handles queued synchronization and weight deductions,
  UID lookups, and the spool picker cache where enabled.
- `HomeAssistantManager` handles MQTT and queued publications.
  `PrinterManager` polls an `IPrinterStrategy`; `PrusaLinkStrategy` implements
  the PrusaLink integration. `U1Manager` handles its integration on the loop.
- `DeductionManager` tracks pending deductions and write completion.

A normal scan produces `SPOOL_DETECTED`, `GENERIC_TAG_DETECTED`, or
`BLANK_TAG_DETECTED`. The application dispatcher updates displays and integration
state and can enqueue a Spoolman request. The worker returns `SPOOLMAN_SYNCED`
through the application queue. Writes are queued to `NFCManager`; enqueue success
must not be treated as proof that the tag write succeeded.

## Task ownership

| Execution context | Responsibility | Configured stack bytes |
| --- | --- | ---: |
| Arduino `loop()` | Application dispatch, web handlers, U1 tick, keypad polling | Framework managed |
| `NFCScanTask` | Normal reader I/O, scanning, queued writes | 8192 |
| `SpoolmanSync` | Queued Spoolman work and cache refresh | 10240 |
| `HATask` | MQTT service and queued publications | 10240 |
| `PrinterPoll` | Printer strategy polling | 6144 |
| `LCDTask` | Queued LCD screen updates | 2048 |
| `TFTTask` | Queued TFT rendering | 8192 |
| `LEDTask` | Status LED animation | 2048 |
| `OTATask` | On-demand firmware download | 24576 |

Task creation and stack sizes are defined in the respective manager sources
and headers. Optional tasks depend on configuration and successful startup.
`include/TaskUtils.h` preserves requested affinity on dual-core targets and uses
unpinned creation on single-core targets. Do not hardcode a core that is absent
on C3, C5, or C6.

Web handlers execute through `WebServerManager::handleClient()` in `loop()`.
They share the application dispatch context, but run concurrently with workers.
Keep handler work bounded and send operations to the owning worker where possible.
Do not move U1 state access into a worker without adding synchronization.

## Synchronization

- Use queue messages for application events and worker requests. Handle full
  queues and failed task creation; do not report work as accepted when it failed.
- `NFCManager::tagMutex` protects shared tag state and recent-spool snapshots.
  `completedMutex` protects completed write results. Use the snapshot APIs.
- NFC selection and deduplication state, including `selectedUidHex_` and
  `lastSeenUid`, belongs to the scan task. Keep normal reader I/O there.
  Reader diagnostic snapshots require scanning to be paused first.
- Keep tag-state critical work short. Existing write paths perform reader I/O
  with local buffers and lock for shared-state copies. Avoid recursive acquisition
  of the non-recursive tag mutex, including through getters called while locked.
- Serialize outbound HTTP using `g_httpMutex`; release it on every exit.
  Methods documented as requiring the caller's HTTP lock do not acquire it again.
- Preserve OTA exclusivity. The download path pauses scanning, drains HTTP work,
  holds the HTTP mutex through the TLS handshake, then releases it for streaming.
  Other HTTP work must respect `otaExclusive()`, including after taking the lock.
- Spool-cache refresh takes `spoolCacheMutex_` before the HTTP mutex.
  Do not reverse that order or hold it together with `cacheMutex_`.
- On `BOARD_SHARED_SPI` builds, preserve `SharedSPIBus::Guard` around bus access
  and check acquisition success. Its recursive mutex coordinates NFC and TFT.
- Preserve display queues, LED mutex/notification handling, and existing short
  critical sections. Single-task-owned state does not need an invented mutex;
  sharing that state with another task requires an explicit ownership change.

## Memory and flash

WROOM has no configured PSRAM. TFT, Wi-Fi, TLS, queues, and task stacks compete
for internal RAM. Do not assume a fixed amount of free heap at runtime.
`MemoryDiagnostics` reports free heap, minimum free heap, largest free blocks,
internal-memory figures, and task stack high-water marks.

The 240-pixel TFT path without PSRAM uses a temporary 240 x 32 x 2-byte strip
(15,360 bytes of pixel data); the landscape path uses 480 x 32 x 2 bytes
(30,720 bytes). Strips are freed after rendering. The PSRAM 240-pixel path can
hold a 240 x 240 x 2-byte framebuffer (115,200 bytes), with a strip fallback.
Do not replace strips with persistent internal-RAM framebuffers on WROOM.

Review new heap allocations, growing strings, JSON documents, and large local
buffers against the affected task's budget. Bound input sizes, handle allocation
failure, and measure heap and stack impact. Moving a large object onto a task's
stack is not automatically safer than a bounded heap allocation.

`platformio.ini` pins ArduinoJson 7.4.3. Use `JsonDocument`; the older
`StaticJsonDocument` and `DynamicJsonDocument` classes are deprecated.
The v7 document grows on the heap, so keep payloads bounded and check errors.
See the [ArduinoJson migration guide](https://arduinojson.org/v7/how-to/upgrade-from-v6/).
Preserve streaming Spoolman parsing rather than buffering entire spool lists.
The `lib/htcw_*` libraries are vendored dependencies of that streaming path.

`scripts/check_flash_budget.py` compares `firmware.bin` with the environment's
`app0` partition and fails above 97 percent by default. CI runs this for every
firmware environment. `partitions.csv` provides two `0x1E0000`-byte OTA slots;
`partitions_8mb.csv` provides two `0x300000`-byte slots for C5 and C6 DevKit builds;
`partitions_16mb_bambu.csv` provides two `0x600000`-byte slots for the Bambu direct mode build.
Physical flash capacity alone is not the application-image budget.

C3 uses the smaller slots and disables TFT, keypad, and the spool picker RAM
cache. Preserve its streaming fallback and check its actual binary size after
changes; do not infer current utilization from historical comments. Partition
changes also need an upgrade plan: existing devices cannot change their partition
table through the normal firmware OTA path.

## Build environments

The pioarduino platform is pinned in `platformio.ini` for Arduino-ESP32 3.x.
There are eight environments; keep board guards and CI aligned with all eight.

| Environment | Board / build distinction |
| --- | --- |
| `esp32dev` | ESP32-WROOM / DevKit |
| `esp32s3zero` | S3-Zero, 4 MB flash |
| `esp32s3devkitc` | S3 DevKitC, 16 MB flash, PSRAM enabled |
| `esp32s3devkitc_bambu` | Same board plus `SPOOLSENSE_BAMBU` (Bambu direct mode), own board id and partition table |
| `esp32c3` | C3 SuperMini, no TFT, keypad, or spool cache |
| `esp32c6` | C6 DevKitC, 8 MB flash, shared SPI, no keypad |
| `seeed_xiao_esp32c6` | XIAO C6, 4 MB flash, no TFT or keypad |
| `esp32c5` | C5 DevKitC, 8 MB flash, shared SPI, no keypad |

Board pins and SPI selection live in `include/BoardPins.h` and
`include/NfcSpiBus.h`. Honor `BOARD_NO_TFT`, `BOARD_NO_KEYPAD`, and
`BOARD_NO_SPOOL_CACHE` as well as runtime feature settings.
The C5 build runs `scripts/patch_lovyangfx_c5.py`; compilation alone does not
establish hardware support or RF reliability.

## Tag formats

Format libraries live in `lib/openprinttag`, `lib/opentag3d`, `lib/tigertag`,
and `lib/bambutag`. OpenSpool parsing currently lives in `src/OpenSpoolParser.*`.
Place new standalone format parsers in `lib/` and keep hardware orchestration
in `NFCManager`. Do not move existing files as incidental cleanup.

`TagKind` in `src/NFCTypes.h` distinguishes OpenPrintTag, generic UID tags,
OpenTag3D, TigerTag, BambuTag, OpenSpoolTag, blank tags, and unsupported tags.
Adding a format requires classification, parse dispatch, state/message mapping,
and any supported write handling in `NFCManager`, plus native parser tests.
Check all relevant `TagKind` consumers rather than adding only an enum value.

Validate lengths before reading, copying, or advancing through input. Respect
NDEF/CBOR limits, tag capacity, UID buffer size, byte order, and page/block size.
Preserve unknown bytes when patching an existing format. For writes, preserve
request IDs, raw-write slot ownership, selected-UID guards, and readback checks.
Do not assume every reader supports every tag protocol or write operation.

## Web pages and configuration

Readable page sources are PROGMEM strings in `src/*HTML.h`.
`src/SharedCSS.h` and `src/SharedJS.h` provide common styling and behavior,
including the spool picker. Keep navigation consistent across page headers.
`scripts/gen_gzip_assets.py` generates `src/gen/WebAssetsGz.h` at build time;
edit the readable headers and keep generated output out of source control.
Escape untrusted display values and handle API errors in both server and client.

Copy `include/UserConfig.example.h` to the ignored `include/UserConfig.h` for
local compiled defaults. Treat `UserConfig.h` as secret and never commit it.
Use placeholders in tracked examples, logs, documentation, and test fixtures.
`ConfigurationManager` loads compiled defaults before applying saved NVS values
per key. Runtime configuration belongs in that configuration layer; board-specific
compile-time exclusions still apply. CI builds from the example configuration.

## Validation and releases

Run `make -C test/native test` for host-side checks. Its Makefile uses C++17 for
C++ tests and C11 for C parsers, with native platform and FreeRTOS stubs.
Coverage includes parsers, printer behavior, deduction tracking, write guards,
raw-write ownership, NDEF bounds, spool-cache JSON, diagnostics, and display layout.
Do not change an assertion merely to make a regression pass.

Build an affected target with `pio run -e <environment>` and all eight with
`pio run`. After building, run `python3 scripts/check_flash_budget.py <environment>`.
Native tests and compilation do not establish NFC timing, wiring, actual task
scheduling, display behavior, or successful OTA on hardware. Report exactly what
ran, its result, and what still needs physical validation.

Develop on a feature branch from `dev`; feature PRs target `dev`.
Change `FIRMWARE_VERSION` in `platformio.ini` and `CHANGELOG.md` only when cutting
a release. Feature and fix PRs leave both alone. Do not add an `[Unreleased]`
section or rewrite an entry for an already shipped release.
Keep public comments and documentation factual, concise, and focused on behavior.
