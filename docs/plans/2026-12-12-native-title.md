# Native PPSA97630 title: spec and implementation plan

Branch: `feat/native-title`. Architecture research: `docs/NATIVE-TITLE-ARCHITECTURE.md`. Design research: `docs/design/2026-12-10/PROPOSAL.md` (Graphite + Amber, with the 11 December Premiumize correction at its top).

## Spec

### Goal

Replace the browser-in-a-window UI with a full-screen native PS5 title, `PPSA97630` "Debrid Manager", drawn with Vulkan (RADV linked into the title) through the PS5_VKHomebrewUI kit. The existing `debrid-manager.elf` stays the resident background service: queue, transfers, extraction, Stream Install, provider requests, link refresh, credentials. The title is its full-screen, controller-driven front end and talks to it only over loopback HTTP. The phone/browser UI is dropped on this branch.

### Decisions (binding)

1. **Process split.** The title never downloads, never holds provider credentials, and never writes `/data/debrid-manager`. Everything goes through the daemon's existing JSON API at `http://127.0.0.1:<port>/api/...` (ports 8089..8098, first answering one wins). Provider resolution stays in the daemon ELF. This is the compromise the architecture document names ("compile the provider resolution subset into the ELF and keep provider UI, discovery, sign-in, and presentation in the PPSA"). Unattended link refresh with the title closed must keep working. A separate resolver ELF is out of scope.
2. **Daemon lifetime.** The title carries the daemon as `/app0/assets/debrid-manager.elf`. On launch it looks for a daemon via `GET /api/health`. If none answers, it sends the bundled ELF to the ELF loader at `127.0.0.1:9021` once per launch. It then waits up to 15 s for `/api/health` and treats a socket send alone as unproven. If the running daemon reports an older `version` than the bundled one, it sends the bundled ELF once per launch; the daemon's existing single-instance lock replaces the old copy. Closing the title never stops the daemon.
3. **Loopback only.** With the phone UI dropped, the daemon binds `127.0.0.1` only. Stream Install already gives the installer a `127.0.0.1` URL. The `lan_url` field of streams is removed.
4. **Title updates by the daemon.** The daemon can download the release asset `PPSA97630.zip`, verify it, stage it, and install it into `/data/homebrew/PPSA97630` only while the title is not running. It installs by directory rename (staged → live, live → previous), never by multi-file overwrite. It then asks ShadowMountPlus to rescan and can relaunch the title.
5. **GPU stack.** The title is generated from `../PS5_VulkanTemplate` (`ps5/tools/new-title.py --ui`), vendored under `title/`, and built natively on Apple Silicon. RADV comes from `../PS5_Vulkan/.deps/native/radv-release`, the SDK fork from `../PS5_PayloadSDK`, the kit from the PS5_VKHomebrewUI git export, and the compiler runtime from `COMPILER_RT_ROOT`. Nothing heavy is copied into the repo except the scaffold itself.
6. **Licence.** The UI kit, and therefore the built title, is GPL-3.0-or-later. `title/` carries the template's licence files and notices. The daemon ELF (which contains unrar) stays a separate program, shipped beside the title as an independent payload, never linked into it.
7. **Native installation through ShadowMountPlus.** The daemon owns a loopback client for ShadowMountPlus's JSON API (`127.0.0.1:10101`, `docs/api.md` in `../ShadowMountPlus`). It may call only `version`, `packages`, `packages/icon`, `packages/install`, `packages/queue`, `sources/install`, `games/storage/status`, `games/storage/cancel`, `scan` and `manual/add`, and never a delete or uninstall endpoint. Finished downloads are classified through `packages`, and the title shows an Install section. Without ShadowMountPlus, PKGs fall back to the existing shsrv `pkg_install` path, and folders and images say they need ShadowMountPlus.
8. **Versions.** App version `2.0.0` for both daemon and title (`APP_VERSION`), title `contentVersion` `02.000.000`, IPC protocol `1` (`DM_PROTOCOL`).

### Design: "Amber light in graphite"

