# Interface and design system

Debrid Manager's interface is the full-screen title `PPSA83626`, drawn with Vulkan through the PS5_VKHomebrewUI kit and driven with the controller. This page describes the design, the controls and the library model. How the title and the service fit together is in the [technical reference](TECHNICAL.md#process-split-and-ipc); the code is in `title/examples/debridmanager/` (`core/` holds everything that needs no GPU, `kit/` the screens).

## Graphite + Amber

One identity everywhere: dark graphite surfaces, warm off-white text and one amber accent.

| Token | Value | Use |
| --- | --- | --- |
| page | `#101215` | the background under everything |
| card | `#191d23` | cards and panels |
| raised | `#22272e` | raised surfaces, keys |
| text | `#f1f0eb` | text |
| muted | `#a9b0ba` | secondary text |
| line | `#343b45` | outlines |
| accent | `#e8b86d` | focus, progress, the active section |
| success / danger | `#97c9ac` / `#f0a29b` | results |

The design space is 1920 by 1080, scaled to the display, with a 5% TV-safe margin for all text and controls. Text is never smaller than 24 px on that canvas, and text being read never sits on a moving effect. Cards are soft surfaces on a shadow; menus, toasts and the details panel are frosted glass. The Install details sit on the game's own artwork, dimmed, with a clear glass panel above it.

## Motion and light

Effects signal state only: focus, activity and completion.

- **Focus.** The focused card lifts on a spring and its neighbours ease back a little. A soft amber light in the backdrop moves toward whatever has focus. The backdrop is the home-screen landscape under slow graphite fog.
- **Progress.** Transfers are drawn as an amber filament with a bright head; a shimmer travels along it at a speed that follows the transfer rate. The focused transfer has a 60 second speed sparkline, and the rail shows a progress ring and a count for Downloads.
- **Start.** The start screen shows the mark, three strands that orbit while the service starts and merge when it answers.
- **Sign-in.** A glass card with the QR code, the code in a mono face and a slow amber scan line; on success a short burst of amber sparks, a check mark and a light rumble.
- **Sections and panels.** Sections swap with a short staggered fade, panels slide in from the right, and toasts arrive at the top right.

**Reduce motion** (Settings → Display) stops the fog drift, the shimmer, the scan line and the sparks, and the springs no longer overshoot. Everything still works the same.

## The shell and the controller

A left rail lists the services the console is signed in to (in the order TorBox, Real-Debrid, Premiumize, AllDebrid), a line, and Search, Downloads, Install and Settings. Without a service there is no line and no Search (there is nowhere to add what it finds), and the app opens Settings → Accounts under **Connect a service**. Items close up: there are no gaps and no greyed-out services. Signing in adds the item at once, signing out removes it, and a slow or unreachable service never does. The list of the last run is shown until the service has answered. A dot appears only when something is wrong: the service no longer accepts the sign-in. Which items there are, where the app starts and when it moves by itself is worked out in one place, `core/rail.cpp`. The status strip at the top shows the section, the service state, the free space of the download folder and the active transfers with their combined speed. The hint bar at the bottom always shows what each button does in the current context.

| Button | Does |
| --- | --- |
| D-pad | move focus |
| ✕ | select, or the card's main action |
| ○ | close the panel or dialog; on a screen, back to the list of sections |
| △ / □ | search and sort in libraries; the other actions of a card elsewhere (the hint bar says which). From the left menu they work for the whole section: Search and Sort in a signed-in library, Clear finished in Downloads, Look again in Install |
| L1 / R1 | previous and next page of a tabbed view: the five pages of Settings, from the left menu or from the page itself (not while a dialog or panel is open). Nowhere else; up and down on the left menu change section |
| L2 / R2 | page up and down a library (hold to go faster) |
| OPTIONS | the menu: Go to top, Refresh library (a full reload; libraries also refresh themselves while on screen) and Close |
| L3 + R3 held for a second | show or hide the frame-time readout (never saved) |

## One item model

TorBox torrents, web downloads and usenet share a library. Real-Debrid torrents and download history share another, and so do AllDebrid torrents and saved links. Premiumize cloud objects use the same item summary and file view as TorBox, with overall size, file count, Download all and per-file actions. A provider-side container packages the files of an item; there is no cloud folder navigation.

Premiumize group inventories are cached and loaded with at most two metadata requests in flight. Internal paths are flattened in the file list and retained by Download all. Totals include all included files. Missing sizes remain unavailable; failed, cyclic or oversized inventories cannot be presented as complete. Finished transfers are reconciled with cloud items using stable container and file IDs.

## Search and sorting

Search defaults to the selected provider; All providers is explicit. Premiumize searches the same groups and their included filenames. Loading or failed inventories stay visibly incomplete. Real-Debrid and TorBox lists arrive a page at a time and the whole library is fetched by itself: search and sorting cover the entries loaded so far and take in each page as it arrives. A short page cannot override an authoritative remaining total, and repeated or prematurely exhausted pages report incomplete coverage.

Title, size and date can be sorted in either direction. Unknown values stay last. PS4 + PS5 matches either platform; FPKG narrows results by release-name and file-extension heuristics. The sort order and the filters are kept for the next start.

## Downloads and installing

Downloads show live state from the service every second while they matter. Cancel and stopping a running install ask first with the safe choice focused. Long names scroll only while focused. Automatic removal of completed entries is off by default; when on, future fully successful completions leave the list after 30 seconds and saved files remain. Waiting parts, password and space failures, failed or cancelled jobs and unfinished nested extraction remain.

On a `.pkg` row ✕ is Install and △ is Download; every other row keeps ✕ Download. Install opens one question that says what the package is and what it would do, with Install focused only when there is nothing to answer. In Downloads a direct install shows Waiting, Starting, Installing, Finishing, Installed, Needs your answer, On hold, Not confirmed, Install failed or Stopped. Only Installed is green: the console's own records say so. Needs your answer, On hold and Not confirmed count as needing attention, and Answer is the main action of the first.

The Install screen shows what the service found in finished downloads and how each item stands: ready, waiting, installing, installed, failed with the service's own sentence, "Installed and cleaned up" or "Installed, files kept: ...". Refusals that need a word (already installed, an older version, a patch without its base) ask first; any other refusal is shown in the service's sentence.

Completed history is memory-only in the service and resets when it restarts. Saved files, account credentials and persistent preferences are separate from that list history.

## Verification boundary

The title's logic (data models, the service client, the supervisor and the update flow) is covered by host tests against a fake service, the service by its own host tests against mocks, and every screen is rendered on a Mac by `title/tools/preview.sh` from sample data. Nothing here has been run on a physical PS5 yet: the full-screen renderer, controller handling, sounds, starting the service through the loader, ShadowMountPlus registration and installs, and title updates are console acceptance items listed in [NATIVE-TITLE-ARCHITECTURE.md](NATIVE-TITLE-ARCHITECTURE.md).
