# Native title and resident ELF: source investigation

Status: **implemented for 2.0.0 and tested on a Mac; not yet accepted on a console.** The sections below are the research the design came from, kept as written. This first section says what was built from it, where the build differs, and what is still open.

## Implementation status (2.0.0)

Built and covered by host tests (`tests/test_host.sh`, `tests/test_unpack.sh`, `title/tests/run.sh`) and by Mac-rendered previews of every screen (`title/tools/preview.sh --list`):

- **The title.** `PPSA83626` "Debrid Manager" is a full-screen Vulkan title (RADV through the PS5_VKHomebrewUI kit) built natively on Apple Silicon by `title/tools/build-mac.sh`: a left rail with the services that are signed in (TorBox, Real-Debrid, Premiumize, AllDebrid), Downloads, Install and Settings, controller navigation, QR sign-in, sounds, and Reduce motion. The phone/browser UI is removed; the service has no page and is reachable only by the app on the console (`/` answers 404 like any other path that is not the API).
- **The split.** The title only draws and takes input. The service (`debrid-manager.elf`) keeps the queue, transfers, extraction, Stream Install, installs, provider requests, link refresh and credentials, and answers the title over loopback HTTP (`DM_PROTOCOL` 1, see `docs/TECHNICAL.md`). **Provider code stays in the service**: this is the compromise this document names (compile the resolution subset into the ELF and keep UI, discovery and presentation in the title), so unattended link refresh works with the title closed. A separate resolver ELF was not built.
- **Starting the service.** The title carries the service as `assets/debrid-manager.elf`, finds it through `GET /api/health`, sends it to the loader on port 9021 when it is absent or older, and treats a send without a health answer as a failure with a plain-language reason. Closing the title never stops the service.
- **Title updates by the service.** `src/titleupdate.c` downloads `PPSA83626.zip`, checks its SHA-256 and every entry, stages it (files the console executes, such as `eboot.bin` and the modules, are always installed 0755), waits for the title to close and swaps the folders by renaming (live to previous, staged to live), with rollback, a repair after a crash, a ShadowMountPlus rescan and a relaunch. The packaging (`tools/package_title.py`) and the service's checks are tested against each other.
- **Installing.** Finished downloads are classified and installed through ShadowMountPlus (packages, game folders and images, drive choice), with the console's own installer as the fallback for `.pkg` files, guards (room, already installed, older version, missing base, busy download), "Install automatically after download" and "Delete after successful installation" (only after a positive check, never on doubt).
- **Release.** `./build.sh title` builds the payload (with this app's Premiumize client ID, which only the payload carries), the title that carries it, and `build/PPSA83626.zip` with its `.sha256`.

Still to do on a console (nothing below has been run on hardware):

1. The title appears on the home screen through ShadowMountPlus and opens full-screen; RADV rendering, the frame rate, the pad, the sounds and the home-screen pictures (BC7 `pic0`/`pic1`/`pic2`) are as on the Mac previews.
2. From the title, the service starts through the loader on port 9021 and survives closing the title through the PS5 UI; reopening the title attaches to the same service.
3. Link refresh with the title closed: a resumed download and a Stream Install keep going.
4. A title update with the title closed: checksum and read-back, executable modes, ShadowMountPlus registration and the relaunch, rollback after a deliberately interrupted swap, and an older service replaced by a newer title.
5. Installing through ShadowMountPlus (a package, a folder, an image, the drive picker), the fallback through the console's own installer, and "Delete after successful installation" against the console's real records (the `app.db` name and columns and the `addcont` layout are taken from what ShadowMountPlus reads and are unconfirmed on firmware not tried).
6. Signing in to each service on the console, including Premiumize with this app's client ID.

## What existed before the title (the starting point of this research)

- `build.sh` builds `debrid-manager.elf`, a payload loaded through port 9021. `src/main.c` owns the HTTP service, download queue, stream installs, and process replacement. Its data is under `/data/debrid-manager` (`src/platform.c`).
- `src/tile.c` creates the existing `DBMG00001` Media tile under `/user/app`. Its `deeplinkUri` opens the web UI. The tile does not start the ELF, and this is not a native full-screen title.
- `src/app.h` already reserves `PPSA83626`, but the build produces no `PPSA83626/eboot.bin`, `sce_sys/param.json`, or title ZIP. A directory containing only the current ELF is not an installable native app.
- The ELF currently contains the provider clients, sign-in, credentials, and link resolution as well as downloads. `src/dl.c` and `src/stream.c` ask providers for fresh direct links on retries and after a service restart. That behavior is needed while the UI is closed.

## Evidence from neighboring projects

- PS5VR's native app streams its bundled `/app0/ps5vr-helper.elf` and `ps5vr-ble.elf` to the loopback ELF loader on port 9021 (`../PS5VR/app/src/vr_system.c`, `../PS5VR/app/src/app_handy_ble.cpp`). It keeps the loader socket open until the helper answers. The helper is an independent server process. This supports a native title starting a separate payload, subject to the loader being available.
- PS5VR's current BLE payload deliberately exits when its `hold` socket from the title closes (`../PS5VR/ble/main.c`). The earlier Bluetooth driver leak described by the user is consistent with process independence, but is not a safe lifecycle design for a downloader. The helper has no comparable title-close hold, illustrating that a payload can remain resident.
- RecompStore's `RecompStore-Installer.elf` installs a ZIP containing a real title folder, defaulting to `/data/homebrew/PPSA92000`, then asks ShadowMountPlus on port 10101 to scan and checks whether the title is on the home screen (`../RecompStore/app/payload/installer/installer.cpp`). Its title has `eboot.bin` and `sce_sys/param.json`; its full-screen UI uses RADV/Vulkan with a `VK_KHR_display` surface and DualSense pad input (`../RecompStore/app/src/porpoise_vk.cpp`, `porpoise_pad.cpp`).
- RecompStore's self-update is the reverse handoff: its title downloads and verifies an update, sends an installer ELF to port 9021, waits for `phase=waiting`, closes, and the installer waits for the title to leave before replacing files and reopening it (`../RecompStore/app/src/store_engine.cpp`, `../RecompStore/app/payload/installer/installer.cpp`). Its ZIP writer stages files and swaps `eboot.bin` last (`../RecompStore/app/src/store_zip.cpp`), but an interrupted multi-file swap is not fully atomic.

## Proposed process layout

```text
PS5 home screen
  PPSA83626 native title (eboot.bin, assets, provider UI/code)
    on launch: check local daemon health/version
    if absent: send bundled debrid-manager.elf to loader :9021
    talk to daemon over loopback IPC; display full-screen native UI
    on close: title exits; daemon and downloads continue

debrid-manager.elf (independent resident process)
  durable queue, transfers, extraction, Stream Install, state, logs
  provider link refresh needed for retries while title is absent
  title-package update coordinator

/data/debrid-manager       durable state and credentials
/data/homebrew/PPSA83626   versioned native title, installed via title ZIP
```

The title can use RecompStore's native rendering approach as a reference. Directly copying its GPL-3.0-or-later code requires a deliberate license decision; the source is not assumed to be a drop-in UI framework. The current web UI can remain a companion interface for phones, but it does not supply the requested native PS5 screen.

The title should first query a small daemon health/protocol endpoint. If the daemon is absent, it sends its bundled ELF to port 9021 and waits for a verified health response. A successful socket send alone is not proof that the payload started. If the loader is unavailable, the title must show a clear startup error. The daemon should keep the existing single-instance lock and graceful replacement path. It must not tie its lifetime to a title-held socket, and closing the title should not signal daemon shutdown. A console reboot still requires loader autostart or another explicit launch mechanism.

As built, the title follows these rules around the service (`core/daemon.cpp`, `core/worker.cpp`):

- It never sends its bundled ELF over a service that is newer, or while a newer one is still expected. It remembers the highest version it has seen. After the service installs an update and restarts itself, the title waits (30 s) for the service to come back and does not send its own ELF in that gap.
- A service that speaks another protocol than the title is not used. The title stops with a plain message that says both versions and asks for the newest release of both. An older service is still replaced.
- A separate heartbeat thread calls `GET /api/health` every two seconds, so the service keeps seeing the title as open while one of the title's own requests is slow.
- `GET /api/health` carries a boot id. When it changes, the service restarted: the title drops everything it held about jobs and installs (download history, speed graph, toasts, confirmations, the install watcher) and reads it again.
- Closing the title never waits for a request in flight: they are cut short, and the worker threads stop at once.
- Pictures that cannot be fetched or are too large are remembered as failed for a while instead of being asked for again on every frame (20 s when the service did not answer, 5 min when it refused them); decoding is capped (4096 px for artwork, 1024 px for icons).

## Provider boundary that needs resolution

*Resolved for 2.0.0: provider resolution stays in the service ELF (see the status section above).*

The requested ownership is provider code in the PPSA and background tasks in the ELF. Today that is coupled: queue entries retain provider identifiers or hoster links, and the ELF calls `tb_request_link`, `rd_unrestrict`, `pm_unlock`, or `pm_file_link` when a link expires. `src/stream.c` does the same for Stream Install. Moving all provider code into `eboot.bin` would make unattended retries and resumed streams fail after the title closes.

The compatible design is to package provider adapters **with the PPSA title**, while making their link-resolution capability callable by the resident ELF even when `eboot.bin` is not running. A versioned provider module loaded from the installed title is one candidate, but payload-side module loading and ABI compatibility are unverified. PS5_Vulkan has a module-loading diagnostic for a running title (`../PS5_Vulkan/src/diagnostics.cpp`); it does not prove that this payload can load a module from another title's package. A separately launched resolver process packaged in the title is another candidate; it would need its own lifetime/recovery rules while the original ELF remains the owner of the transfers. If neither mechanism is viable, compile the provider resolution subset into the ELF and keep provider UI, discovery, sign-in, and presentation in the PPSA; that is a compromise on literal code ownership. Pre-resolving one direct URL at enqueue time is insufficient because links expire and jobs resume after crashes/reboots.

Keep the IPC contract narrow: health/protocol version, durable job creation and status, pause/cancel, resolved-link request/response, and update status. Never expose provider credentials through a LAN endpoint. Decide how credential access and Real-Debrid renewal work across the process boundary before migration. Preserve `/data/debrid-manager` and the queue format or provide a verified migration.

## Recommended ownership

Use the separately packaged resolver as the initial design. It builds on the independent-payload pattern already present in PS5VR and avoids making custom shared-module loading a prerequisite. This is a source-supported design recommendation, not a console-tested implementation.

| Component | Distributed in | Owns | Lifetime |
| --- | --- | --- | --- |
| `eboot.bin` and native assets | PPSA83626 ZIP | Full-screen UI, provider browsing and account presentation | Ends when the title closes |
| Provider resolver ELF | PPSA83626 ZIP | Provider requests, token renewal, fresh download links | Remains available while background jobs need it |
| `debrid-manager.elf` | Independent payload release; compatible bootstrap copy in title | Queue, transfer scheduling, writes, extraction, installs, title updates | Independent of the native title |

Provider-specific code can be shared at build time between the UI and resolver, or all provider requests can pass through the resolver. The latter gives one process ownership of credential renewal and avoids concurrent token-file updates. Provider identifiers and job references remain durable in the downloader; resolved URLs are transient. A failed resolver must leave jobs recoverable and waiting for resolution, rather than cancelling them or silently reusing expired links. The downloader remains the only process writing transfer state and partial files.

This interprets “provider code sits in the PPSA” as package and release ownership: the resolver is shipped and updated with the native title. If the requirement instead means every provider instruction executes inside the foreground title process, unattended link refresh after that process exits cannot be satisfied. That distinction must remain explicit in implementation.

Store the resolver's runtime generation in durable application storage before use, so it does not depend on the title's `/app0` mount surviving title closure. Keep each active generation until its process exits. When installing a new title package, stage its resolver as a new generation, verify compatibility, and switch subsequent requests only after it reports ready. Existing transfers stay owned by the downloader throughout. A provider update may require renewed account consent; report that state instead of claiming every update is transparent.

## ELF-driven PPSA updates

The resident ELF can download a versioned `PPSA83626.zip`, validate its expected title ID, file list, sizes, checksum/signature, and minimum daemon protocol, then stage it outside the live title directory. It should defer replacement while PPSA83626 is running, install the staged title after the process has exited, verify installed bytes and executable modes, ask ShadowMountPlus to rescan, and check that the title is registered. On failure it should retain a usable previous title or a rollback package and report the failed step. Do not copy RecompStore's multi-file swap as though it were atomic.

Separate the two release tracks: the ELF remains the independently updateable downloader; the title ZIP carries native UI, provider adapters and a compatible fallback ELF for first launch. A protocol/version handshake decides whether the running ELF and installed title can work together. The current Payload Manager updater (`src/update.c`) updates and relaunches only the catalog ELF, so it cannot be assumed to update the title. Published release assets and the app's embedded `release-notes.txt` would need a coordinated release contract.

## Smallest useful console proof before UI migration

1. Build a minimal `PPSA83626` native title with `eboot.bin`, `sce_sys/param.json`, icon and one screen. Install its ZIP to `/data/homebrew/PPSA83626`, request a ShadowMountPlus scan, and verify that the home-screen tile launches a full-screen native surface.
2. From that title, send a bundled test ELF through loopback port 9021; verify its own heartbeat and process identity. Close the title through the PS5 UI and verify the ELF stays alive. Reopen the title and attach to the same ELF without restarting its work.
3. Prove provider-link refresh while the title is closed, including a resumed download and Stream Install. This gates the provider boundary decision.
4. Prove one title update with the title closed, checksum/readback and executable-mode checks, ShadowMountPlus registration, and rollback after a deliberately interrupted install. Test incompatible title/daemon protocol versions.

These are proposed acceptance steps, not completed console results. No console interaction was done for this investigation.

## Research completion and limits

The requested exploration is covered by current source evidence: ELF-to-title installation and update coordination in RecompStore; title-to-ELF startup and explicit payload lifetime in PS5VR; native display and controller handling in RecompStore; and Debrid Manager's existing durable background queue and provider refresh dependencies. The proposed split keeps the downloader resident, places UI and provider implementation in the PPSA release, and gives the downloader responsibility for installing later PPSA releases.

Writing files under `/data/homebrew` alone does not prove that the Games home screen has accepted them. That requires the homebrew mounting/registration service and console verification. Likewise, a native title permits a full-screen renderer but does not automatically supply Sony's private UI widgets: the app supplies its own interface, graphics and controller handling. Runtime survival after title closure, resolver recovery, title registration, and interrupted-update rollback remain acceptance gates for a future implementation. The research itself did not claim that the migration was built; the status section at the top says what has been built since and what a console must still prove.