The native title owns the whole screen: a 1920×1080 logical canvas (the kit's design space) scaled to the display, with a 5% TV-safe margin (96 px horizontally, 54 px vertically) for all text and controls. The backdrop bleeds to the edges. Effects signal state only (focus, activity, completion). Text being read never sits on moving effects. Every animated effect respects a **Reduce motion** setting.

Tokens (from `web/style.css`, unchanged identity):

| Token | Value | Kit field |
| --- | --- | --- |
| page | `#101215` | `page` |
| card | `#191d23` | `surface` |
| raised | `#22272e` | `surface_high` |
| text | `#f1f0eb` | `text`, `page_text` |
| muted | `#a9b0ba` | `text_muted`, `page_text_muted` |
| line | `#343b45` | `outline` |
| control | `#657180` | `secondary` |
| accent | `#e8b86d` | `primary`, `accent`, `focus` (focus at 0.9 alpha) |
| accent-text | `#17130d` | `on_primary` |
| danger | `#f0a29b` | `danger` |
| success | `#97c9ac` | `success` |
| warn | `#e8b86d` | `warning` |

Theme id `graphite_amber`, name "Graphite + Amber", surface style `glass` for panels and `soft` for cards (choose per component where the kit allows; the theme default is `soft`). Radius 14 / card radius 22, sounds `glass`, dark. Motion springs: omega 18, damping 0.9.

Screen elements:

- **Backdrop:** the home-screen landscape (`title/art/home-backdrop.png`, shipped as an app asset at 1920×1080 or larger) as the base layer, dimmed to about 35% and very slowly drifting (parallax under 1% of the width per minute). Over it sits slow procedural graphite fog (the kit's `BackdropSpec`) and one soft amber light whose position eases toward the focused element's centre (about 0.6 s time constant). The fog and light are static, and the drift stopped, when Reduce motion is on. The home screen and the app open onto the same picture.
- **Left rail:** provider and section icons with labels: TorBox, Real-Debrid, Premiumize, Downloads, Install, Settings. The current item has an amber pill. Downloads shows an aggregate progress ring and an active-count badge. L1/R1 cycle sections anywhere.
- **Status strip (top):** the section title, then the service state (connected / starting / not running), free space at the download folder, and active transfers with their combined speed.
- **Hint bar (bottom, fixed):** the current context's controller actions with button glyphs (✕ select, ○ back, △ search, □ sort/options, OPTIONS menu).
- **Entries:** a two-column card grid (one column when an entry needs width). The focused card lifts (scale 1.035, longer shadow, amber rim light) on a spring; its neighbours ease back slightly (scale 0.985, 8% dimmer) and return when focus leaves. Long names scroll horizontally only while focused, after a 0.8 s delay.
- **Details panel:** opening an entry slides in a right-hand glass panel: files with sizes, Download all, per-file Download / Install, overall size.
- **Downloads:** each job is a card with an amber filament progress bar. A shimmer moves along it at a speed tied to the transfer rate (static with Reduce motion). It shows speed, ETA and state, plus a 60 s speed sparkline for the focused job. Actions: pause/resume, cancel, retry, remove, password, move.
- **Startup:** the 3D convergence mark (the geometry of `title/art/emblem.png` (three strands that merge into one bar inside the D), in the materials of `title/art/home-monolith.png` (dark brushed graphite with glowing amber light strands), lit and extruded, a lit, extruded 3D mesh rendered with Vulkan into the kit's frame; an SDF-lit 2.5D mark is only a fallback, and using it needs a stated reason in the report). The strands orbit while the service starts and converge when `/api/health` answers. Errors appear on the same screen in plain language.
- **Sign-in:** the QR code and user code on a glass card with a slow amber scan line. On success, a short amber particle burst (kit confetti, amber palette only), the light bar turns amber, and a light rumble.
- **Install:** a rail section between Downloads and Settings, with installable items (icon from ShadowMountPlus, title, base/patch/DLC, version, size, installed state), the install queue with live progress and cancel, and "Add to library" for game folders and images.
- **Toasts:** completions, failures and update notices slide in at the top right, inside the safe area.
- **Type:** the kit's display face for headings, semibold for labels, mono for sizes, speeds and codes. Minimum text height is 24 px on the 1080p canvas.

### Out of scope

A separate resolver ELF; phone or LAN UI; AGC renderer (PS5VR-MAIN is the reference if RADV fails on the console); console deployment and acceptance (the user runs it; see the final section of `docs/NATIVE-TITLE-ARCHITECTURE.md` for the acceptance list).

## Global constraints

- Git identity `JohninNL <johninnl@proton.me>`. Commit on `feat/native-title` only. Never push.
- Daemon C style: the existing `src/*.c` conventions (C11, `sbuf`, comments in plain sentences, no new dependencies). Daemon changes must keep `tests/test_host.sh` and `tests/test_unpack.sh` passing (`./build.sh host && bash tests/test_host.sh`; these bind local ports and must run outside the sandbox).
- Title C++: the template's C++ standard and flags. Title logic that needs no GPU (JSON, HTTP, daemon state machine, data models, formatting) lives in plain C++ files with no kit or Vulkan includes, so host unit tests (`title/tests/`, built with the Mac's clang++) cover it.
- macOS native build tooling (proven on 2026-12-12): GNU coreutils (`/opt/homebrew/opt/coreutils/libexec/gnubin`), GNU make 4 (`/opt/local/bin/gmake` as `make`), a `flock` no-op shim, LLVM 18 (`/opt/homebrew/opt/llvm@18/bin`), a `PS5_CLANG` shim whose resource dir adds `$COMPILER_RT_ROOT/lib/linux/libclang_rt.builtins-x86_64.a`, and the arm64 `ps5-native-tool` (`../PS5VR/app/tools/native-mac/ps5-native-tool`) through `PS5_NATIVE_TOOL`. Defaults: `COMPILER_RT_ROOT=~/Library/Caches/ps5vr-temporal-upscale/compiler-rt-18.1.8`, `PS5_VULKAN_DIR=../PS5_Vulkan`, `PS5_PAYLOAD_SDK_FORK=../PS5_PayloadSDK`. The daemon payload builds with `PS5_PAYLOAD_SDK=~/Library/Caches/ps5vr-temporal-upscale/ffmpeg-n9.1/ps5-payload-sdk` (it has curl, OpenSSL and libarchive).
- The sandbox blocks `mktemp` in the default macOS temp dir and local port binding: build/test commands that need those run outside the sandbox.
- Disk space is tight (about 19 GiB free): no Mesa or RADV rebuilds, no duplicate SDK copies; build outputs go under `build/` (ignored) or `title/build/`, `title/dist/`, `title/.deps/` (ignored).
- Never put credentials, device codes or the Premiumize client ID in the title. The title never reads `/data/debrid-manager`.
- Every user-visible string is plain language for a TV. No internal jargon.

## Tasks

### Task 1: Vendor the title scaffold and the macOS build

Create `title/` from the template and make `title/tools/build-mac.sh` produce `title/dist/PPSA97630/` with a signed `eboot.bin` on this Mac.

1. Run `python3 ../PS5_VulkanTemplate/ps5/tools/new-title.py title --title-id PPSA97630 --name "Debrid Manager" --ui settings` from the repo root. Use `--force` only if `title/` exists from a failed attempt.
2. Trim what the title will never use, and keep a build that still links: sample screenshots and reference images, sample assets the starter does not load, and test-run references for the samples. Do not remove licence files, `ps5/licenses`, notices tooling or anything the link needs. Target: `title/` under 40 MB. Report the before/after size.
3. Patch the vendored scripts for this layout and the Mac. Mark every patch with a `# debrid-manager:` comment:
   - `ps5/tools/link-title.sh`: `tool="${PS5_NATIVE_TOOL:-$vulkan/build/host/ps5-native-tool}"`.
   - `ps5/tools/stage-notices.py`: sibling repos resolve from the environment, defaulting to the directory that contains this repository: `PS5_STACK_DIR` (default `<repo>/..`), `PS5_VKHOMEBREWUI_GIT` (default `<stack>/PS5_VKHomebrewUI`, falling back to `<stack>/PS5_VulkanTemplate/.deps/PS5_VKHomebrewUI.git`), `PS5_PAYLOAD_SDK_FORK`, `PS5_MESA_FORK`.
   - Anything else that assumes the title is a sibling of PS5_Vulkan (`../PS5_Vulkan` relative to the title root) uses `PS5_VULKAN_DIR`, defaulting to `<repo>/../PS5_Vulkan`.
4. Write `title/tools/build-mac.sh`. It creates the shims under `title/build/mac-shims/` (flock no-op, `make` → `/opt/local/bin/gmake`, the `ps5-clang` wrapper with the merged resource dir), sets PATH, `PS5_CLANG`, `PS5_NATIVE_TOOL`, `PS5_VULKAN_DIR` and `PS5_PAYLOAD_SDK_FORK` with the defaults from Global constraints (each overridable from the environment), and runs `ps5/tools/setup-sdk.sh` then `ps5/tools/build.sh`. It fails with one clear line when an input is missing (RADV archive, compiler-rt builtins, native tool, SDK fork). Set `TMPDIR` to `title/build/tmp` so `mktemp` works in a sandbox that allows the repo.
5. `param.json`: title `Debrid Manager`, `contentVersion` `02.000.000`, the content ID the generator writes, 60 Hz (`--refresh 60` semantics; a download manager does not need 120 Hz), and the default flexible memory. Use the existing `web/icon0.png` (512×512) for `sce_sys/icon0.png` if the generator's validation accepts it; otherwise convert it to what the generator expects.
6. `.gitignore`: `title/build/`, `title/dist/`, `title/.deps/`.
7. `title/README.md`: what this folder is, the template revision it came from, the build command and its inputs, licence (GPL-3.0-or-later), and how it relates to `debrid-manager.elf`.

Acceptance: `bash title/tools/build-mac.sh` exits 0 from a clean `title/build` and `title/dist`, and leaves `title/dist/PPSA97630/eboot.bin`, `sce_sys/param.json`, `sce_sys/icon0.png`, `sce_module/libc.prx` and the licence/notice folder. The program is still the generated settings design (later tasks replace it). Commit as one or more commits.

### Task 2: Daemon IPC for the title

In `src/`:

1. `app.h`: `APP_VERSION "2.0.0"`, `#define DM_PROTOCOL 1`.
2. `GET /api/health` → `{"ok":true,"app":"Debrid Manager","version":"2.0.0","protocol":1,"pid":<pid>,"port":<port>,"mode":"payload|title|host","uptime_s":<n>}`. It must answer without touching providers or disk, in under 50 ms.
3. Title presence: any request carrying `X-Debrid-Manager-Title: <version>` updates a monotonic "title last seen" time. `/api/health` adds `"title_seen_ms_ago":<n or -1>`. Expose `int title_running(void)` (seen within the last 5000 ms) for Task 9.
4. Loopback only: `httpd_listen` binds `INADDR_LOOPBACK`. An environment variable `DEBRID_LISTEN_ANY=1` restores `INADDR_ANY` for host debugging only. Remove `lan_url` from stream JSON. Update comments that describe LAN/phone access.
5. Stop installing the web-wrapper home-screen tile: `main.c` no longer calls `tile_install`. Remove `src/tile.c` and its declarations only if nothing else uses them. The legacy `DBMG00001` tile is left alone, and `docs/TECHNICAL.md` says so.
6. Update `tests/test_host.sh` for the health endpoint, the title header, and the removed `lan_url`, plus any test that reached the server through a non-loopback address. Keep the web UI files and the `/` static route working for now (Task 10 removes them).

Acceptance: `./build.sh host && bash tests/test_host.sh` passes (run outside the sandbox), and the payload builds with the cached SDK.

### Task 3: Title core: JSON, loopback HTTP, daemon supervisor

Plain C++ under `title/examples/debridmanager/core/` (no kit or Vulkan includes), with host tests in `title/tests/` built by `title/tests/run.sh` using the Mac's `clang++ -std=c++20` and run against a Python fake daemon (`title/tests/fake_daemon.py`, which binds 127.0.0.1 on a free port).

1. `json.hpp/.cpp`: a small DOM parser (objects, arrays, strings with `\uXXXX` and surrogate pairs, numbers as double plus int64 when integral, bools, null) and accessors that return defaults on a missing or wrong type. Never throw: the build uses `-fno-exceptions` if the template does; check and match. Limit depth to 64.
2. `http.hpp/.cpp`: a blocking loopback client: `get(port, path)` and `post_form(port, path, form)`. Each has a connect timeout of 500 ms and a total of 3 s (search and list calls can pass a longer total), sends `X-Debrid-Manager: 1` and `X-Debrid-Manager-Title: <APP_VERSION>`, reads `Content-Length` and chunked bodies, caps a body at 16 MiB, and returns the status, body and error text. POSIX sockets only (the PS5 platform layer provides them).
3. `daemon.hpp/.cpp`: the supervisor state machine from Spec decision 2. States: `probing`, `starting` (ELF sent), `waiting`, `connected`, `replacing`, `failed{reason}`. Probe ports 8089..8098 with `/api/health` and accept only `"app":"Debrid Manager"`. Compare versions number by number (2.10 > 2.9; a missing version is older). Start or replace at most once per launch. `send_elf(path)` streams the file to 127.0.0.1:9021 and closes; it rejects a missing file, a non-ELF, or over 64 MiB. Plain-language reasons: "The Debrid Manager service is missing from this app", "No payload loader is running (port 9021). Start one, then reopen Debrid Manager.", "The service did not start within 15 seconds", "Another program uses port N". Inject time and network into the state machine so tests are fast.
4. `client.hpp/.cpp`: typed calls over the API the web UI uses (`status`, `list`, `rd/*`, `pm/*`, `jobs`, `jobs/<id>/<action>`, `download`, `install`, `stream`, `streams`, `signin`, `signin/cancel`, `logout`, `settings`, `space`, `dirs`, `mkdir`, `update`), returning parsed JSON plus the error text. Read `web/app.js` and `src/api.c` to get each call's parameters exactly.
5. A background `worker` thread owns all network I/O: a request queue (actions) and polling (health every 2 s; jobs every 1 s while there are active jobs or the Downloads screen is open, else every 5 s). It publishes immutable snapshots that the UI thread reads without blocking (a mutex-protected `shared_ptr` swap). The UI thread never makes a socket call.

Acceptance: `bash title/tests/run.sh` passes (run outside the sandbox). It covers JSON edge cases, HTTP chunked and length bodies with timeouts, every supervisor path (already running, absent→start→connected, absent→loader missing, older→replace once, newer left alone, start timeout, foreign app on port), and the worker publishing snapshots. The title still builds with `build-mac.sh` and the core compiled in (not yet used by screens).

### Task 4: Mac preview renderer

Make the title's screens viewable on this Mac without a console, so design reviews use real pixels.

`title/tools/preview.sh <scene> [--out file.png] [--frames N]` builds a macOS arm64 variant of the title program and renders frame N (default 120) offscreen to a 1920×1080 PNG. It uses Homebrew Vulkan (`vulkan-loader`, `molten-vk`, `vulkan-headers`), the same kit sources, and the same `VkRenderer`. Start from the template's host path (`ps5/tools/host-reference.sh` and its offscreen-image fallback) and adapt it for macOS and MoltenVK. Scenes come from a scene registry the program reads (`DM_PREVIEW_SCENE`). Data comes from the fake daemon of Task 3, or from fixtures in `title/tests/fixtures/` loaded directly. The pad is absent, and a scripted input list (`DM_PREVIEW_INPUT="down,down,cross"`) can drive focus. Time steps 1/60 s per frame, so output is deterministic.

Acceptance: `title/tools/preview.sh kit-settings --out title/build/preview/kit-settings.png` produces a PNG of the generated design that is not a single flat colour. If MoltenVK cannot run the kit, report BLOCKED with the exact failure, and what was tried, instead of faking output.

### Task 5: Graphite + Amber design system and app shell

Replace the generated design with the Debrid Manager shell, per the Spec's Design section.

1. `graphite_amber` theme as a `hui::ui::Theme` with the exact token table. Register it so the kit uses it, and remove the template's theme picker from the title.
2. Backdrop: graphite fog with the focus-following amber light, plus Reduce motion.
3. Shell: the left rail with five sections, the status strip, the hint bar, toasts, L1/R1 section cycling, ○ back stack, and OPTIONS for the app menu (Settings shortcut and Close). Leaving the title is a normal OPTIONS-menu action or the system's PS button. Drop the template's hold-to-leave for the main screens.
4. Startup scene: the convergence mark (the Spec describes both acceptable renderings) driven by the supervisor state, and the plain-language error text from Task 3 with ✕ Try again.
5. Wire the worker (Task 3) to the shell: the service state, free space and active transfer summary in the status strip, and the Downloads ring and badge.
6. Preview scenes: `startup-connecting`, `startup-error`, `shell-empty` (connected, nothing signed in).

Acceptance: `build-mac.sh` builds, the preview scenes render, and the controller-hint layout and safe margins are visible in the PNGs. Add the PNGs to the report (paths), not to git.

### Task 6: Provider libraries

The TorBox, Real-Debrid and Premiumize sections. Behaviour parity with the web UI's library (read `web/app.js` and `web/library.js`): same API calls, same normalization into one entry model, same actions, the PROPOSAL's library layout, and the 11 December correction (Premiumize items are download groups with a View files panel and Download all; there is no folder navigation).

1. A model in core (host-tested): the normalized entry (provider, kind, id, name, size or unknown, date or unknown, state, file count, capabilities), and sorts by name, size and date in both directions with unknowns last. Search filtering is case-insensitive substring on name and file names, and a match on a file name keeps its owning entry. Pagination follows what the API exposes.
2. The not-signed-in state for each provider: a card explaining sign-in, with ✕ going to Settings > Accounts for that provider.
3. The grid of entry cards with lift-on-focus, the details panel (files, sizes, Download all, per-file Download / Install where the daemon supports install), a destination confirmation using the default folder (□ changes the folder via the Task 8 picker when it exists; until then the default only), and progress feedback through toasts.
4. △ Search: the kit's on-screen keyboard, search scope "This provider" or "All providers" (default this provider), partial-failure messages per provider, and stale results discarded.
5. Empty, loading (kit skeletons) and error states.
6. Preview scenes with fixture data: `library-torbox`, `library-details`, `library-search`, `library-signed-out`.

Acceptance: host tests for the model, a successful build, and the preview PNGs.

### Task 7: Downloads

1. The jobs list from `/api/jobs` and streams from `/api/streams` as cards with the amber filament progress, speed, ETA, state and error text, with actions mapped to `/api/jobs/<id>/<action>` exactly as `web/app.js` does: pause/resume, cancel, retry, remove, password (keyboard), move (folder picker when Task 8 provides it), and clear finished.
2. The focused job's 60 s speed sparkline, computed in core from successive snapshots (host-tested), and the shimmer speed tied to rate.
3. Completion and failure toasts, emitted once per job state transition (host-tested in core).
4. Preview scenes: `downloads-active`, `downloads-mixed` (waiting, paused, failed with error, password needed, done).

Acceptance: host tests, build, previews.

### Task 8: Settings and accounts

1. Accounts: each provider's state (signed in as name / plan / expiry, from `/api/status`), Sign in (device code: `/api/signin` POST and GET polling; the QR code from the vendored Nayuki `qrcodegen` C library (MIT; copy `../RecompStore/app/src/qr/` with its README into `title/third_party/qrcodegen/`), the user code in mono, the verification address, a waiting animation, success burst), Cancel, and Sign out (with confirmation). Premiumize shows "not available in this build" when `sign_in_available` is false.
2. Downloads settings: folder (a picker over `/api/dirs` with `/api/mkdir`, internal and USB drives), unpack archives, delete archives after unpacking, parallel downloads, connections per download, remove finished entries automatically, and date format/order. Each writes `/api/settings` exactly as `web/app.js` does.
3. Display: Reduce motion, saved in the title's own save data (the template's save path, never `/data/debrid-manager`).
4. Service and updates: the service version, port and uptime; Check for updates (`/api/update`); Install update for the service (POST `/api/update`), and a title update entry point that Task 9 fills in.
5. About: version, What's new (the embedded `release-notes.txt`, copied into the title's assets at build time), and licences (a scrollable view of the staged notices).
6. Make the Task 6/7 folder pickers use this picker.
7. Preview scenes: `settings-accounts`, `signin-qr`, `settings-downloads`, `folder-picker`.

