<p align="center">
  <img src="docs/brand/backdrop.png" alt="Shelf 6 backdrop" width="100%">
</p>

<p align="center">
  <img src="docs/brand/icon.png" alt="Shelf 6 icon" width="112">
</p>

<h1 align="center">Shelf 6</h1>

<p align="center">
  <b>Your TorBox, Real-Debrid, Premiumize and AllDebrid libraries on the PS5.</b><br>
  Browse, download and install with the controller. No PC, no phone page.
</p>

<p align="center">
  <img alt="Title ID" src="https://img.shields.io/badge/title-PPSA98476-0b4fc4?style=flat-square">
  <img alt="Based on" src="https://img.shields.io/badge/based%20on-Debrid%20Manager%202.5.1-1d1d1f?style=flat-square">
  <img alt="Firmware" src="https://img.shields.io/badge/firmware-up%20to%2014.42-ff9f0a?style=flat-square">
  <img alt="License" src="https://img.shields.io/badge/license-MIT%20%2B%20GPL--3.0-34c759?style=flat-square">
</p>

<p align="center">
  <a href="#install">Install</a> ·
  <a href="#features">Features</a> ·
  <a href="docs/USER-GUIDE.md">User guide</a> ·
  <a href="docs/TECHNICAL.md">Technical</a> ·
  <a href="#credits">Credits</a>
</p>

---

Shelf 6 is a standalone build of [Debrid Manager](https://gitlab.com/johninnld/debrid-manager-ps5) by JohninNL.
It runs as its own tile (`PPSA98476`) next to the original app, with its own account, queue, settings and download folder.
See the differences below for account and release requirements.

| | |
| --- | --- |
| ![Library](docs/ui/app-library.png) | ![Downloads](docs/ui/app-downloads.png) |
| ![Install](docs/ui/app-install.png) | ![Sign in](docs/ui/app-signin.png) |

## Features

### 2.6.0 source changes

- Downloads → Square on a queued job → Move to top, Move up or Move down. Running jobs stay in place.
- Browse → Details → Square saves a game for the current platform. Choose Watch list in the sort menu to see it again.
- Settings → Display → Language cycles through System, English and Czech. Some messages still fall back to English.
- The service checks this repository for updates. Release builds use PPSA98476.zip and a matching checksum.


| | Feature | What it does |
| --- | --- | --- |
| 🎮 | **Controller first** | The buttons you can press are always shown at the bottom. L1 / R1 switch pages, L2 / R2 jump a screen. |
| ☁️ | **Four services** | TorBox, Real-Debrid, Premiumize and AllDebrid. The menu shows only the ones you signed in to. |
| 📚 | **Live library** | Loads page after page by itself and stays current. Search, sort by title, size or date. Filter PS4, PS5, FPKG, PKG, PPSA. |
| 🔎 | **Search** | Look up a name on Knaben, BTDigg, RuTor and Torrents CSV, then add it to your service. |
| 🗂️ | **Browse** | PS5, PS4, PS3, PS2, PSVR and PSVR2 catalogs with posters, genres, year and rating. Cached-only filter. |
| 📱 | **QR sign-in** | Scan the code with your phone and approve. No typing. |
| ⬇️ | **Background downloads** | A service keeps downloading after you close the app or start a game. |
| 📦 | **Unpack archives** | ZIP, RAR (also multipart) and single-volume 7z. Asks for a password on screen. |
| 🔗 | **GFS links** | Direct links from hosts your services support, for downloads and streamed installs. |
| 🧩 | **Install screen** | `.pkg` through the console installer. Folders and images through ShadowMountPlus or Kraken Mount. Checks space and versions. |
| ⚡ | **Stream install** | A `.pkg` installs straight from your service while it downloads. Nothing saved first. |
| 💽 | **Disk images** | `.ffpkg`, `.exfat`, `.ffpfs`, `.ffpfsc` go straight to a connected drive. |
| 🤖 | **Auto install & clean up** | Optional: install when done, delete files after the console confirms. |

## How Shelf 6 differs from Debrid Manager

| | Debrid Manager | Shelf 6 |
| --- | --- | --- |
| Title ID | `PPSA83626` | `PPSA98476` |
| Data folder | `/data/debrid-manager` | own, separate |
| Download folder | app default | `/data/shelf6-downloads` |
| Service name | Debrid Manager | Shelf6 Manager |
| Service ports | upstream | `8094`–`8098` |
| Updates | in-app from upstream | in-app from this repo |
| Premiumize | built in | needs your own client ID |
| Home music | yes | left out |

Both apps can live on one console. Do not copy Shelf 6 into `PPSA83626`.

## What you need

- A jailbroken PS5 that runs homebrew (kstuff or HEN). Firmware 14.00–14.42 is supported.
- An ELF loader on port `9021` (elfldr or etaHEN). It starts the background service.
- **ShadowMountPlus** or **Kraken Mount** for the home screen tile, folders and images.
- An account with TorBox, Real-Debrid, Premiumize or AllDebrid.

## Install

1. Download `PPSA98476.zip` from [Releases](../../releases/latest) and unzip it.
2. Copy the `PPSA98476` folder to `/data/homebrew/PPSA98476` over FTP (port `2120`).
3. Set the file permissions to 755:

   ```
   SITE CHMOD 755 /data/homebrew/PPSA98476/eboot.bin
   SITE CHMOD 755 /data/homebrew/PPSA98476/sce_module/libc.prx
   SITE CHMOD 755 /data/homebrew/PPSA98476/assets/debrid-manager.elf
   SITE CHMOD 755 /data/homebrew/PPSA98476/assets/pkg-installer.elf
   ```

4. Let your mounter scan. **Shelf 6** shows up on the home screen. Open it with the ELF loader running.
5. Sign in again. Shelf 6 does not share accounts with Debrid Manager.

> If `PPSA98476` is already used by another title on your console, stop. Pick another ID.

## Privacy

- Sign-ins stay on the console and go only to the provider they belong to.
- The background service listens on `127.0.0.1` only.
- No telemetry.

## Repository

| Path | What |
| --- | --- |
| `src/` | Background service (C): downloads, queue, archives, installs |
| `title/` | The full-screen PS5 app (C++ / Vulkan / Dear ImGui) |
| `installer/` | Package installer payload |
| `tests/`, `title/tests/` | Host and title tests |
| `tools/` | Packaging scripts |
| `shelf/` | Shelf 6 build notes and `param.json` |
| `docs/` | User guide, technical notes, UI notes, upstream README |

Build steps are in [docs/TECHNICAL.md](docs/TECHNICAL.md#build). Shelf 6 notes are in [shelf/SHELF.txt](shelf/SHELF.txt).

## Legal

Shelf 6 contains no games, BIOS, firmware or keys. Use only content you own or are allowed to use.
Not affiliated with Sony, TorBox, Real-Debrid, Premiumize or AllDebrid. "PlayStation" and "PS5" are trademarks of Sony Interactive Entertainment Inc.

## Credits

- **Debrid Manager** by [JohninNL](https://gitlab.com/johninnld/debrid-manager-ps5) and contributors. This repo keeps its full history.
- **TorBox for PS5** by [roieeedouek](https://github.com/roieeedouek/torbox-ps5) and [temp-latif07](https://github.com/temp-latif07): download engine and Stream Install.
- UI kit, PS5 layer, Vulkan and RADV port by BlackBearReloaded and Mihawk. Vulkan examples by Sascha Willems.
- Full list: [shelf/LICENSES-IN-PACKAGE.txt](shelf/LICENSES-IN-PACKAGE.txt), [NOTICE](NOTICE), [LICENSE](LICENSE).
