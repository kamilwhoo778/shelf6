# Debrid Manager for PS5

**Three debrid services. A full-screen app built for the TV.**

Debrid Manager downloads files from **TorBox, Real-Debrid and Premiumize** directly to a jailbroken PS5. It is an app on the home screen that you drive with the controller: each service has one merged, searchable, sortable library, and the same file view and download actions work across all three. Finished games and packages can be installed from inside the app.

![The Downloads screen: three running transfers with amber progress bars, speed and time left, and the speed history of the focused one](docs/ui/downloads.png)

*The Downloads screen as the Mac preview renders it from sample data (not captured on a console). The names are made up.*

## What it does

- **A full-screen app, not a web page.** Debrid Manager (`PPSA97630`) is a native title drawn with Vulkan. Open it from the home screen like a game. There is no phone or browser page any more: everything happens in the app on the PS5, and the background service can only be reached by the app on the console.
- **Controller first.** L1 and R1 switch between TorBox, Real-Debrid, Premiumize, Downloads, Install and Settings. The buttons you can press are always shown at the bottom of the screen, and motion can be calmed with **Reduce motion**.
- **One library per service.** TorBox torrents, web downloads and usenet appear together; Real-Debrid torrents and download history appear together; Premiumize cloud items use the same cards and file view. Sort by title, size or date. Search the selected service or **All providers**, and narrow a large library with the PS4, PS5, FPKG, PKG and PPSA filters. These are name filters, not package verification.
- **Sign in from the sofa.** A QR code and a short code on the PS5 screen: scan the code with a phone and approve it there. No API key to type.
- **Files ready on the console.** Download one file or everything in an item. Supported ZIP and RAR archives can unpack automatically, including multipart RAR and archives nested up to three further levels. Password protected archives ask for the password on screen.
- **Install what you downloaded.** The **Install** screen lists finished games and packages with their icons and artwork. Install a package, or add a game folder or disk image to your library and choose the drive. Installing uses [ShadowMountPlus](https://github.com/drakmor/shadowMountPlus) when it is running. Optional settings install packages automatically and delete the downloaded files, but only after the console confirms the installation.
- **Keep playing.** The downloader is a background service that starts with the app and keeps running after you close it or start a game. Unfinished files resume after an interruption.
- **See transfer speed as it happens.** Downloads shows live speed, time left and a short speed history for each transfer. Actual speed depends on the provider, server, network and storage.
- **Stay current.** Settings shows when a new version is out and installs it. **What's new** appears after an update.

## Start here

You need a jailbroken PS5 with a payload loader (such as elfldr, port 9021) and [ShadowMountPlus](https://github.com/drakmor/shadowMountPlus) running, network access, and an account with at least one supported debrid service. Provider subscriptions are separate.

**Quick path:**

1. Download `PPSA97630.zip` from the [latest release](https://github.com/JohninNLD/debrid-manager-ps5/releases/latest) and unpack it so that the folder `PPSA97630` ends up at `/data/homebrew/PPSA97630` on the console (for example with FTP).
2. Let ShadowMountPlus pick it up. **Debrid Manager** then appears on the home screen.
3. Open it. The title carries the background service (`debrid-manager.elf`) and sends it to your payload loader by itself, so there is no separate payload to load. If no loader is running, the app says so.

[Getting started](docs/GETTING-STARTED.md) has the details and the first sign-in, and the short [user guide](docs/USER-GUIDE.md) covers browsing, downloads, installing, storage and updates. Updates after the first install are made from inside the app.

Coming from an earlier version? The old page and its home-screen tile are gone; the app keeps your accounts, queue and settings in `/data/debrid-manager`. See [Getting started](docs/GETTING-STARTED.md#upgrading-from-1x).

## What the app handles

The library shows files already available in your connected services. Add torrents, magnets or transfers and choose provider-side files on those services' websites. **Stream Install** can send a compatible `.pkg` to the PS5 installer while it downloads when shsrv is running; the PS5 download list reports the final installation result. The app can also save `.pkg` files normally and install them afterwards from the Install screen.

Search and sorting cover loaded pages and item inventories; the app shows when more is loading or results may be incomplete. Archive extraction and deleting successfully unpacked originals are on by default and can be changed in Settings. Automatic removal of completed queue entries is off by default and never deletes saved files.

## Building

`./build.sh host`, `payload`, `package` and `all` build the service on a PC or for the console. On an Apple Silicon Mac, `./build.sh title` builds the release: the service payload, the title that carries it, and `build/PPSA97630.zip` with its `.sha256`. A release needs this app's Premiumize client ID as a build setting; see the [technical reference](docs/TECHNICAL.md#build).

## Origin and technical details

Debrid Manager is a fork of [TorBox for PS5](https://github.com/roieeedouek/torbox-ps5). It builds on that project's resumable background download engine and Stream Install work. The upstream project and [temp-latif07](https://github.com/temp-latif07) are credited for that foundation; the full-screen title, the unified libraries, device-code sign-in, archive preparation, installing through ShadowMountPlus and title updates are additions in this fork.

The [technical reference](docs/TECHNICAL.md) covers the process split, service behavior, transfer measurements and limits, file locations, security notes, builds and APIs. The [interface notes](docs/UI.md) describe the design and the library model, and the [architecture notes](docs/NATIVE-TITLE-ARCHITECTURE.md) record what is implemented and what still needs checking on a console. The title's own folder is described in [title/README.md](title/README.md).