Acceptance: host tests for any new core logic, build, previews.

### Task 9: Title updates through the daemon

Daemon (C, `src/titleupdate.c`), per Spec decision 4:

1. `GET /api/title/update` reports the installed title version (read `/data/homebrew/PPSA97630/sce_sys/param.json` `contentVersion`), the latest release's title version, and whether the asset `PPSA97630.zip` exists. Use the release data `update.c` already fetches, with the same GitHub repository and caching.
2. `POST /api/title/update` starts a background job that: downloads `PPSA97630.zip` to `/data/debrid-manager/title-update/`; verifies the SHA-256 against the release asset's `digest` when GitHub provides it, or else against a `PPSA97630.zip.sha256` release asset, refusing when neither exists; checks every entry name (no absolute paths, no `..`, all under `PPSA97630/`), that `eboot.bin` and `sce_sys/param.json` exist and that `titleId` is `PPSA97630`, and the total size; then extracts to `/data/homebrew/.PPSA97630.staged`. Use libarchive (already linked).
3. It waits while `title_running()` (Task 2) is true, up to 30 minutes, then: rename live → `/data/homebrew/.PPSA97630.previous` (after removing an older previous), staged → live, and verify that `eboot.bin` exists and that the param.json version equals the expected one. On any failure it renames back and reports the failed step. Then POST `{"reset_attempts":true}` to ShadowMountPlus `127.0.0.1:10101/api/v1/scan` (best effort; report when it does not answer), and launch the title with `sceSystemServiceLaunchApp("PPSA97630", NULL, NULL)` on the PS5 only (a no-op on host).
4. Progress is in `GET /api/title/update`: `phase` (`idle|downloading|verifying|staging|waiting_for_title_exit|installing|rescanning|done|failed`), `done`/`total` bytes, and `error`.
5. Host tests: a mock release with a small valid `PPSA97630.zip` and one with a traversal entry, using a `DEBRID_HOMEBREW_DIR` override for the target directory on the host, covering the swap, the rollback on a forced verification failure, and the wait for the title.

