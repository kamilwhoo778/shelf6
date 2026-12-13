# Using Debrid Manager

[Home](../README.md) · [Getting started](GETTING-STARTED.md)

Everything is done with the controller. Up and down on the list of sections on the left (TorBox, Real-Debrid, Premiumize, Downloads, Install and Settings) choose a section. **L1** and **R1** switch the pages of Settings (Accounts, Downloads, Display, Service and updates, About), wherever the focus is, and do nothing in the other sections. The bar at the bottom of the screen always shows what each button does right now. **✕** selects, **○** closes a panel or dialog or, on a screen, moves back to the list of sections, and **OPTIONS** opens the menu (it can close the app).

**△** and **□** also work while the list of sections has the focus: in a signed-in TorBox, Real-Debrid or Premiumize they open Search and Sort, **△** clears finished downloads in Downloads and looks again in Install, and the bar at the bottom shows which are available.

![A TorBox library: two columns of cards, the focused one lifted](ui/app-library.png)

*Rendered by the app's preview tool on a Mac from sample data; on the PS5 it looks the same. The names are made up.*

## Find a download

Open **TorBox**, **Real-Debrid** or **Premiumize**. Each service has one library: TorBox combines torrents, web and usenet; Real-Debrid combines torrents and download history; Premiumize shows cloud items and unresolved transfers as download items. Entries are cards in two columns. Paths inside an item are preserved when downloaded; you do not browse a separate cloud folder tree.

- **△ Search** opens the on-screen keyboard. The search covers the selected service; switch its scope to **All providers** to search every connected service.
- **□ Sort** offers title, size or date, in either direction. Unknown values stay last.
- **PS4, PS5, FPKG, PKG and PPSA** are filter chips above the cards: move to one and press ✕ to turn it on or off. PS4 and PS5 together include either platform; the other chips narrow the set further. PKG matches `.pkg` names and PPSA matches PS5 title IDs. These filters inspect names and included filenames, so they do not prove package type or compatibility.
- **L2 / R2 Page** move a screenful of cards up or down; hold them to go faster. Holding up or down also speeds up after a moment. **Options → Go to top** jumps back to the first card, and **Options → Refresh library** asks the services again.

Your whole library loads by itself, page after page, for every connected service: there is nothing to press and no Load more. A line at the end of the cards reads "Loading your library… N so far" until the last page has arrived, and search and the filters take in each page as it comes. If a page fails, what has loaded stays, the library says which service stopped, and **Options → Refresh library** goes on from that page. A service that is not signed in shows a card that takes you to **Settings → Accounts**.

The library refreshes itself while you look at it, so a download you add in the cloud shows up without pressing anything. When you select a service and its list is more than a minute old, every couple of minutes while it is on screen, and when the app comes back to the front, it asks for what is new (sorted by date with the newest first, new entries go to the top); a short note such as "2 new in TorBox" says so, and a small line under the entry count tells how fresh the list is ("Updated just now", "Updated 3 min ago"). Every quarter of an hour it also reads the whole list again in the background, which is when an item you deleted in the cloud disappears. Your place stays where it is: the card you are on, an open panel, the search and the sort are not touched. If a refresh fails it says nothing and tries again at the next round. **Options → Refresh library** reloads everything at once.

## Download and manage files

Press ✕ on a card to open its details: the files with their sizes, **Download all** (or **Download**), and for TorBox **As one ZIP** where supported. A confirmation names the destination folder and the free space before anything is queued; **□ Choose folder** picks another one. If the selection does not fit where it was going, nothing is queued and a **Not enough space** question opens instead (see *Storage, archives and completed entries*). **Download all** keeps the item's internal paths under a folder named for the item.

**Downloads** is the queue. Each transfer is a card with an amber progress bar, its state, speed and time left, and for the focused one a short speed history. ✕ does the card's main action (pause, resume, retry, enter password, remove from list, stop), **□** lists every action (move to another folder, cancel and so on; cancelling asks first), and **△** clears finished entries. A download that stopped because the drive is full says so, and ✕ on it is **Choose another drive**. A password protected archive asks for its password on screen. Closing the app does not stop downloads.

