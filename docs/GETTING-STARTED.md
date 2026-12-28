# Getting started

[Home](../README.md) · [Using Debrid Manager](USER-GUIDE.md)

Debrid Manager is a full-screen app on the PS5 home screen. You use it with the controller. It comes with a background service that does the downloading; the app starts that service by itself.

## Before you start

Have a jailbroken PS5 with these running:

- a **payload loader** that accepts ELF files on port 9021 (for example elfldr or etaHEN). The app uses it to start the background service, and the service uses it to install packages, so the loader must be running before you open the app. After a console restart, start the loader first.
- **ShadowMountPlus or Kraken Mount**, which puts homebrew titles from `/data/homebrew` on the home screen. The Install screen uses it too. Without it, `.pkg` files can still be installed through the console's own installer, but game folders and disk images need it.

You also need a network connection and at least one TorBox, Real-Debrid, Premiumize or AllDebrid account. A phone is handy for approving the sign-in, but nothing is typed or opened on it except the code.

## Install the app

1. Download `PPSA83626.zip` from the [latest release](https://github.com/johninnl-mirror/debrid-manager/releases/latest).
2. Unpack it on your PC. The result is one folder named `PPSA83626`.
3. Copy that folder to `/data/homebrew/PPSA83626` on the console (for example with an FTP client; the console's FTP server is usually on port 2120).
4. **Check the file permissions.** FTP uploads often lose them, and the app will not start without them. If your FTP client does not keep permissions, set `eboot.bin` and every `.prx` and `.elf` file to 755 with `SITE CHMOD 755 <path>`:

   ```
   SITE CHMOD 755 /data/homebrew/PPSA83626/eboot.bin
   SITE CHMOD 755 /data/homebrew/PPSA83626/sce_module/libc.prx
   SITE CHMOD 755 /data/homebrew/PPSA83626/assets/debrid-manager.elf
   SITE CHMOD 755 /data/homebrew/PPSA83626/assets/pkg-installer.elf
   ```

   Many clients have a command line or a "raw command" box for this; in a plain `ftp` client the command is `quote SITE CHMOD 755 <path>`.
5. Let your mounter pick it up, for example by starting it again or asking it to scan. **Debrid Manager** appears on the home screen.

The service, `debrid-manager.elf`, is inside the app. You do not send it to the console yourself. If you used an older Debrid Manager payload and Payload Manager still loads it automatically, update that entry from the current catalog (see [No payload loader](#no-payload-loader)) or turn its autoload off: the app starts its own service.

## Open it the first time

1. Make sure the payload loader is running, then open **Debrid Manager** from the home screen. The mark on the start screen turns while the app looks for its service. When none is running, the app sends the one it carries to the payload loader and waits for it to answer.
2. If something is missing, the start screen says what in plain words. With no payload loader it stays short and offers **Getting started** (the steps below) and **Try again**. For other problems, fix what it says, then choose **Try again** or open the app again.
3. The app opens on the first section. Up and down on the list of sections on the left choose a section, and the bottom of the screen always shows what each button does. Once a service is connected, its library loads by itself; L2 and R2 move a screen at a time, and **OPTIONS** has **Go to top** and **Refresh library**.

Closing the app does not stop the service: downloads and installs carry on. A console restart does, so start the loader again and open the app.

## No payload loader

When nothing answers on port 9021, the start screen says *Debrid Manager needs a background service, and can't find a payload loader to start it.* Choose **Getting started** (✕) to read the same steps in the app, and **○** to come back. The steps:

1. Run your jailbreak, so kstuff or etaHEN is active.
2. Make sure an ELF loader is running on port 9021, such as elfldr, or etaHEN with its ELF loader turned on.

The start screen looks again every couple of seconds. As soon as a loader answers, the app sends it the service and carries on by itself; if the service has started some other way, it carries on with that. **Try again** (□) does the same at once.

You can also let Payload Manager do it: add Debrid Manager to Payload Manager and let it load the service at start. Payload Manager's source for it is `https://raw.githubusercontent.com/johninnl-mirror/debrid-manager/main/payloads.json`. The app then finds the service already running and needs no loader to start it. A loader is still what lets the app replace an older service with the one it carries: if an older service is running and no loader answers, the app keeps using it and says so. Start a payload loader, or update Debrid Manager in Payload Manager, then reopen Debrid Manager.

## Connect a service

1. Without an account the app opens on **Connect a service** by itself. To add another one later, open **Settings → Accounts**.
2. Pick TorBox, Real-Debrid, Premiumize or AllDebrid and press ✕ to sign in. A card shows a QR code and a short code.
3. Scan the QR code with a phone, or open the address shown on a phone or PC and type the code. Approve access on the service's site.
4. The card shows a check mark when the service is connected, and the service appears in the list on the left. After your first account, **Done** opens its library. Repeat for other accounts.

The list on the left holds only the services you are signed in to. If a service no longer accepts the sign-in, it stays in the list with a red dot, and its screen takes you to **Settings → Accounts** to sign in again.

The code expires after a short time; choose **Try again** for a new one. Signing out of one service leaves the others connected, and asks first. Credentials are stored on the console; see [Security notes](TECHNICAL.md#security-notes).

## Updating

After the first install, updates come from inside the app. Every time it starts, the app checks for a new version and asks whether you want to update. Choose **Not now** to keep using the version you have; it asks again the next time it starts, and **Settings → Service and updates** has the same update. **Update now** downloads it, checks it and prepares it; the app then asks you to close it, and the new version is put in place while the app is closed. The service then starts the app again; if it does not, open it from the home screen. The first launch after an update shows **What's new**.

## Upgrading from 2.0.2 or earlier

Releases are published on GitHub (`github.com/johninnl-mirror/debrid-manager`). Versions 2.0.0, 2.0.1 and 2.0.2 look for updates at an address the project no longer has, so they cannot find a newer version by themselves. Install the latest version by hand once; from then on updates arrive in the app again.

- Download `PPSA83626.zip` from the [latest release](https://github.com/johninnl-mirror/debrid-manager/releases/latest), unpack it and copy the `PPSA83626` folder to `/data/homebrew/PPSA83626` over the old one, then check the file permissions as described above.
- Your accounts, queue and settings live in `/data/debrid-manager`, not in the app folder, so nothing needs to be moved.
- If you added Debrid Manager to Payload Manager from an older address, add `https://raw.githubusercontent.com/johninnl-mirror/debrid-manager/main/payloads.json` instead.

If you still have version 2.0.0, its tile is in `/data/homebrew/PPSA97630`. Version 2.0.1 gave Debrid Manager its own title ID, `PPSA83626`, because `PPSA97630` belongs to another app (TorBox Downloader), so the homebrew stores could not list both.

- Install the latest version as above. It arrives as a new **Debrid Manager** tile, next to the old one.
- Open the new tile and check that your accounts and downloads are there.
- Then delete the old tile (the one in `/data/homebrew/PPSA97630`). Debrid Manager never removes it itself, because on some consoles that folder holds TorBox Downloader instead.

## Upgrading from 1.x

Version 2.0 replaces the web page that older versions served in the console browser and to phones. The page, its address and its home-screen tile are gone: the background service now listens on the console itself only, so only the app on the console can reach it, and nothing is opened from a phone or PC.

- Stop the old payload if it is still running; the new service replaces a running older copy by itself.
- The old **Debrid Manager** tile under **Media** is no longer added or used. If you still have it, delete it from the home screen.
- Your accounts, queue and settings stay in `/data/debrid-manager` and carry over. Downloads stay in their folders.
- The app now carries the matching service and replaces an older running one by itself, so updating the app updates the service too.

If you are coming from TorBox for PS5 1.2.0 or earlier, stop its server first and remove its old tile if installed. Debrid Manager moves the old app data to `/data/debrid-manager` on first start, including queue and settings. The account sign-in flow changes to device codes.

Next: [find and manage downloads](USER-GUIDE.md).