Title: Settings > Service and updates shows "Debrid Manager 2.x.y is available", Update now (starts the job, then offers "Close Debrid Manager to finish the update", which closes the title), progress, and errors. On next launch it shows What's new when the version changed.

Acceptance: host tests pass, payload builds, title builds, preview scene `settings-update-available`.

### Task 10: Native installation (ShadowMountPlus)

Daemon (C, `src/smp.c`, per Spec decision 7; read `../ShadowMountPlus/docs/api.md` and `docs/openapi.yaml` for exact request and response fields):

1. A loopback client: POST JSON to `127.0.0.1:10101` (port overridable by `DEBRID_SMP_PORT` for tests), with one request per connection, a 4096-byte request body limit, and timeouts (1 s connect, 10 s total). Detection through `/api/v1/version` and its capabilities (`pkg_install`, `install_game_source`), cached 30 s.
2. Classification: when a job finishes (after unpacking), list its output folder through `/api/v1/packages` (paged by `offset`/`truncated`) and store the installable entries on the job: path, source_type (pkg/folder/image), title_id, title_name, kind, version, size, installed/base_installed. Re-classify on request. Without ShadowMountPlus, classify `.pkg` files by extension only (kind unknown).
3. API for the title, covering three parts: native PKG installs, destination-drive installs, and detection with art.
   - `GET /api/installs`: ShadowMountPlus availability and capabilities; installable items across finished jobs; the queue from `packages/queue` `status`; and the current job from `games/storage/status`.
   - `GET /api/installs/destinations`: drives from ShadowMountPlus `/api/v1/storage` (internal `/data`, `/mnt/usb0..7`, `/mnt/ext0..1`) with free and total space. Each has its `homebrew` folder as the install target (`/data/homebrew`, `/mnt/usbN/homebrew`, `/mnt/extN/homebrew`), created through `files/mkdir` when it is missing. The last chosen destination is saved as setting `install_destination` (default `/data/homebrew`).
   - `POST /api/installs/add` takes a path and, for folders and images, a destination. A PKG goes to `packages/queue` add, then start when idle (native PKG install). A folder or image goes to `sources/install` with the chosen destination's `homebrew` folder; the daemon refuses when the measured source size exceeds the destination's free space.
   - `POST /api/installs/cancel`.
   - Art: `GET /api/installs/icon?path=` proxies `packages/icon` (icon0 for PKGs, and with `source_type=folder` for game folders; 4 MiB cap). `GET /api/installs/art?path=&kind=pic0|pic1` serves a game folder's `sce_sys/pic0.png` or `pic1.png` (falling back to `.dds` only if the kit can decode it, otherwise 404), read by the daemon directly, 16 MiB cap.
   - Every path must belong to a finished job's output (no arbitrary paths from the client).