**Remove from list or delete the files.** For a download that is finished, failed or paused (not one that is running, waiting or unpacking), **□** lists **Remove from list** and **Delete downloaded files** side by side. **Remove from list** only forgets the entry; the files stay on the console. **Delete downloaded files** deletes everything that download left, the unpacked files and any archives that were kept, and asks first: "Delete the downloaded files of Lantern Keeper (12.3 GB)? The installed game stays on your console." (or "It is not installed, so you would need to download it again." when it is not installed). Choose **Delete**, or **Keep** to leave everything as it is. When it is done the entry leaves the list, a note says how much was freed ("Freed 12.3 GB") and the free space at the top is updated. If it cannot be deleted, the note says why and nothing is deleted: it is still being downloaded or worked on, another download into the same folder is still running, the files are being installed, or the console runs the game from these files (see *Clean up the Install list*).

A `.pkg` file can also offer **△ Install** (Stream Install) in the file list when shsrv is running. It streams into the PS5 installer without keeping the package as a separate download. Check the PS5 download list for the final installation status. You can instead download the `.pkg` normally and install it from the Install screen.

## Install games and packages

![The Install screen: packages with their icon, kind, version, size and state](ui/app-install.png)

When a download finishes (and is unpacked), the **Install** screen lists what it holds: packages (base games, patches and DLC), game folders and disk images, with their icons. A finished download's own **Install** button in Downloads opens this screen on that download.

- Press ✕ on a card for the details, with the game's artwork behind the panel. **Install** sends a package to the console's installer. **Add to library** takes a game folder or disk image and asks which drive it goes to; each drive shows its free space and the last one you used is preselected. A game folder's files are made runnable (mode 0777, as the console expects) just before it is copied and again on the copy, which is checked afterwards, so its `eboot.bin` and modules can start. If the copy cannot be made runnable, the item says which file. **△** looks for things to install again.
- While something installs, the screen shows the current one, how many wait and **Cancel**. A failed install keeps its files, says why, and offers **Retry**. **Cancel all** asks first.
- A finished download stays on this screen when you remove it from Downloads (**Clear finished**, automatic removal) and after the service restarts. **Remove from list** takes an item off the screen after a question; it never deletes the files. See *Clean up the Install list* below to delete them.
- The app checks before it starts. There must be room on the destination (the size plus a margin). Something already installed is marked, and installing the same or an older version asks you to confirm. A patch or DLC without its base game says so and offers to install the base game first when a finished download has it. A download that is still being downloaded, unpacked or moved cannot be installed yet.
- **ShadowMountPlus** does the installing when it is running. Without it, `.pkg` files still go through the console's own installer (shsrv) and the app reads what the console records to tell whether something is installed; game folders and disk images need ShadowMountPlus, and a banner says what works.

Two settings in **Settings → Downloads** automate this:

- **Install automatically after download** (off by default): packages that finish downloading go to the installer by themselves, base games before patches before DLC, even with the app closed. This needs ShadowMountPlus; without it the row says "Needs ShadowMountPlus" and nothing is installed by itself. Game folders and disk images are never added automatically, and what is already installed is skipped.
- **Delete after successful installation** (off by default): the downloaded files of an item are deleted only after the console confirms the installation. If it cannot be confirmed (a different version, a failed install, a game that runs from the downloaded files), the files are kept and the item says why ("Installed, files kept: ..."). After a clean-up the item shows "Installed and cleaned up".

### Clean up the Install list

You do not need to open an item's details to clean up. With the card focused, press **OPTIONS** (the menu button) and choose:

- **Remove from list**: the item leaves the list after a question; its downloaded files stay on the console.
- **Delete downloaded files**: deletes the item's package, game folder or disk image from the download folder, after a question that names the size, for example "Delete the downloaded files of Lantern Keeper (12.3 GB)? The installed game stays on your console." (or "It is not installed, so you would need to download it again."). **Delete** is the red choice and **Keep** is chosen first. When it is done the item leaves the list, a note says "Freed 12.3 GB" and the free space shown at the top is updated.
- **Clear installed from list**: every installed item leaves the list at once, after a question. Nothing is deleted.

