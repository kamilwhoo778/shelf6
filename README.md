# ➡️ Debrid Manager has moved to GitHub

## **New address: https://github.com/johninnl-mirror/debrid-manager**

- **Download:** [the latest release](https://github.com/johninnl-mirror/debrid-manager/releases/latest)
- **Report a problem:** [issues on GitHub](https://github.com/johninnl-mirror/debrid-manager/issues)

New versions and source code are published on GitHub only. Version 2.5.0 is the last one on GitLab.

**Already have the app?** You don't need to install it again. Versions 2.0.1 to 2.4.1 update to 2.5.0 from this page, and 2.5.0 finds every newer version on GitHub by itself.

**Using Payload Manager?** Replace the old address with `https://raw.githubusercontent.com/johninnl-mirror/debrid-manager/main/payloads.json`.

This page stays online so that older versions can still update. Everything below describes 2.5.0 and is no longer kept up to date.

---

# Debrid Manager for PS5

**Your TorBox, Real-Debrid, Premiumize and AllDebrid libraries on the PS5, downloaded and installed with the controller.**

Debrid Manager is a full-screen app on the PS5 home screen. Sign in to your debrid accounts, browse what is in your cloud, download it to the console and install it, without a PC or a phone page in between. Downloads run in a background service, so they carry on when you close the app or start a game.

| | |
| --- | --- |
| ![The TorBox library: two columns of cards with filter chips, search and sort](docs/ui/app-library.png) | ![The Downloads screen: three running transfers with progress bars, speed and time left, and the speed history of the focused one](docs/ui/app-downloads.png) |
| ![The Install screen: packages, game folders and disk images with their icons, version, size and state](docs/ui/app-install.png) | ![Signing in: a QR code and a short code on the PS5 screen](docs/ui/app-signin.png) |

*Rendered by the app's preview tool on a Mac from sample data; on the PS5 it looks the same. The names and the sign-in code are made up.*

## What it does

- **Made for the controller.** The whole app is driven with the controller, and the buttons you can press are always shown at the bottom of the screen. The left menu shows only the services you are signed in to; it moves with up and down, and L1 and R1 switch platforms in Browse and pages in Settings.
- **Your whole library, loaded for you.** The cloud library of each connected service loads by itself, page after page, and keeps itself current while you look at it, so new downloads show up. There is no Load more button. Search it, sort it by title, size or date, and narrow it with PS4, PS5, FPKG, PKG and PPSA filters (these look at names, they do not check a package). L2 and R2 move a screen at a time. Go to top and Refresh library are in OPTIONS.
- **Search for games.** Look up a name on Knaben and BTDigg and add what you find to your service. What TorBox or Premiumize already has can be downloaded or installed straight away. Search and Browse check new Real-Debrid and AllDebrid transfers after three seconds and open the files if ready.
- **Browse PS5, PS4, PS3, PS2, PSVR and PSVR2 releases.** Enter the eight-digit code in Settings → Display to add Browse after Search. Browse starts on PS5. Press L1 or R1 to switch platforms. Press Square after upgrading to load the new platform tags and GFS links. The console saves the catalog on unlock and fetches it again only with Refresh (Square). Missing posters download in the background, starting with the games on screen. Refresh keeps saved artwork. Search locally, filter by genre, or sort by year and rating. Signed-in TorBox and Premiumize accounts check torrent hashes independently. Use Cached only to see confirmed matches, or OPTIONS → Check cache again to update availability without downloading the catalog. Pick a release and service. Add and view files opens a cached release with individual file actions, streamed installation for eligible packages, and Download all for folders. Other releases transfer to the selected library first. Hide Browse again in Display.
- **Sign in without typing.** Scan the QR code on the screen with a phone and approve it there.
- **Downloads that keep going.** Download one file or a whole item. Downloads continue with the app closed. On the author's wired PS5 a 17.4 GB package finished in 190 seconds, about 91 MB/s, with the app closed. Your speed depends on the provider, your network and the storage you save to.
- **Archives unpacked for you.** ZIP and RAR files are unpacked after the download, including multipart RAR, and the app asks for the password on screen when an archive needs one.
- **GFS links in Browse.** See the hosts supported by your signed-in services. Use **View files** to check direct links for downloads and streamed package installs. TorBox Web Downloads and Premiumize GoFile transfers go to your library first.
- **An Install screen.** Finished downloads are listed with their icons. Packages (`.pkg`) go through the console's own installer. Game folders and disk images are added to your library through ShadowMountPlus or Kraken Mount, and a game folder is made runnable when it is installed. The app checks free space and warns about a game that is already installed, an older version, or a patch without its base game.
- **Install and clean up by themselves, if you want.** Two settings, both off by default: install packages automatically when they finish, and delete the downloaded files after the console confirms the install.
- **Install disk images directly.** Choose Install on a .ffpkg, .exfat, .ffpfs or .ffpfsc file and select a connected drive. The list updates as drives are connected or removed. Follow it in Downloads. Your mounter registers the finished image where it was saved. Keep the drive connected to play. Triangle on a file still downloads it normally.
- **Updates from inside the app.** The app checks for a new version when it starts and asks whether to install it. What's new appears after an update.

## What you need

- A jailbroken PS5 that runs homebrew, set up the usual way (kstuff or HEN). Firmware 14.00 to 14.42 needs version 2.2.2 or newer.
- An ELF loader listening on port 9021, such as elfldr or etaHEN. The app uses it to start its background service, so it should be running before you open the app. If none answers, the app says so, offers a **Getting started** page and carries on by itself once one does. Payload Manager can load the service at start instead ([how](docs/GETTING-STARTED.md#no-payload-loader)).
- **ShadowMountPlus or Kraken Mount** for the home screen, game folders, images and automatic package installs. Start one mounter at a time. Install shows its name and version. With Kraken Mount, close Debrid Manager when prompted so scanning can resume. Packages can also be installed manually through the console's installer without a mounter.
- An account with TorBox, Real-Debrid, Premiumize or AllDebrid. The subscription is separate from this app.

## Install

1. Download `PPSA83626.zip` from the [latest release](https://github.com/johninnl-mirror/debrid-manager/releases/latest) and unzip it. You get one folder, `PPSA83626`.
2. Copy that folder to `/data/homebrew/PPSA83626` on the console over FTP (the console's FTP server is usually on port 2120).
3. **Check the file permissions.** FTP uploads often lose them, and the app will not start without them. Unless your FTP client keeps permissions, set `eboot.bin` and every `.prx` and `.elf` file to 755:

   ```
   SITE CHMOD 755 /data/homebrew/PPSA83626/eboot.bin
   SITE CHMOD 755 /data/homebrew/PPSA83626/sce_module/libc.prx
   SITE CHMOD 755 /data/homebrew/PPSA83626/assets/debrid-manager.elf
   SITE CHMOD 755 /data/homebrew/PPSA83626/assets/pkg-installer.elf
   ```

4. Let ShadowMountPlus or Kraken Mount scan. **Debrid Manager** appears on the home screen. Open it, with the ELF loader running.

[Getting started](docs/GETTING-STARTED.md) has the details, the first sign-in and what to do when coming from an earlier version. Coming from 2.0.0? The app has a new title ID, so 2.0.1 is installed by hand once as a new tile; delete the old one afterwards. [Using Debrid Manager](docs/USER-GUIDE.md) covers browsing, downloading, installing, storage and updates. After the first install, updates are made from inside the app.

## Good to know

- The library shows what is already in your connected services. Add torrents, magnets and transfers on the provider's own website or app, and they show up here.
- **Install** is the main button for a `.pkg`: the PS5 installs it straight from your service while it downloads, so nothing is saved first and only the installed game takes space. It goes on with the app closed. **Download** is still there when you want to keep the file.
- Unpacking archives and deleting successfully unpacked originals are on by default and can be changed in Settings.

## Privacy and security

- Your sign-ins stay on the console, in the service's data folder `/data/debrid-manager`. Each one is used only with the provider it belongs to.
- The background service listens on the console itself (`127.0.0.1`), so only programs on the console can reach it. There is no web page for a phone or browser.
- There is no telemetry. The app talks to your providers and the download servers they point to, and to GitHub to check for updates and download them.

More in the [security notes](docs/TECHNICAL.md#security-notes).

## Building

`./build.sh host`, `payload` and `package` build the service for a PC or for the console. On an Apple Silicon Mac, `./build.sh title` builds the release: the service, the title that carries it, and `build/PPSA83626.zip` with its `.sha256`. A release needs this app's Premiumize client ID as a build setting. See the [technical reference](docs/TECHNICAL.md#build) for the steps and requirements, the [interface notes](docs/UI.md) for the design, and the [architecture notes](docs/NATIVE-TITLE-ARCHITECTURE.md) for how the app and the service fit together. The title's own folder is described in [title/README.md](title/README.md).

## Origin, credits and licences

Debrid Manager is a fork of [TorBox for PS5](https://github.com/roieeedouek/torbox-ps5). It builds on that project's resumable background download engine and Stream Install work. The upstream project and [temp-latif07](https://github.com/temp-latif07) are credited for that foundation. The full-screen app, the unified libraries, QR sign-in, archive preparation, installing through ShadowMountPlus and in-app updates are additions in this fork.

Debrid Manager is MIT licensed ([LICENSE](LICENSE)). The lines that still come from TorBox for PS5, which was published without a licence, stay with their authors; [NOTICE](NOTICE) lists where they are, together with the UnRAR notice. The credits and the licences of the libraries and the interface kit it uses are in the [technical reference](docs/TECHNICAL.md#credits-and-license). The app lists them under Settings, About.

Debrid Manager is not affiliated with or endorsed by Sony, TorBox, Real-Debrid, Premiumize or AllDebrid.