4. Fallback: without ShadowMountPlus `pkg_install`, `installs/add` for a PKG uses the existing shsrv path in `stream.c` with the local file. Folders and images return the plain-language error "Installing game folders and images needs ShadowMountPlus".
5. Setting `auto_install` (default off): after classification, add installable PKGs to the queue (base before patch before DLC is ShadowMountPlus's job), with the UI closed too.
6. Host tests: `tests/mock_smp.py` that implements the used endpoints, covering classification, queue add/start, folder install, status passthrough, cancel, the path allow-list rejection, the fallback without ShadowMountPlus, and auto-install.
6b. Guards before an install starts, each with a plain-language message and a host test:
   - **Space:** refuse when the destination or the internal storage lacks room for the installed size, with a margin of 1 GiB plus 5%. A PKG on `/data` occupies its own size until it is deleted.
   - **Already installed:** an item already installed at the same or a newer version is marked "Already installed" and skipped by auto-install. Installing an older version needs an explicit confirmation.
   - **Patch or DLC without its base:** warn "The base game is not installed" and offer to install the base first, when the same job or another finished job has it.
   - **Busy source:** never install from a job that is still downloading, unpacking or moving.
   - **Retry:** a failed install keeps its files and offers Retry with the failure reason.
6a. Setting `delete_after_install` ("Delete after successful installation", default off). When it is on, the daemon deletes an installed item's downloaded files, but only after it has positively verified the installation, and it never deletes on doubt:
   - **Verification, PKG through ShadowMountPlus:** the queue reports that item finished without error, and a fresh check confirms it is installed. For a base game, `games/info` for its `title_id` shows it installed. For a patch, `patch.installed` is true with `patch.version` equal to the package's version. For DLC, its `content_id` is in the `dlc` array.
   - **Verification, folder or image through `sources/install`:** the storage job finished without error; the destination folder exists with `eboot.bin` and `sce_sys/param.json`, whose `titleId` and version match the source; and `games/info` lists the title with the destination as its source.
   - **The shsrv fallback (no ShadowMountPlus):** verify only if a reliable installed-state check exists on the console. Find one or prove there is none, and report which. Without one, keep the files and tell the user the install could not be confirmed.
   - **What is deleted:** only that item's own path (the `.pkg`, folder or image) inside the job's output, and the job's archives if they are still there. Never anything outside the download folder. Never a path ShadowMountPlus uses as a live source: `manual/add` registers in place, so those are never deleted. Never while another queued or running install still references the path.
   - **Reporting:** the job's item records `deleted_after_install` or the reason it was kept. The title shows "Installed and cleaned up" or "Installed, files kept: <reason>".
   - **Host tests:** delete on verified success for a base, a patch and a folder; keep on a queue error, on a version mismatch, on a missing `eboot.bin`, for an in-place `manual/add` source, and in the fallback without verification; and a path-escape attempt is refused.

Title:

7. The Install rail section (Spec Design):
   - A grid of detected installable items with their icon0 art (fetched through the daemon, decoded with the kit's image path, cached by path and revision), title, base/patch/DLC, version, size and installed state.
   - A details panel with the game's pic0/pic1 as a dimmed full-bleed background behind a glass panel (text never sits directly on the art).
   - Install (PKG) or Add to library (folder or image), with a destination-drive picker showing each drive's free space and the last choice preselected.
   - The queue with progress and cancel, and a ShadowMountPlus missing/limited banner. Downloads' finished jobs show Install, and a "Ready to install" toast appears once per job. Settings > Downloads gains "Install automatically after download" and "Delete after successful installation" (explaining that files are removed only once the installation is confirmed). Each installed item shows "Installed and cleaned up" or "Installed, files kept: <reason>".
8. Preview scenes: `install-ready`, `install-details-art`, `install-destination`, `install-progress`, `install-no-smp` (fixture icons and pic0 under `title/tests/fixtures/`).

Acceptance: host tests pass, payload and title build, previews render.

### Task 11: Release integration and removal of the web UI

1. `build.sh`: a `title` target that builds the payload (cached-SDK default when `PS5_PAYLOAD_SDK` is unset and the cache exists), copies `build/debrid-manager.elf` and `release-notes.txt` into the title's assets, runs `title/tools/build-mac.sh`, and zips `title/dist/PPSA97630` into `build/PPSA97630.zip` with its `.sha256`. `all` includes `title` on macOS when the title inputs exist.
2. Drop the phone/web UI: delete `web/` except the files the daemon still embeds (the CA bundle path is separate; check `tools/embed.py`). The `/` route answers with a one-line plain-text "Debrid Manager runs as an app on your PS5's home screen." Remove `tests/test_page.js` and its hook, and the web-only API that nothing calls any more (confirm with the title's client). Keep every API the title uses.
3. Docs: README (install the title ZIP to `/data/homebrew/PPSA97630`, ShadowMountPlus, the payload is carried by the title), `docs/TECHNICAL.md` (process split, IPC, loopback, title updates), `docs/USER-GUIDE.md` and `docs/GETTING-STARTED.md` (controller flow instead of the browser), `docs/UI.md` (the native design system), and `docs/NATIVE-TITLE-ARCHITECTURE.md` status (what is implemented, what remains console acceptance).
4. `release-notes.txt` for 2.0.0 per AGENTS.md (title line, plain bullets: full-screen PS5 app, controller navigation, sign-in with QR, downloads screen, installing downloaded games and packages, the service starts by itself, title updates). Do not regenerate `payloads.json` or tag. That happens at release time from the exact release ELF.

5. Premiumize build secrets: the release payload must carry this app's Premiumize OAuth client ID, and the client secret too where Premiumize's sign-in or token refresh needs it. Both are build-time settings (environment, the project `.env` or `../PS5VR/.env`), compiled into `debrid-manager.elf` only: never into the title, never into the repository, never printed in build logs. `./build.sh title` (the release path) fails with one line when the client ID is missing; plain developer builds keep the warning. Add `PREMIUMIZE_CLIENT_SECRET` beside `PREMIUMIZE_CLIENT_ID` in `build.sh` with the same validation, and pass it to `src/premiumize.c` only if its sign-in flow uses it (check Premiumize's device-code and token endpoints; if the secret is not needed, say so in the report and leave it unused).

Acceptance: `./build.sh host && bash tests/test_host.sh && bash tests/test_unpack.sh`, `bash title/tests/run.sh`, `./build.sh title` producing `build/PPSA97630.zip`, and every preview scene rendering.