In an item's details the same two are on **△ Remove from list** and **□ Delete downloaded files** (the bar at the bottom shows the ones that are possible for that item). An item that is being installed or waiting to be installed offers neither: cancel it first. An item whose files were already removed after the install only offers **Remove from list**.

What is deleted is only the item's own files in the download folder, one item at a time, and never anything else on your console. A game that ShadowMountPlus runs straight from the downloaded files is never deleted: the note says "The console runs this game from these files, so they stay." The same goes for anything that is not in the download folder, a link, or another drive. **The app never uninstalls a game.** To uninstall a game, do it on the console itself (its Options menu on the home screen).

## Storage, archives and completed entries

Open **Settings → Downloads** to choose the default folder (`/data/debrid-downloads` initially), including supported `/data`, USB and extended-storage paths, with the folder picker. Downloads already running keep their destination.

**Free space.** The top line of every screen shows the free space of the drive the default folder is on: "179 GB free". While downloads or unpacking are still to arrive on that drive, it reads "179 GB free after downloads": the figure is what will be left once the queue is done, so it no longer sits still while a big file fills the drive. If the default folder is not on the internal storage the drive is named ("USB 0: 179 GB free"). On the **Downloads** screen, one line under the status says both numbers: "Internal storage: 412 GB free now, 179 GB after the queue".

**Checked before anything starts.** Before a download is queued the app works out what it really needs: the size of the download plus, for a ZIP or RAR that will be unpacked, room for what comes out of it. It rounds up to the drive's allocation unit the way the drive does (many small files take more than their sizes add up to), and keeps a small reserve (256 MB). A single file of 4 GB or more is refused on a FAT32 drive, which cannot hold it; format the drive exFAT, or choose another one. This includes a file inside a ZIP or RAR: the archive is looked into before it is unpacked, and if it holds one that big it stays as downloaded and you are offered another drive. While an archive is unpacking, what comes out of it counts as taken, and a download that is still running keeps its room: neither takes it from the other. Before unpacking, the real unpacked size is read from the archive itself without unpacking it; if it does not fit, the archive stays where it is, nothing is half unpacked, and you are offered another drive.

**It never just says no.** If what you chose does not fit the default folder, a **Not enough space** question opens: how much is needed and how much is free, then the other drives that would hold it, the roomiest first and already chosen. ✕ queues everything there, in that drive's usual download folder (with the same folder name, made if it is not there yet). **Choose a folder…** opens the folder picker, and **Cancel** queues nothing. When no drive has room it says how far the roomiest one is from enough, and offers only the folder picker and Cancel. A download that stopped part way because the drive filled up in the meantime gets the same question from **Choose another drive** in Downloads, and carries on from where it stopped on the drive you choose.

ZIP and RAR unpacking is on by default, including supported passwords, multipart RAR and up to three nested levels beyond the downloaded archive. Successfully unpacked archives are removed by default. Change these settings if you want to keep originals or disable automatic unpacking. Missing parts, password prompts and extraction failures stay visible for action.

**Automatically remove completed entries** is off by default. If enabled, future fully successful jobs leave the list after 30 seconds; files on disk stay. **Clear finished** in Downloads also affects the list, not saved files. Unfinished and failed entries remain for review. The same page sets connections per file, files at a time and the date format.

## Display, updates and reconnection

**Settings → Display → Reduce motion** stills the moving backdrop, the shimmer on progress bars and the other animations.

**Settings → Service and updates** shows the service's version and whether a newer release is available. **Update now** prepares a new version of the app, then asks you to close the app to finish; the service installs it while the app is closed and starts the app again. The same page can install a newer service. **Settings → About** has the version, **What's new** and the licences. What's new also opens by itself the first time you start a new version.

After a console restart, start your payload loader and open the app: it starts the service again. Unfinished downloads resume from partial files. If the app reports that the service is not running, it tells you what to do; with no payload loader it offers **Getting started** and carries on by itself once a loader answers ([details](GETTING-STARTED.md#no-payload-loader)).

For service details, limitations and troubleshooting data, see the [technical reference](TECHNICAL.md).
