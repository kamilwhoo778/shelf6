# Technical reference

For installation and everyday use, see [Getting started](GETTING-STARTED.md) and [Using Debrid Manager](USER-GUIDE.md). This reference covers the process split, the service, transfers, builds and the API. The design of the interface is in [UI.md](UI.md); what is implemented and what still needs a console is in [NATIVE-TITLE-ARCHITECTURE.md](NATIVE-TITLE-ARCHITECTURE.md).

## Process split and IPC

Two programs make up Debrid Manager, and a small helper that the service starts to talk to the console's installer (see
*Direct install*):

- **The title** (`PPSA83626`, `title/`): the full-screen interface. It draws the screens, takes the controller and
  nothing else. It never downloads, never holds a provider credential and never writes `/data/debrid-manager`.
  Its own state is a few preferences (sort order, filters, Reduce motion, which services the list on the left showed last).
- **The service** (`debrid-manager.elf`, `src/`): a resident payload that owns the queue, transfers, extraction,
  direct installs, installs through ShadowMountPlus, the provider requests and link refresh, the credentials and the
  title's updates. Provider resolution stays here so that retries and resumed downloads work while the title is
  closed.

**Starting the service.** The title carries the service as `/app0/assets/debrid-manager.elf`. On every launch it asks
`GET /api/health` on ports 8089 to 8098 and accepts an answer only when `"app"` is `Debrid Manager`. When none
answers it streams the bundled ELF to the payload loader at `127.0.0.1:9021` (once per launch) and waits up to 15 s for
the health answer; a successful send alone proves nothing. When the running service reports an older `version` than the
bundled one, it sends the bundled ELF once per launch and the service's single-instance lock replaces the old copy.
Closing the title never stops the service. After a console restart the loader has to be started again.

**Talking to it.** Loopback HTTP and JSON, nothing else. The service binds `127.0.0.1` only. Only the host build has an
override (`DEBRID_LISTEN_ANY=1`, for debugging from another machine); it is compiled out of the console payload, which
never listens beyond loopback. Every request of the title carries `X-Debrid-Manager: 1` and
`X-Debrid-Manager-Title: <version>`; the first is required by every `POST` (a web page cannot add it without CORS),
the second tells the service the title is open (see *Health and title presence*). `DM_PROTOCOL` (`src/app.h`, 1) is the
version of this API; `GET /api/health` reports it. The title's client is `title/examples/debridmanager/core/client.cpp`
and every call it makes is in this table, with the tests, ShadowMountPlus's use and a few diagnostics:

| Route | What it is for |
|---|---|
| `GET health` | the service is there, its version, protocol, port and when the title was last seen |
| `GET status` | which services are signed in and who the user is (see *The account status*), the default folder |
| `GET list`, `GET rd/*`, `GET pm/*`, `GET ad/*` | the libraries (TorBox, Real-Debrid, Premiumize, AllDebrid) |
| `GET/POST signin`, `POST signin/cancel`, `POST logout` | device-code sign-in |
| `POST download`, `POST install`, `POST install/check`, `POST install/answer`, `POST stream`, `GET streams`, `POST stream/remove`, `POST stream/clear` | downloads and direct installs |
| `POST installer/attach` | the installer helper only, with its one-time key (see *Direct install*) |
| `GET jobs`, `POST jobs/<action>` | the queue: pause, resume, cancel, remove, retry, password, move |
| `GET/POST settings`, `GET space`, `GET dirs`, `POST mkdir` | settings, the room on a drive (see *Disk space*) and the folder picker |
| `GET installs`, `GET installs/destinations`, `GET installs/icon`, `GET installs/art`, `POST installs/add`, `POST installs/cancel`, `POST installs/dismiss`, `POST installs/delete`, `POST installs/rescan` | the Install screen (see *Installing finished downloads*) |
| `GET update` | whether a newer release is out (the app itself uses `title/update`) |
| `GET/POST title/update` | the title's update (see *Title updates*) |
| `GET log`, `GET sha256`, `POST quit` | diagnostics: the log tail, a file's checksum, and `quit` (stops a running copy; a new copy asks an old server on the legacy port this) |

The phone and browser page is gone since 2.0: the service serves no page and no files (`GET /` and every other address
outside `/api/` and the install streams is a 404), and it can only be reached by the app on the console.

**Release layout.** Releases are published on GitHub, in the project
[`johninnl-mirror/debrid-manager`](https://github.com/johninnl-mirror/debrid-manager) (number `1515296719`). A release
carries its files as assets: `PPSA83626.zip` (the title with the service inside it) and its
`PPSA83626.zip.sha256`, and the standalone `debrid-manager.elf`, `SHA256SUMS` and `payloads.json` for Payload Manager's
catalog. The update check reads `GET https://api.github.com/repositories/1515296719/releases?per_page=5`: a JSON array,
newest first, whose first release that is not a `prerelease` is the latest (`tag_name`, `name`, `published_at`,
`assets[]`). The project is addressed by its number, which stays the same when it is renamed and which nobody else can
take. Each asset has a `name`, a `size` and a `browser_download_url`, an address on github.com that answers with a
redirect to the file on githubusercontent.com (the download follows it, checking each address). The title package's
checksum is the content of its `PPSA83626.zip.sha256` asset (`<64 hex>  PPSA83626.zip`), or, when a release has no such
asset, the package's line in its `SHA256SUMS` asset. A release's assets are never replaced or re-uploaded after it is published, so the published checksums stay
valid. The service has no update of its own in the app: the title carries it and replaces an older one that runs, so a
title update brings the new service. A copy that Payload Manager loads at start is updated there, from its catalog
(`payloads.json`, which carries the ELF's checksum).
On the console the live title is `/data/homebrew/PPSA83626`; during an update the service also makes
`.PPSA83626.staged` and keeps `.PPSA83626.previous`.

## Services in detail

### The account status

`GET status` answers at once from what the console knows, and never waits for a service. `src/accounts.c` asks each service in
the background who the user is, and keeps the answer. For each service `providers.<id>` holds:

| Field | Meaning |
|---|---|
| `logged_in` | a sign-in is stored on the console. The app lists a service on the left when this is true, and only then |
| `refused` | the service rejected the stored key itself. Only signing in again helps; the app says so and offers it |
| `user` | who the user is, or `null` until the service has said so |
| `user_error` | why that is not known, in readable words; empty while the service is still being asked |

`refused` is set only by an answer about the key: HTTP 401 from TorBox, HTTP 401 from Real-Debrid after renewing the token also
failed, "authentication failed" from Premiumize, `AUTH_BAD_APIKEY` or `AUTH_MISSING_APIKEY` from AllDebrid. A failed connection, a
403, an ended subscription or a blocked address never sets it: the service stays as it was, with its own message. An answer that
accepts the key clears it. `GET signin` has `finished`: this sign-in has stored its key (when signing in again, `logged_in` is
already true because of the old one).

### Browse catalogs

The service fetches `/api/igdb/export.csv` and `/api/gfs/export.csv` from `https://rutracker.johninnl.dev`. Browse refreshes both in the background and keeps the last valid CSV for each. A catalog can be up to 32 MiB after decompression (`CATALOG_MAX` in `src/api.c` and `kMaxCatalogBytes` in the title's `browse.hpp`, which have to stay equal). The service answers 413 for a larger one, and Browse then says that the catalog is too large. Host tests set `BROWSE_API_BASE` to use the mock server. IGDB uses the primary platform and exact semicolon-separated tags in `platforms`. The GFS rows follow the torrent rows and never enter a torrent cache batch. Host support comes from the four service flags, intersected with signed-in accounts before grouping. A GFS row can bring its own details in optional columns with the IGDB export's names: `igdb_id`, `igdb_title` (only searched), `igdb_description`, `igdb_genres`, `igdb_developers`, `igdb_publishers`, `igdb_game_modes`, `igdb_release_date`, `igdb_release_year`, `igdb_rating` and `igdb_poster_url`. What it leaves empty comes from the IGDB row with the same `igdb_id`. A row without an ID gets those details only on an unambiguous exact title and platform match. Rows with the same ID on a platform are one game. 2.5.0 and older ignore these columns.

Browse shows verified rows per service. Transient errors and malformed batches retry at the same offset with a smaller batch. A rate limit or authentication failure stops that service. The latest pass writes counts, reply status and timings to `browse/cache-torbox.log` and `browse/cache-premiumize.log` under the title data folder. The service logs its own upstream and response codes. No credentials, file names or hashes are included.

The poster cache uses the original URL as the key. PlayStation artwork is requested at up to 600 × 900. Existing full-size covers up to 4,194,304 pixels and 3,072 pixels per side can also be decoded. The title prioritizes visible posters while torrent cache checks run.

Each GFS release keeps its ordered `download_urls` array. The repeated first URL in `download_url` is checked and never queued twice. Legacy single rows with a complete numbered sequence are grouped by package, canonical host, label and service flags. Each part keeps its own cache check and Web Download ID.

The service checks the selected TorBox URL through `webdl/checkcached`. Only an explicit add calls `webdl/createwebdownload`. The title follows the returned ID using `browse/web-status`. A present item with files needs a working `requestdl` response before Browse opens it. Processing alone is insufficient. Premiumize queues GoFile and validates EnergyCDN links for direct files. The `pmgfs` stream source retains the file index and original host link for renewal. Direct-link replies expose names and sizes only. Ready files go through the library’s normal install checks.

### TorBox

- Every download link is asked for when a download starts, and asked for again whenever the download has to retry,
  so a retry never depends on an old link.
- A TorBox download server that fails or stalls is replaced: the download asks TorBox for a fresh link and
  continues the partial file.

### Real-Debrid

The title requests 100 torrents per page. Larger responses can omit links on completed torrents.
Open a completed torrent by ID to obtain its files even when its listing has no links.
Search and Browse check a newly added torrent once, three seconds after the add succeeds.
Real-Debrid uses `rd/info`. AllDebrid uses `ad/info` for the newly added ID and requests its file tree
if the status is ready. Both use the normal library file picker and install confirmation.

- The sign-in is Real-Debrid's device code flow for open-source apps. The token it gives runs out after a few
  hours, so the console also keeps what renews it (in `realdebrid-refresh.txt`) and renews the token before it runs
  out or when Real-Debrid refuses it. When a renewal is refused for good, the error says to log in again.
- Real-Debrid gives one link per *selected* file of a torrent; the title pairs them, so *Download* next to a file
  fetches that file and *Download all files* keeps the torrent's folder structure. When the counts differ (the
  files were packed into an archive), the links are listed on their own.
- A download asks Real-Debrid to unrestrict its hoster link when it starts, and again on every retry: direct links
  expire, so none is kept on disk. Direct links are kept in memory only.
- The app stays under Real-Debrid's limit of 250 requests a minute and waits out HTTP 429. Errors are shown as text,
  for example "bad or expired API token", "permission denied (is the account premium?)", "unsupported hoster" or
  "traffic exhausted".
- Not included: adding torrents or magnets and selecting files. Do those on real-debrid.com.

### Premiumize

- The sign-in is Premiumize's device code flow. It uses this app's Premiumize OAuth client ID, a build setting (see
  *Build*); the client secret is not used. Premiumize documents no way to renew the token, so when it is refused the
  error says to sign in again.
- Each cloud object is one download item. *View files* uses the same file panel as TorBox, with the total size,
  individual downloads and *Download all files*. Internal paths are kept inside `<destination>/<item name>/...`;
  there is no cloud folder browser or Cloud button.
- *Transfers* lists your transfers with their state. A finished transfer that is one file can be downloaded (or
  installed, for a `.pkg`); one that made a folder has *Show files* and *Download all files*.
- A file's download link is asked for when its download starts, so links are never kept in the queue. A hoster
  link in the link box is resolved by Premiumize into the files it would download, and each is queued on its own.
- Errors are shown as text, for example "unsupported host", "host temporarily unavailable" or "Premiumize account
  limit reached".
- Not included: adding transfers. Do that on premiumize.me.

### AllDebrid

- The sign-in is AllDebrid's PIN: the QR code opens alldebrid.com with the PIN filled in, and approving it there hands the console a
  key of its own. No client ID is needed. The key can be removed on alldebrid.com, under the account's API keys.
- AllDebrid answers with HTTP 200 also when it refuses something, so the app goes by the error code in the answer, never by the
  HTTP status, and shows it as text, for example "This needs a premium AllDebrid account" or "AllDebrid does not allow this
  connection (VPN or server)".
- *Torrents* and *saved links* are one library, newest first. AllDebrid gives the whole list at once: page 1 asks for it, the other
  pages come from memory. What is in a torrent is a separate question, asked for 50 torrents at a time and remembered, because a
  finished torrent does not change. A list waits at most 10 seconds for that; what is missing comes with the next one, or when the
  torrent is opened.
- A file's direct link is asked for when its download or install starts, and again on every retry; none is kept on disk. A file that
  AllDebrid still has to prepare is asked for every 5 seconds: a download or a queued install waits up to 2 minutes for it, and a
  package that was just chosen says after 12 seconds that it is not ready yet.
- All calls share one queue of 8 a second, below AllDebrid's limits of 12 a second and 600 a minute. HTTP 429 and 503 hold every
  call back.
- A result of the search is added with its magnet (`POST /api/search/add`). With `action=open` the answer also holds the item as its
  library lists it, TorBox's in `data` and Premiumize's in `transfers`, and the app opens its files in the library's own panel. It
  asks for the item up to four times, 0.7 s apart; without it the answer is still a success, because the item is in the library.
  AllDebrid has no call that says what it already has, so nothing is said about that in the search, and the torrent is downloaded
  or installed from the library.
- Not included: adding links, and choosing between the qualities of a streaming video. Do that on alldebrid.com.

## Speed

Measured on the console (firmware 13.60) on the owner's network:

| Connections | TorBox | Real-Debrid |
|---|---|---|
| 8 | 51 MB/s | 85 MB/s |
| 16 | 71 MB/s (100 on another CDN server) | 84 MB/s |
| 24 | 58 MB/s | 83 MB/s |
| 32 | 68 MB/s | 78 MB/s (only about 24 connections allowed) |

This is about downloads. Direct installs find their own number (see *Direct install*).

**16 connections (or *Auto*, which ends up at 16) is the best setting.** Real-Debrid is already at its best with 8.
The server you get matters more than the setting.

Whatever the setting is, a download never uses more connections than were measured on the console without one refused request:
8 for Premiumize and 8 for AllDebrid. Real-Debrid says itself how many a file may have.

- The console gives sockets a 64 KiB receive buffer by default, which held one connection at about 1.2 MB/s. The
  app asks for up to 2 MiB; the console grants 512 KiB.
- Writes go through their own thread in blocks of up to 2 MiB, so a slow disk never holds up the network.
- USB drives (usually exFAT) are written strictly in order, which exFAT needs to stay fast.
- If you get much less, check the console's own link first (the service cannot be reached from the network, so there is
  no speed test to open from a PC any more).

## Direct install: install a `.pkg` while it downloads

**Install** on a `.pkg` file gives the package to the PS5's own installer, which reads it straight from the service (an
address on `127.0.0.1`) while it installs. No `.pkg` file is saved, so only the installed game takes space, and it goes on
with the title closed.

**Three parts of the service, and a helper:**

- `src/instcheck.c` reads the package's header through its link, a few ranges of 256 KiB, and says what it is and what to
  ask. Refused: `not_a_package` (not a whole package, such as one part of a split one: for a first part, the header names a
  size larger than the file) and `base_missing` (an update or DLC without its game; not when the game is waiting or
  installing in the list). Questions, which the player may say yes to:
  `already_installed`, `older`, `replaces`, `unknown_installed`, `unreadable`, `incomplete` (a package for the PS5 without the
  zip that such a package ends in, see *Checksums* below) and `space`.
- `src/instqueue.c` keeps the list and installs one package at a time. At its turn a package's link is asked for again and,
  unless it was just checked, the package too; a new question makes it `needs_answer`, and the next one goes. The list
  is in `install-queue.tsv` and survives a restart of the service.
- `src/installer.c` starts and watches the **installer helper**, `assets/pkg-installer.elf` (`installer/`,
  GPL-3.0-or-later). The console's install call can hang for good, so a program of its own makes it: a hung helper is ended
  and the downloads go on. The service sends it to the payload loader (port 9021) when the first install needs it, with a
  one-time key in `installer.key`; the helper attaches with that key (`POST installer/attach`), makes the call, asks
  the console how the install goes once a second, and leaves when the service does. No helper or no loader: `503
  no_helper`, with the reason.
- `src/stream.c` serves the bytes (below).

**When it says Installed.** Two things are needed: the console said that it finished, and `src/installed.c` finds that content
and version in the console's own records (see *Without ShadowMountPlus*). Otherwise it is `unconfirmed` after two minutes:
the records alone could be about the copy that was there before. An error of the console is `failed` with its code. A
package that Stream Install sent up to 2.0.4 is `unconfirmed` too, because that version only knew that the PS5 had read it.

**When it gives up.** The helper can take more than a minute to return from the initial install call.
Its 60-second idle timer resets only when the service delivers more bytes for that install token.
Fetching data ahead of the PS5 or serving another stream does not reset the timer.

An install that the PS5 has not read from for three minutes is `failed`, or `stopped` after 15 seconds
when the PS5 closed the connection. Time in rest mode or without a network does not count, and neither does a pause while
the console still says that it works on it, up to 30 minutes. When the PS5 reads again, the install goes on. If the helper
is gone, a new one follows the same install by its content id.

**States** (`install` in `GET streams`): `waiting`, `starting`, `installing`, `finishing`, `installed`, `failed`, `stopped`,
`needs_answer` (with `questions`), `unconfirmed`, and `held` (an update or DLC whose game did not install; it goes on when that
game is added again, goes on after all, or is installed some other way, which is looked at every 30 seconds).

**What it waits for** (in `GET streams`): `conns` is how many connections an install may use now, `conns_busy` how many are at
work, and `ahead` the bytes that are ready for the PS5. `pace` is `ps5` when, in at least half of the samples of the last 20
seconds, half of the connections or more had nothing to do while 256 MiB or more was ready (or everything had been asked for),
and `download` otherwise; it is empty for the first 10 seconds and while nothing is read ahead. The Install screen shows it
under the progress: `3 of 16 connections · 920 MB ready · waiting for the PS5`. Few busy connections are normal then: the PS5
takes the package more slowly than it comes in. With an app open the PS5 leaves programs in the background 3 of its 16
processor threads (measured on firmware 13.60, 2026-12-28), so another program there that never rests slows installs down.

**Reading from the service you pay for.** Every install starts with the number of connections that was fastest for that service
when it was measured (on a PS5 with a wired 1 Gbit/s line in the Netherlands, 2026-12-26). It never uses more than a number that
was measured without one refused request, however slow the way to the server is: a service that is asked too much stops
answering, or limits the account.

| Service | Connections to start with | At most | One request asks for |
|---|---|---|---|
| TorBox | 16 | 16 | 32 to 64 MiB |
| Premiumize | 8 | 8 | 128 MiB |
| Real-Debrid | 8 | 8 | 32 to 64 MiB |
| AllDebrid | 4 | 8 | 32 to 64 MiB |
| any other server | 6 | 6 | 4 to 32 MiB |

AllDebrid filled the line with 4 connections (98 MB/s on average over 1.5 GB; 8: 95, 12: 93, 16: 85). More than 4 are there for
players who live further from its servers.

With fewer it finds out by itself what is best (`tuner` in `src/stream.c`):

- **Fewer:** when the server answers HTTP 429 or 503, or leaves some connections without an answer while the others get
  theirs, it goes down at once, and asks for no more for at least 8 minutes.
- **More again, up to that number:** after 10 seconds of measuring it asks with half as many again, and keeps them only when
  that is at least 15% faster. If not, it goes back and tries again after 2 minutes, then 4, 8, up to 32.
- It does not measure while the installer is what everything waits for, or while nothing comes in at all.
- The next install from that service starts with the number that was best, until the service restarts.

The service reads up to 1 GiB ahead, in pieces of 4 MiB, and all requests together ask for no more than that: with more
connections each one asks for less. The three services stop answering after too many requests, so at most 32 go at once and
then one every half second; four of those are kept for what the installer waits for. When a TorBox server does not answer,
another one is tried (`src/tbservers.c`). A server that
answers 404 to a link less than a minute old does not have the file, and is left as well; a stream asks for a new link every 5
seconds at most. A connection that holds what the installer needs next, and over 3 seconds brings less than a quarter of what
connections usually bring, is closed and its part asked for again, once 128 MiB are ready behind it or nothing is left to ask
for. The log says how it goes: `fetching N MB/s`, `connections 4 -> 6: 60.1 -> 88.7
MB/s, faster`.

Measured on the console (firmware 13.60, wired, 1 Gbit/s, the Netherlands, 2026-12-26), 2 GB each time, without one request
refused:

| Service | Speed | With the fixed numbers before |
|---|---|---|
| Real-Debrid | 97 to 112 MB/s | 104 MB/s (4 connections) |
| TorBox | 100 to 110 MB/s; 31 to 75 for files its servers had to fetch first | 50 MB/s (3 connections) |
| Premiumize | 60 to 75 MB/s; 105 for a part it had sent shortly before | 29 to 55 MB/s (6 connections, 32 MiB) |

One whole install on the same console and line: a game of 43,963,366,359 bytes from TorBox, installed 7 minutes and 24 seconds
after it was added. That is 99 MB/s from start to finish, with 117 MB/s in the fastest 10 seconds. The app was closed for most
of it, and no request was refused. That run could still try 24 connections: it did so twice, neither was faster, and it went
back to 16, which is now the most it uses.

**Checksums.** A package for the PS5 (it starts with `7F 46 49 48`) ends in a zip of files that are stored as they are. Its last
file, `config/<content id>/playgo-chunk.crc`, has four bytes for each 64 KiB before the zip, and the installer reads the whole
zip in one request before it takes the package. When it has no table after that, it asks for `<content id>.crc` in the folder of
the package's address. `src/pkgend.c` finds the table and `src/stream.c` answers with it, with `404` when the package has none, or with
`502` when it could not be read. Up to 2.2.2 the answer was the first bytes of the package itself, and the console then refused the
package with `80B211CD`. The log has a line for each such request (`checksums asked for`), and the name of any other file
that is asked for beside the package. That a console installs after the `404` has not been seen on a console yet. Error `80B211CD` is
shown in words: the data is wrong, so the file is probably damaged or incomplete.

**Routes.** `POST install/check` (what it is, what it would do), `POST install` (kind `rd`, `pm`, `pmfile`, `url`, or a TorBox
kind with `id=` and `file_id=`; `accept=` lists the codes of the questions that were said yes to; `409` with a `code`
otherwise), `POST install/answer` (`id=`, `go=1` installs it, `go=0` takes it off the list), `GET streams`, `POST stream/remove`
(`force=1` stops one that runs), and `POST stream/clear`, which takes what is installed off the list. A downloaded package
that is installed without ShadowMountPlus is in `GET streams` too, with `kind` `file`: the app shows it once, from `GET installs`.

## Disk space

The service decides whether something fits, and says so before anything is queued or unpacked; the title only asks and
shows the answer. The same arithmetic serves the header figure, the queue check, the check at the start of a download, a move
to another folder, unpacking and the offer of another drive (`src/dl.c`, `src/extract.c`, `src/platform.c`).

- **What a download needs.** `need_of()`: its size rounded up to the drive's allocation unit (`statvfs` `f_frsize`, the
  fundamental block; `f_bsize` is only the preferred I/O size on FreeBSD and macOS, 1 MiB on APFS; 4096 when the drive
  does not say; `plat_fs_info()`), plus the size again when it is an archive that will be unpacked (the packed size is
  the estimate until the archive can be read). Queued and running jobs on the same drive count against the room
  (`pending_locked()`: per drive, what each still has to write; an archive that is unpacking, or that is waiting to be
  unpacked, counts what its headers said comes out of it, less what is out already); the free figure is `statvfs` minus
  those minus a reserve of 256 MiB (`plat_space_reserve()`, `DEBRID_SPACE_RESERVE` on the PC build).
- **FAT32.** `msdosfs` (`f_fstypename`; on Linux the `f_type` of vfat) holds files up to 4 GiB minus one byte. A single download of
  4 GiB or more is refused whatever the room: at queueing (`507`, and `why: "fat32"` in the `space` answer) and again when
  the size becomes known ("this drive is FAT32 and cannot hold a file of 4 GB or more"). The same goes for a file
  inside an archive: the ZIP and RAR headers give the biggest one, and unpacking onto a FAT32 drive stops before it writes
  anything (the same words, the archive kept); `POST jobs/move` to a FAT32 drive checks it too, and `GET jobs` gives
  the job's `largest` so that the title can ask the other drives about it. A write that still fails with "file too
  large" (`EFBIG`) is the same answer as no room.
- **Unpacking.** `unpack_set()` in `src/extract.c` reads the real unpacked size without extracting: RAR through
  `rar_unpacked_size()`, ZIP from libarchive's headers (a size that is not set means "unknown", and the packed size
  rule is used). It checks it against `plat_free_space()` minus the reserve minus what the other downloads running on that
  drive still have to write (the same sums as for a download, through the `others` callback), so an unpack does not eat
  the room a running download was promised, and the download that comes next sees the unpack's room as taken. A refusal
  ends as `ARC_NOSPACE`: the job is flagged `nospace`, the archive is kept, and its `need` (the size plus what comes out)
  is in `GET jobs`. 7z is not an unpack format of the service, so no 7z header is read.
- **Moving.** `POST jobs/move` re-checks against the new folder with the same rules (what is already written moves
  with it, so only the rest counts; a job stopped by unpacking is counted with its unpacked size) and answers `507` when it
  does not fit. A race, such as another download taking the room first, fails safely at the next check and the title
  asks again.
- **`GET space?folder=&need=&archive=&files=&largest=&drives=`.** `need` bytes to hold in `folder`, of which `archive` are
  archives to unpack (counted again when unpacking is on), in `files` files (each takes half an allocation unit more) and
  the biggest of them `largest` bytes. The answer: `free` (after the queue), `free_now` (plain `statvfs`), `pending`
  (what the queue still takes), `need` (as counted, with the unpacking and the files), `fits`, `fat32`, `cluster`,
  `why` (`""`, `"space"` or `"fat32"`) and `root` (the drive's mount point). With `drives=1`, also `drives`: one entry for each
  other drive (`/data` and each `/mnt/*` mount point; on the PC build the colon-separated `TORBOX_ROOTS`), with its
  `root`, the `folder` a download would go to there (the same relative folder as the one asked about, below that drive's root;
  a folder that is a drive's root gets the default folder's name), `free`, `free_now`, `pending`, `need`, `fits`, `fat32` and
  `cluster`. A drive the service cannot measure is left out.
- **The title.** `core/library.cpp` `QueueRun` asks `space` (with `drives=1`) before it posts anything. When the answer says it
  does not fit, or the service refuses a download as `nospace`, the run ends blocked with the answer; `LibraryHub` keeps
  the rest as a question (`space_offer()`, `choose_space()`, `choose_space_folder()`, `dismiss_space()`), and
  `core/space_offer.cpp` turns the answer into the offer (the drives that fit, roomiest first, or how far off the roomiest
  is). In Downloads a job with `nospace` offers **Choose another drive**: `space` is asked about the job's `folder` and `need`
  (both in `GET jobs`) and the chosen drive's folder goes to `POST jobs/move`. The dialog is `kit/space_dialog.cpp`.
  The header text is `strip_space()` and the Downloads line `downloads_space_line()`.
- **Tests.** `DEBRID_TEST_FREE_FILE` (lines of `<folder> <free bytes>`), `DEBRID_TEST_FS_FILE` (`<folder> <fstype> <allocation
  unit>`; a folder it does not list is asked for real, so a test can check the drive's own allocation unit),
  `DEBRID_TEST_OTHER_DRIVE` (a folder prefix counted as another device), `DEBRID_TEST_FAT32_LIMIT` (the size from which a
  file does not fit FAT32, lowered so that small files can show the rule) and `DEBRID_TEST_UNPACK_HOLD_MS` (an unpack waits
  that long, with its room claimed and nothing written, so that what the others see can be looked at) stand in for the
  console's drives in `tests/test_host.sh`; `tests/test_unpack.sh` does the archives (a real zip holding a file of
  4 GiB, packed to a few MB, and a RAR set, against `unpack_cli`'s own stand-ins).

## Files on the console

```
/data/debrid-manager/torbox-key.txt          TorBox API key (unencrypted, mode 600)
/data/debrid-manager/realdebrid-token.txt    Real-Debrid access token (unencrypted, mode 600)
/data/debrid-manager/realdebrid-refresh.txt  what renews that token (unencrypted, mode 600)
/data/debrid-manager/premiumize-token.txt    Premiumize access token (unencrypted, mode 600)
/data/debrid-manager/alldebrid-key.txt       AllDebrid API key (unencrypted, mode 600)
/data/debrid-manager/server.lock             which copy of the server runs (its process number)
/data/debrid-manager/queue.tsv               unfinished downloads: ids, folders and hoster links; never keys or direct links
/data/debrid-manager/settings.txt            connections, files at a time
/data/debrid-manager/streams.tsv             install streams; never direct links
/data/debrid-manager/install-queue.tsv       packages that install or wait to: ids and hoster links, as in queue.tsv
/data/debrid-manager/installer.key           the installer helper's one-time key, only while it starts (mode 600)
/data/debrid-manager/log.txt                 event log (never contains a key, a token, a device code or download links)
/data/debrid-manager/title-update/           a title package while it is downloaded and checked (removed afterwards)
/data/homebrew/PPSA83626                     the live title (and .PPSA83626.staged / .PPSA83626.previous during updates)
<folder>/<name>.part(.state)             a download in progress and its segment table
```

## Home-screen tile

The service no longer creates the web-wrapper home-screen tile (`DBMG00001`) that opened the page in the browser:
the full-screen title replaces it (it appears on the home screen through ShadowMountPlus like any homebrew title). A tile left by an earlier version is not touched or removed; it can be deleted
from the home screen.

## Health and title presence

`GET /api/health` answers from memory only (no provider, no disk): `ok`, `app`, `version`, `protocol` (`DM_PROTOCOL`),
`pid`, `port`, `mode`, `uptime_s` and `title_seen_ms_ago`. Any request that carries `X-Debrid-Manager-Title: <version>`
updates the time the title was last seen; `title_seen_ms_ago` is -1 when none ever arrived. The service treats the
title as running while such a request is still being answered (however long that takes: the title waits up to 20 s on
a provider, and sends nothing else on that connection) and for 5 seconds after the
latest one began or ended. The title also sends `GET /api/health` with the header every 2 seconds from a thread of its
own, so a slow provider call never looks like a closed title. `health` also carries `boot_id`, which is new for every
start of the service: the title forgets what it knows about jobs when it changes (job numbers start again at 1).

## Title updates

The full-screen title (`PPSA83626`) cannot replace its own files while it runs, so the service installs a new one
from the release asset `PPSA83626.zip` (`src/titleupdate.c`). Release data comes from the same GitHub call and
6-hour cache as the update check (`src/update.c`). The title asks with `?fresh=1` every time it starts and, when a newer
version can be installed, shows a question with **Update now** and **Not now** (`core/update_prompt.hpp`), once per start.

`GET /api/title/update` (`?fresh=1` asks GitHub again, `?cached=1` never does; the title uses it to poll progress):

```
{"ok":true,"title_id":"PPSA83626","installed":"2.0.0","installed_content_version":"02.000.000",
 "latest":"2.1.0","tag":"v2.1.0","newer":true,"asset":true,"checksum":true,"available":true,"size":30245629,
 "check_error":"","running":false,"phase":"idle","done":0,"total":0,"error":"","warning":"","version":""}
```

`installed` is "" when no title is installed. `size` is what the release says, in bytes. `available` means the release has the package and a checksum, and its
version is newer than the installed one. `phase` is `idle`, `downloading`, `verifying`, `staging`,
`waiting_for_title_exit`, `installing`, `rescanning`, `done` or `failed`; `done` and `total` are bytes (downloaded,
or unpacked); `error` is a sentence in plain words once the phase is `failed`; `warning` is set with `done` when
ShadowMountPlus did not answer or the title could not be started (the title is then opened from the home screen).
`POST /api/title/update` (needs `X-Debrid-Manager`) starts the job and answers with the same object, or 409 with
`{"ok":false,"error":...}` when an update runs, the title is up to date, the release has no package or no checksum.

The job: download to `<app dir>/title-update/`; check the SHA-256 against the release's `PPSA83626.zip.sha256` asset
(or the package's line in its `SHA256SUMS`; with neither the update is refused before downloading, and a `.sha256` that
does not match is refused, not checked against `SHA256SUMS` instead; on the console an address must be https on
github.com or githubusercontent.com, or it is refused as not allowed; redirects are followed by hand, at most 5, and each address they lead to is held to
the same rule, so that a release asset cannot send the download to another host); check every entry before unpacking
(a name starts with `PPSA83626/`, no `..`, no absolute name, no backslash, no links or devices, 2 GiB package, 4 GiB
unpacked, `eboot.bin` and `sce_sys/param.json` present, `titleId` `PPSA83626`, `contentVersion` equal to the release's
tag); unpack to `/data/homebrew/.PPSA83626.staged` with files the service creates itself (mode 755 or 644, never
set-uid; `eboot.bin` and every `.prx`, `.sprx`, `.elf` and `.self` are 755 whatever the package says, since the
console cannot execute them otherwise; a name that only starts like one, such as `x.prx.esbak`, is an ordinary file); wait while the title is running (a request with `X-Debrid-Manager-Title` being answered, or begun or ended in
the last 5 seconds), at most 30 minutes; then remove `.PPSA83626.previous`, rename `PPSA83626` to it, rename `.staged` to `PPSA83626` and check the
live folder. A failed rename or check renames the folders back and says so. The live folder is never deleted, and a
crash during the swap is repaired at the next start (a missing live folder gets `.previous` back); when it removes
`.previous` or `.staged` it does not cross into another drive. If ShadowMountPlus lists `PPSA83626` from another
folder (for instance a USB drive's `homebrew` folder), the update is refused with a plain message instead of
installing a second copy. Afterwards the service asks ShadowMountPlus to scan again (`scan` with
`{"reset_attempts":true}`, through the same client as the installs, best effort) and starts the title
(`sceSystemServiceLaunchApp`, PS5 only), but only when the title was open when the update was asked for and was still
seen within a minute of the swap (`DEBRID_TITLE_RELAUNCH_MS` on the host): a title that was closed to play something
is not started over it, and the new version is simply installed. Host builds read `DEBRID_HOMEBREW_DIR` (never on the console), plus
`DEBRID_SMP_PORT`, `DEBRID_TITLE_WAIT_MS`, `DEBRID_TEST_GITHUB_ONLY` (applies the console's GitHub-only rule to the release's
files) and `DEBRID_TEST_TITLE_FAIL_*` files that make a step fail, for the tests.

## Installing finished downloads

**Kraken Mount.** The v1 version response on loopback port 10101 identifies Kraken by `kraken_mount_version`. The existing `smp` object includes `mounter` (`kraken`, `shadowmountplus` or empty). Kraken uses local discovery, the console queue for manual and automatic PKGs, and its native API on loopback port 8097 (`DEBRID_KRAKEN_PORT` on host). `pkg_install` describes the SMP queue only.

The service checks `GET /api/state` against local mounts and adds missing writable ext0 and ext1 volumes. The service uses `POST /api/files/mkdir` and non-replacing `POST /api/files/job` copies into homebrew. It follows the copy by operation, paths and job ID. Kraken has no job-specific cancel, so the Files tab handles cancellation. Direct images use `POST /api/scanpath` for the dedicated installations folder. The v1 scan wakes discovery. Only a ready, registered, mounted, present entry with the matching folder or image path counts. Paused scans suspend the registration timeout. The updater checks the new version and the mounted directory before automatic relaunch.

Before cleanup the service checks Kraken’s state, scan settings, install lists and active file job. Unknown ownership keeps the files. A previously detected Kraken installation can therefore require starting Kraken again before removing a package.

### ShadowMountPlus

**Direct disk images.** For a single image selected in Browse, Search or a provider library, `POST installs/image` uses the ordinary file download fields with the selected drive's `image_path` from `GET installs/destinations?images=1`. The open picker refreshes every two seconds and follows the selected path. Losing that path requires choosing a drive again. The service checks the listed destinations against the current local mounts before offering them and checks the mount again at transfer time. Internal images go in `/data/debrid-manager/installations`. M.2 and USB images go in `data/debrid-manager/installations` under the mount point. Each transfer uses the resumable downloader and a temporary file on that drive. After a size check and rename, the download worker asks ShadowMountPlus to register the image via `manual/add`. A failed registration can be retried from Downloads using the saved file. Direct image jobs stay outside ordinary download cleanup and installation discovery. Registration acknowledges the source and requests a scan. The scan determines whether the game can be mounted.

When a download finishes (and is unpacked), the service looks at what it holds and lists what can be installed
(`src/smp.c`): `.pkg` files (base, patch, DLC), game folders (`eboot.bin` and `sce_sys/param.json`) and images
(`.exfat`, `.ffpkg`, `.ffpfs`, `.ffpfsc`). With ShadowMountPlus (SMP) running it asks SMP what each is (title, kind, version, installed or
not); without it the `.pkg` files are found by their extension only. Only the output of a *finished* job is ever
listed or installed: a download that is still downloading, unpacking or moving is refused with the reason.

**The SMP client.** One function builds every request and only the endpoints in a fixed table are sent: `version`,
`packages`, `packages/icon` (GET), `packages/queue`, `sources/install`, `games/storage/status`,
`games/storage/cancel`, `scan`, `storage`, `files/mkdir`, `games/info` and the three read-only lists `games`, `images`
and `manual/list`. The additional `manual/add` call is limited to complete images in dedicated installation folders. **The table holds read and install endpoints only, and never a delete,
uninstall or eject one**: the service never asks SMP to remove anything, whatever the user chose. Anything else (every
uninstall, delete, eject, move or copy endpoint, a path with `..`, a different case) is refused and logged, and never
leaves the process. Requests go to `127.0.0.1:10101` (`DEBRID_SMP_PORT` on the host), one per connection, as JSON
of at most 4096 bytes, with a 1 s connect and a 10 s total time limit. `version` and its capabilities (`pkg_install`,
`install_game_source`) are cached 30 s (5 s after a failure). Direct image registration runs on the download worker. Other SMP polling runs on a dedicated worker, never on an HTTP
thread: `GET /api/installs` answers from what the worker last saw, and the worker polls SMP every second while an
install runs or the title asks (every 3 s), and only then.

**Paths from the client.** `installs/add`, `installs/icon` and `installs/art` take a path only when its real path
(`realpath`, so links and `..` are resolved first) is inside the output of a finished download job under the
download folder, or of a download the Install screen kept (below). `403 not_a_download` otherwise, `409 busy` while the
job is not finished, `404 missing`.

**What stays on the Install screen.** The output of a finished download that holds something installable is written
down in `installs.txt` in the service's data folder (whole file to a temporary name, then renamed), so the Install
screen does not depend on the Downloads list: **Automatically remove completed entries**, **Clear finished** and a
restart of the service (a title update brings one) leave it as it is. An output leaves the file when its files are gone,
when nothing installable is left in it (all of it was installed and cleaned up, or dismissed), and a dismissed item
(`POST /api/installs/dismiss`, `path=`) is remembered as dismissed until its file is gone. Dismissing only forgets the
item: its files are never touched (`409` while it is being installed, `404` when it is not on the list). Deleting the
files at the user's request is a separate route (`POST /api/installs/delete`, see *Deleting downloaded files the user
chose*). What was kept
before a restart is not installed by itself when **Install automatically** is on. Listing everything again
(`installs/rescan`) is done at most every 2 seconds, and the worker does not look at the downloads again while nothing
changed (a signature of the jobs, a request to list again, ShadowMountPlus appearing or going, or 30 seconds).

### Routes

All routes answer JSON. `POST` needs `X-Debrid-Manager` and a form body (`application/x-www-form-urlencoded`), like
the other routes.

`GET /api/installs` (cached state, never waits for SMP):

```
{"ok":true,"revision":12,
 "smp":{"available":true,"version":"1.7","pkg_install":true,"install_game_source":true,"error":"","message":""},
 "settings":{"auto_install":false,"delete_after_install":false,"install_destination":"/data/homebrew"},
 "items":[ <item>, ... ],
 "installing":1,
 "queue":{"running":true,"completed":0,"total":2,"entries":[{"path":"...","title_id":"PPSA11111","title_name":"...",
          "kind":"base","version":"01.000.000","size":100000,"has_icon":true,"icon_revision":"r7"}]},
 "current":{"job_id":3,"state":"installing","operation":"pkg_install","active":true,"cancellable":true,
            "title_id":"PPSA11111","title_name":"...","package_kind":"base","source_type":"pkg","source":"...",
            "destination":"","total_bytes":100000,"processed_bytes":40000,"progress_percent":40,"speed":0,
            "elapsed_ms":900,"result_status":0,"error":""}}
```

`queue` and `current` are `null` until the worker has asked SMP (the first request starts that; the title asks again a
second later), when SMP is not there, and when it cannot install packages. `smp.available` is true when SMP answers; `pkg_install` and `install_game_source` say what this version can do, and
`smp.message` is a sentence for the title when something is missing (empty when all is well).

An **install item** (`items[]`):

```
{"path":"/data/debrid-manager/downloads/Game/Game.pkg","name":"Game.pkg","job_id":4,"source_type":"pkg",
 "title_id":"PPSA11111","title_name":"Game","content_id":"","kind":"base","version":"01.000.000","size":100000,
 "has_icon":true,"icon_revision":"r7","classified_by":"shadowmountplus",
 "state":"ready","error":"","note":"","progress":{"done":0,"total":100000},"destination":"",
 "installed":false,"already_installed":false,"newer_installed":false,"installed_version":"",
 "base_missing":false,"base_path":"","warning":"","can_install":true,"via":"shadowmountplus",
 "cleanup":"off","deleted_after_install":false,"confirmed":false,"deleting":false,"partial":false,"kept_reason":""}
```

- `source_type` is `pkg`, `folder` or `image`; `kind` is `base`, `patch`, `dlc` or `unknown`; `classified_by` is
  `shadowmountplus`, `package header` (read by the service) or `file name`.
  `size` is the installed size SMP reports (a folder: measured by the service).
- `state`: `ready`, `starting`, `queued`, `installing`, `installed`, `failed`. `error` is a plain sentence once it
  is `failed` (the files are kept, and **Retry** is `installs/add` again). `note` is a short remark (for instance
  `Cancelled.`). A cancelled install goes back to `ready`.
- `already_installed` / `newer_installed` / `installed_version`: the same or a newer version is installed. The
  title marks it; installing it again needs `confirm=1` (see the guards).
- `base_missing`, `base_path`, `warning`: a patch or DLC whose base game is not installed; `base_path` is the base
  package in a finished download, when there is one.
- `via`: `shadowmountplus` or `console` (a `.pkg` without SMP's `pkg_install`: the console's own installer).
- `cleanup`: `off` (the setting is off), `pending`, `deleted`, `kept`. `deleted_after_install` is true when the
  item's own files were removed after a positive check; `kept_reason` says why they were kept, in plain words. 
  `confirmed` is true only when SMP shows exactly this title and version as installed.
- `deleting` (its downloaded files are being deleted at the user's request: nothing can start from them) and `partial` (a
  deletion took only some of them: it is `failed`, `can_install` is false); see *Deleting downloaded files the user
  chose*, which also describes the `deletes` array that `GET /api/installs` carries after `current`.

`POST /api/installs/add` with `path=` (and `destination=`, `confirm=1`, `base_first=1` when they apply) answers
`{"ok":true,"state":"starting","path":"...","via":"shadowmountplus"}` and does the work on the worker (a PKG goes to
SMP's install queue and the queue is started when it is idle; a game folder or image goes to `sources/install` with
the drive's `homebrew` folder, made first through `files/mkdir` when it is missing). Before a game folder goes to
`sources/install` (the button and auto-install alike) its files and folders are set to 0777 with an explicit chmod, because
SMP copies each file with its own mode and a FreeBSD exec refuses a file without an execute bit even for root: links are
never followed, nothing outside the download or on another device is touched and the walk stops 40 levels down. Only a
guard stops the install (the folder is gone, is a link, or is not inside the download); a mode the drive will not take
(USB exFAT refuses chmod) is logged once and the install goes on (images and packages are not touched). The copy decides:
when SMP reports it done, the copy in the drive's `homebrew` folder gets the same treatment, and its modes are read back:
every folder, `eboot.bin` and every `.prx` and `.sprx` (the whole name, so `x.prx.esbak` is an ordinary file) must have all
execute bits, otherwise the item fails with "<path, relative to the homebrew folder> could not be made runnable: <reason>"
and is neither confirmed nor cleaned up. It is refused, with the HTTP
status and `{"ok":false,"error":"<sentence>","code":"...","needs_confirmation":false,"offer_base_first":false,
"base_path":""}`, by these guards:

| code | HTTP | message |
|---|---|---|
| `no_path` | 400 | Choose what to install. |
| `not_a_download` | 403 | That is not part of a finished download. |
| `busy` | 409 | This download is not ready to install. It is still downloading. (or "...still being unpacked.", "...still being moved.", "The download is paused.", "The download did not finish.") |
| `missing` | 404 | That file is no longer there. |
| `removed` | 409 | This was installed and its files were removed. |
| `in_progress` | 409 | This is already being installed. |
| `needs_smp` | 409 | Installing game folders and images needs ShadowMountPlus. (When it runs but is too old for this, it adds "The version that runs cannot do it: update it.") |
| `already_installed` | 409 | Already installed. (`needs_confirmation`: send `confirm=1` to install it again) |
| `older` | 409 | A newer version 01.010.000 is already installed. Installing this older one needs your confirmation. (`needs_confirmation`) |
| `incomplete` | 409 | The end of this package is missing, so the PS5 will probably refuse it. (`needs_confirmation`; the sentence is added to the two above when both are true) |
| `base_missing` | 409 | The base game is not installed. (`offer_base_first` and `base_path` when a finished download has the base: send `base_first=1` to add the base first, then this) |
| `space` | 507 | There is not enough room on the console (or "on USB drive 1") to install this. It needs about 3.0 GB and 2.1 GB is free. |
| `destination` | 400 | Choose one of the listed drives. |
| `no_drives` | 400 | The drives could not be listed. Try again in a moment. |

Room needed is the installed size plus 5 % plus 1 GiB, on the destination drive for a folder or image, and on the
console's `/user` for a PKG. A refused request never reaches SMP; the worker checks again with fresh numbers.
Auto-install skips what is installed already (same or newer) and what lacks its base.

`POST /api/installs/cancel` with `path=` (or no path: everything) answers `{"ok":true}`; it stops what belongs to the
item and nothing else: it removes the item from SMP's queue, cancels the SMP job that is running it (a package that is
the queue's current entry, or the copy job of a folder or image), or stops its install by the console's own installer. An item that is not being
installed, or that has left the queue and is being checked, is left alone, and so is a job SMP runs for anything else.
With no path, every install of ours is stopped the same way (the user's own entries in SMP's queue stay).
`404` with an error for a path that is not an item. `POST /api/installs/rescan` lists the downloads again (their installed state changes
while the title is away) and answers `{"ok":true}`.

`GET /api/installs/destinations`:

```
{"ok":true,"available":true,"selected":"/data/homebrew",
 "destinations":[{"id":"/data","label":"Internal storage","path":"/data/homebrew","exists":true,
                  "free":442381631488,"total":825000000000,"read_only":false},
                 {"id":"/mnt/usb0","label":"USB drive 1","path":"/mnt/usb0/homebrew","exists":false,
                  "free":1992294400000,"total":2000000000000,"read_only":false}]}
```

The service merges mounter storage entries with locally mounted `/mnt/ext0` (extended USB) and `/mnt/ext1` (M.2).
It checks the exact mount point with `statfs` and verifies write access. Remote and read-only entries stay excluded.
Listing creates no folders. The selected `homebrew` path is saved as `install_destination`. The worker refreshes
the list before copying. Both mounters support ext0 and ext1 only.

`GET /api/installs/icon?path=` is SMP's `packages/icon` for that package or game folder (at most 4 MiB, `image/png` or
`image/jpeg`); `404` without an icon. `GET /api/installs/art?path=<game folder>&kind=pic0|pic1` is the folder's
`sce_sys/pic0.png` or `pic1.png` (at most 16 MiB, opened without following links); a `.dds` only is a `404`, a kind
that is not `pic0` or `pic1` is `400`.

### Deleting downloaded files the user chose (`POST /api/installs/delete`)

One route removes downloaded files at the user's request, through the same safe remover as the automatic clean-up
(`remove_download`: `lstat`, no links followed, one device, the path inside the job's output, the output inside the
download folder, never the folder itself). There is no second remover. The route never asks SMP to delete, uninstall or
eject anything (the endpoint allow-list has none of them), and the game itself is never uninstalled. It is a loopback
route with the usual `X-Debrid-Manager` header and a form body. The rule is that **what is deleted is exactly what the
user was told, and any doubt refuses**. So it is asked in two steps, and the deleting itself runs in the background.

| Field | Scope |
| --- | --- |
| `path=<item path>` | one Install item: its `.pkg`, game folder or image (a now empty folder around it is tidied the same way) |
| `job=<id>` | one finished download: its whole output, archives included, and the job leaves the list (so does every job whose output is inside it, such as another download into the same sub-folder; `removed_jobs` counts them). A job that is not a sub-folder removes its own file and its `.part` and `.part.state` |

Both together, or a `job` that is not a number above zero, is `400 bad_request`; neither is `400 no_path`.

**Step 1, `preview=1`: what would a deletion take.** Nothing is deleted or marked. The answer is `200`:

```json
{"ok":true,"preview":true,"token":"9f3a51c0d2b7e481","kind":"job","name":"Lantern.Keeper.zip",
 "bytes":90194313216,"files":20,"folders":1,"unpacked":true,"installed":false,
 "paths":["/data/debrid-manager/downloads/Lantern"],"path_count":1,
 "job_count":20,"jobs":[{"id":24,"name":"Lantern.Keeper.S01E01.zip"}],"item_count":1,
 "items":[{"name":"Lantern.Keeper.pkg","installed":false}]}
```

`bytes` is measured on disk now (links are not followed and count as their own size), `files` and `folders` count what
is below the paths, `jobs` lists the downloads that go with it (at most 24 are named, `job_count` is all of them),
`unpacked` is true when the paths hold unpacked content (an unpacked archive, a game folder), and `installed` when one of
the Install items in them is installed. `token` is a 64-bit FNV-1a hash of the question, the resolved paths, their measured bytes, files and folders and the
downloads that go with them: the same question gives the same token, anything that changes the scope changes it. The title's
question is made of these numbers ("Delete the downloaded files of Lantern Keeper: 20 files and the unpacked game,
84.0 GB, shared by 20 downloads? The installed game stays on your console.").

**Step 2, `token=<that token>`: delete exactly that.** The request is quick: it checks that the token is the shape of one
(sixteen hexadecimal digits, else `409 changed`) and that nothing in memory is busy with the files, writes the deletion
down (below), marks the files and queues it, and answers `202` `{"ok":true,"deleting":true,"epoch":<n>,"id":<n>,"name":"..."}`
at once. (The deletion is queued first and a thread takes it only when all of that has gone well, so a request that is
refused after it was queued is never run.) It neither walks the files nor asks SMP anything: that is the deletion's own work, on a delete thread, one at a
time (up to 16 are remembered). **Its measure is the one that counts**: it asks SMP what it queued and runs, measures the
files, asks SMP what it lists, **measures the files again** (so what it removes is measured after every question it asked,
milliseconds before the removal) and compares the token with the one the user was shown. Any difference (a file that
came, went or was swapped for a link meanwhile, or a game that appeared) is a failed deletion with `changed` (or the
refusal of the proof), and nothing is touched. The result is in `GET /api/installs`:

- `"deletes":[{"epoch","id","state","kind","name","path","jobs":[ids],"freed","removed_jobs","error","code"}]`, `state` being
  `deleting` (waiting or running), `done` (`freed` bytes, `removed_jobs`) or `failed` (the refusal's `error` and `code`).
  A finished one stays 10 minutes, so a title that polls every few seconds sees it once at least. The ids start at 1 with
  each run of the service, so `epoch` (a number that is different for each run) says which run an id belongs to: a client
  knows a deletion by the two together.
- `"deleting":true` on every Install item at, below or around the files of a deletion while it waits or runs (an item that
  turns up there meanwhile too), and not any longer once it ended, whatever way: the mark follows the deletions that are
  queued or running, and nothing else. `POST /api/installs/add` refuses these `409 deleting` ("The downloaded files are being
  deleted."), auto-install skips them, a second deletion of the same files is `409 busy`. (An item around the files of one
  deletion does not stop another deletion elsewhere inside it.)
- `"partial":true` on an Install item whose files an earlier deletion only partly took (or that the service stopped in the
  middle of, below): it is `failed` with the reason, `can_install` is false, and `installs/add` refuses it `409 partial`;
  deleting the rest is still possible. A deletion that is queued or running does not make anything partial: its files are
  whole until it removes them, and listing them again meanwhile (the Install screen opening) leaves them as they are, and
  after a refusal they are what they were.

**Nothing starts into files that are being deleted.** While a deletion is queued or running, a new download whose path
is at or around its files is refused (`POST /api/download`: `400` "The downloaded files in that place are being deleted.
Download it again once that has finished."), and a resume, a move (from or to there) or a password for such a job is
`409 "The downloaded files are being deleted."`; a link whose name is only learned when it starts fails the same way. The
check is made under the Downloads lock against the paths of the queued and running deletions (a link to the folder is
resolved), and the confirming request looks at the Downloads list again after it queued the deletion, so a download that
was made in the instant before is found: one of the two always sees the other.

**A restart in the middle.** The deletion is written to `installs.txt` (`X<TAB><path>`) before anything is removed, and the
note is cleared when the files are gone. A deletion that ended with some of its files left stays there (`P<TAB><path>`).
On start a note whose path no longer exists is dropped; one that does means the deletion did not end: every Install item at,
below or around it is `partial` (`failed`, not installable, still deletable) when it is listed, and for an `X` the list says so:
a `failed` entry of `deletes` (of the run that started, with its own `epoch`) with `code` `interrupted` and the plain sentence
"The deletion of <name> did not finish, so part of its files may be left. Delete the downloaded files again to remove the
rest.", which the title tells the user, once. That entry stays in the list for as long as its note does. A deletion whose note
could not be written is not started (`500 record`).

A note is only about what is left after it, so: deleting those files again turns a `P` into an `X` while it runs (and the
items stay partial meanwhile); when that deletion takes nothing the note is the `P` it was; when it takes everything the note
is gone. A download that finishes successfully (downloaded and, if it unpacks, unpacked) wrote its own file new: the notes at or
inside that file's path go (and the items are listed again). Nothing goes when it is accepted, cancelled or fails, nor when it
found its file there already. A note around it stays: a new file in a folder that was partly deleted does not bring back what
is missing, so the folder and what is in it stay `partial` until the rest is deleted (then a new download is whole). A link's
download, whose name is not known when it is accepted, counts with the path it has when it ends.

Each deletion is logged with its path and bytes (`installs: deleted ... at the user's request (N bytes, M downloads)`),
and a refusal or a partial deletion says so in the log.

**What is refused.** A refusal answers `{"ok":false,"error":"<plain sentence>","code":"..."}`; the same sentence is the
`error` of a failed entry of `deletes`. The preview refuses for the same reasons as the deletion, so the user is never
asked a question the service would not carry out.

| `code` | Status | Text or meaning |
| --- | --- | --- |
| `bad_request` | 400 | `path` and `job` together, or a `job` that is not a number. |
| `no_path` | 400 | Choose what to delete. (neither `path` nor `job`) |
| `no_token` | 400 | Ask what would be deleted first. (a deletion without `token`) |
| `changed` | 409 | What would be deleted has changed since you were asked. Ask again. (the token is not the shape of one: at once; it is not the one of the scope when the deletion measures it: a failed entry of `deletes`) |
| `not_listed` | 404 | That is not on the list. / That download is not on the list. |
| `busy` | 409 | This is being installed. Cancel it first. / This download is not finished. ... (downloading, queued, unpacking or moving, or a worker still holds it: "Cancel it first, or wait until it has finished.") / Another download into the same folder is still working. / A download that is paused or failed keeps its files here (name). Cancel it first, or let it finish. / Another install still needs these files. / These files are already being deleted. / This download is being worked on again. / ShadowMountPlus is working on these files. / Too many deletions are waiting. |
| `removed` | 409 | The files were already deleted after the install. |
| `in_place` | 409 | **The console runs this game from these files, so they stay.** / ShadowMountPlus scans this folder for games, so it runs a game from these files. They stay. |
| `unchecked` | 409 | **Debrid Manager can't check that the console doesn't run a game from these files, so they stay.** plus the reason: Try again once ShadowMountPlus is running. / This ShadowMountPlus does not report its games. Update ShadowMountPlus and try again. / ShadowMountPlus did not give its list of games. Try again in a moment. / Its list of games could not be read. / Its settings could not be read. Other `unchecked` reasons: the files could not all be looked at, too many games or downloads to list, or SMP's queue could not be read. |
| `not_a_download` | 403 | That is not part of a finished download. (the path is not inside a job's output any more, a link, another device, the download folder itself) |
| `kept` | 409 | the remover refused or could not delete it (its own sentence); the log says when only part went |
| `record` | 500 | Debrid Manager could not write down that it was going to delete these files, so nothing was deleted. |
| `interrupted` | (entry of `deletes`) | The deletion of ... did not finish, so part of its files may be left. (the service stopped in the middle of it) |
| `missing` | 404 | The files are no longer there. |

A path that is not on the Install list at all (outside the download folder, relative, with `..`) is `not_listed`: the
route never deletes by a path the service did not list itself.

**Work around the files.** The scope is refused while anything else touches it: an install of an item inside it (ours or
in SMP's queue and current storage job), another deletion, and any download, unpack or move whose output is **inside or
around** the paths (a job into a sub-folder of the output, or into the folder that holds it), and a download that is
**paused or failed** with its half-written `.part` file there (it is named: cancel it or let it finish; when a whole
download is deleted, the downloads inside its output go with it). The titles inside are
collected from the folders above the paths and from the whole tree below them, not only from the direct sub-folders. The
files of an item are marked as being deleted for the length of the deletion, so no install starts from them meanwhile.

**The in-place proof (no game runs from these files).** ShadowMountPlus can run a game straight from the downloaded
folder or image, and its own records say so. A file or folder is deleted only when the service can show that no game
the console registered runs from it, or from anything inside it:

1. The walk below the paths (up to 40 levels, 2 million entries, one device, no links followed) looks for what a game can
   run from, as SMP tells it: a folder with `sce_sys/param.json` or `param.sfo` (`sce_sys` and the files in any case: a
   drive that does not tell upper from lower case finds `SCE_SYS` for SMP too), a **backport folder** (one SMP lays over a
   game and reports as its `backport_path`: a folder inside a folder called `backports`, or one that holds `fakelib`), an
   image (`.ffpkg`, `.exfat`, `.ffpfs`, `.ffpfsc`, `pfs_image.dat`). The folders above the paths up to the download
   folder are looked at the same way. A walk that cannot
   finish (another device, unreadable, too deep, too many entries) refuses `unchecked`.
2. When nothing a game can run from is in the files (a package, an archive, loose files), nothing more is needed, SMP
   or not.
3. Otherwise SMP has to answer, and report its games: it must be running and list `list_games`, `list_images` and
   `list_manual_sources` among its capabilities (an older one that answers `404 unknown API route`, or one that does not,
   is `unchecked`: update it). Its complete lists `games` (`path`, `runtime_path`, `backport_path`), `images` and
   `manual/list` are read (read-only endpoints `games`, `images`, `manual/list`, each answering `{}` or
   `{"include_size":false}`), and none of their paths may be the files, inside them, or around them, as spelled and as
   resolved on disk; an image or a game without a title id counts just the same. A failing list (any other status,
   malformed, truncated, or an answer whose list is not a list) is `unchecked`.
4. SMP's own files on disk are read too, read-only: `/data/shadowmount/manual.lst` (one absolute path a line, spaces around it trimmed as SMP does; other lines are
   ignored)
   must not name them either, and `/data/shadowmount/config.ini` gives the folders SMP scans (`[scan]` `path=`, which
   replace the built-in `/data/homebrew`, `/data/etaHEN/games`, `/mnt/usb0-7` and `/mnt/ext0-1` with their `homebrew` and
   `etaHEN/games`, and `depth=`, 1 or 2, or the old `recursive_scan=1`, which is 2): a game folder or image that lies within the reach of a scan folder will be run
   by SMP, so it stays (`in_place`). A settings file that cannot be understood is `unchecked`. This errs safe: a single
   value this parser rejects (a scan path or `global_path` that is not absolute, or too long; a `recursive_scan` that is not
   on/off; a line too long to read), even one SMP itself might accept, makes every deletion with a game folder or image in it
   (or a fakelib, see 5) refuse as `unchecked` ("Its settings could not be read.") until the file is fixed.
5. The folder SMP lays over every backported game, its global fakelib (`[fakelib]` `global_path=`, or the old
   `global_fakelib_path=`; `/data/shadowmount/fakelib` without either), is also read from `config.ini`, whether or not
   the feature is on: files that hold it or lie inside it stay (`in_place`: "ShadowMountPlus uses a folder in these files for
   its fakelib files, so they stay."). No list of SMP names it, so this is checked even when no game is in the files
   (an unreadable settings file is a doubt when there is a game to be sure about, or when the files hold what a fakelib is
   made of: a folder called `fakelib` or `fakelib2`, or `.prx`/`.sprx` files; packages and archives without either stay
   deletable).

The decision to delete a package or an archive without SMP is deliberate: nothing a game runs from is in them. The
console's own records (`app.db`) carry no path and are not used.

**Host test hook.** `DEBRID_TEST_DELETE_HOLD=<file>` (the host build only) makes a queued deletion wait while that file
exists (before it measures), so a test can see the `deleting` state, the refusals, a change made meanwhile and a restart in
the middle.

The files of a job are never claimed past their output: what was unpacked straight into the download folder (a job without a
sub-folder) is not the job's output, so the job route removes only the downloaded file and its `.part` and
`.part.state`, and each unpacked item is deleted through its own `path`.

### Settings

`POST /api/settings` takes these form fields too, and `GET /api/settings` reports them (they are kept in
`settings.txt`):

- `auto_install=0|1` (default 0): needs ShadowMountPlus (without it nothing is installed by itself; the title says
  "Needs ShadowMountPlus" on that row). When a download is classified, its installable `.pkg` files go to SMP's queue by
  themselves, base first, then patches, then DLC, also when the title is closed. Only what finished while it was on
  (so turning it on never installs old downloads); what is installed already, or lacks its base, is skipped; game
  folders and images are never copied by themselves.
- `delete_after_install=0|1` (default 0): see below.
- `install_destination=<path>` (default `/data/homebrew`; 403 unless it is under `/data` or a USB drive).

### Delete after a successful installation

With `delete_after_install` on, the item's own files are removed only after a positive check, never on doubt:

- PKG through SMP: the queue ran it without an error and a fresh `games/info` agrees (retried for 30 s). Base: it is
  installed with the package's version, or, when SMP gives no `base_version`, as the console's own records say (as for a patch). Patch: `patch.installed` and `patch.version` equal to the package's. DLC: the
  package's `content_id` is in `dlc`.
- Folder or image through `sources/install`: the job finished without an error, the copy has `eboot.bin` and
  `sce_sys/param.json` with the same `titleId` and `contentVersion` as the source, and `games/info` lists the title
  with the copy as its path. (An image has no title to ask for, so it is never removed; a PS4 folder with only
  `param.sfo` is not checked either.)
- Kept, with `kept_reason`: a game SMP runs from the downloaded files (an in-place `manual/add` source), a different
  version, a failed install, an install that SMP does not show, and what the console's records do not confirm
  after an install by the console's own installer.

What is removed is that one `.pkg`, folder or image, plus the job's archives when every item of the job is installed
and removed and the archive was unpacked completely (with **Unpack archives** off, or for an archive whose content was
never extracted, it is kept). Just before it deletes, the service looks again that the download is still finished. The one remover (`remove_download`) uses `lstat`, never follows a link, does not cross devices, and refuses
a path that is not inside the job's output, an output that is not inside the download folder, the download folder
itself, and anything another queued or running install still uses.

### Without ShadowMountPlus: what is installed, from the console's own records

`src/installed.c` reads what the console itself records, read-only, so a PKG that the console installed itself can be confirmed and
"already installed" works without SMP. It was written from the facts of those records, not from SMP's code (GPL-3.0).
`installed_state(title_id, kind, content_id, &version)` answers installed, not installed or unknown, and names the source
that answered:

| kind | source | what it says |
|---|---|---|
| base | `/system_data/priv/mms/app.db` (SQLite, opened `SQLITE_OPEN_READONLY` with a 1.5 s busy timeout, only `SELECT metaDataPath FROM tbl_contentinfo WHERE titleId = ?`) tells where the title's package is (`<metaDataPath minus /sce_sys>/app.pkg`); also `/user/app/<TITLE_ID>/app.pkg` and the extended drives' `user/app` and `ps5/user/app` | the installed `app.pkg` is read like any package: its `APP_VER` and (when the caller has one) its content id. A row without an `app.pkg` (a registered game folder) is "unknown", never a proof |
| patch | `/user/patch/<TITLE_ID>/patch.pkg` (and the extended drives) | the installed patch package is read: its `APP_VER` is the installed patch version |
| DLC | `/user/addcont/<TITLE_ID>/<label>/` (and the extended drives), the label being the end of the DLC's content id (`PREFIX-TITLEID_00-LABEL`) | present and not empty is installed; no version |

Without a readable `app.db` the base is found from its files alone. A source that is not there (no `/user/patch` or
`/user/addcont` folder at all, an unreadable database and no `app.pkg`, a title id that is not `AAAA00000`, a DLC without a
content id) answers *unknown*; only a readable source that has nothing answers *not installed*. Unknown always means
"keep the files".

A package's own header is read the same way (`pkg_read_meta`: content id, `TITLE_ID`, `TITLE`, `CATEGORY`, `APP_VER` from its
`param.sfo`), so without SMP a `.pkg` is classified with its title, kind (base, patch, DLC) and version, not only by its
name. With SMP the service keeps using SMP's `games/info`; the records are used only when SMP's answer is missing.

A `.pkg` goes into the install queue (see *Direct install*; the PS5's installer reads the local file from
`/stream/<token>/<name>`), the same as from a link but from the disk. Game folders and images answer "Installing game
folders and images needs ShadowMountPlus".

What the queue calls installed is enough to say so, not to delete files. So after that the records are looked at for
up to four times the usual wait (2 minutes, every second). Because an installed package can appear before the install
has finished, the records alone confirm (and so allow a delete) only when all of this holds: the installed package (a
base's `app.pkg`, a patch's `patch.pkg`, or the `.pkg` inside a DLC's folder) has the title's version in its header (a
DLC: exactly the item's content id) and is the same size as the downloaded file; for a base, `app.db` (when it can be
read) has a row for the title; and the same answer with the same size has stood for 15 seconds.
Anything less keeps the files, with `kept_reason`: "A different version is installed.", "The installed package is not the
same size as the download.", "No installed package with this content id was found.", "The system's app list has no entry
for this game.", "The installation was not finished long enough to be sure." or "The installation could not be
confirmed." The same rules fill in what SMP leaves out (its `games/info` saying a patch is installed without a version).

Firmware caveats (not seen on a console yet): the database's name and columns are those ShadowMountPlus reads on the
firmwares it supports; if they differ, the lookup fails and the files answer (or it is unknown). The `addcont` layout
(`<TITLE_ID>/<label>/`) is taken from how the system names its content folders; if a firmware lays it out differently the
answer is "not installed", which keeps the files. A base's `app.pkg` can appear while the install is still finishing, which is why
the size and the 15 seconds are required. The size check assumes the console keeps the package as it was read; if it does
not, the files are simply never deleted.

Host tests read `DEBRID_SMP_PORT`, `DEBRID_TEST_DATA`/`DEBRID_TEST_MNT`/`DEBRID_TEST_USER` (stand-ins for `/data`, `/mnt`
and `/user`), `DEBRID_TEST_APP_DB`, `DEBRID_TEST_VERIFY_MS`, `DEBRID_TEST_SETTLE_MS` (the 15 seconds) and `DEBRID_TEST_DESTS_TTL_MS` (never on the console).

## Security notes

- Host names on the internet are looked up through DNS over HTTPS at Cloudflare or Google when one of them answers, else with
  the console's own DNS. They see the names of the servers the app talks to, not what is asked there. Names and addresses on
  your own network are never sent to them.
- What you type in Search goes to Knaben and BTDigg, without anything that says who you are; the hashes of the results go to
  TorBox or Premiumize when that is the chosen service.
- The service listens on `127.0.0.1` only: only programs on the console can reach it, and there is no page for a phone
  or browser. (A host build can be opened to the network with `DEBRID_LISTEN_ANY=1` for debugging; that switch is compiled
  out of the console payload.) It has no password, and no key is ever sent out.
- Changes need an `X-Debrid-Manager` request header, so a web page on another site cannot drive the server from your
  browser.
- The QR code of a sign-in only ever shows the service's own sign-in page, never an address that carries the
  console's secret device code.
- Folders are limited to `/data/...`, `/mnt/usbN/...` and `/mnt/extN/...`.

## Build

The PS5 toolchains are used in place, not copied into this repository. By default they are looked for in `../deps`:

- `deps/ps5-sdk-full`: payload SDK with libcurl 8 and OpenSSL 3 (for the service payload). Another PS5 payload SDK
  that has libcurl works too: set `PS5_PAYLOAD_SDK` to its folder. When `PS5_PAYLOAD_SDK` is unset and `../deps` has
  none, the build uses the SDK cached on the Mac (`~/Library/Caches/ps5vr-temporal-upscale/ffmpeg-n9.1/ps5-payload-sdk`)
  when it exists.
- **The payloads' startup code is built here** (`tools/build_crt.sh`, needs LLVM 18): the SDK's `crt1.o` ends a program
  before `main()`, without a message or a log line, on a firmware it has no entry for, and release v0.42 stops at 13.60.
  The app then only says "The service did not start within 15 seconds". The script takes the source of that release
  (downloaded once, checked by SHA-256), applies `tools/sdk/*.patch` (upstream's entry for 14.00 to 14.42) and makes
  `build/crt/crt1.o`, which both payloads are linked with; the SDK's own file is not changed. `tools/payload_firmware.py`
  then looks for the comparison with each of those versions in both ELFs, and the build stops when one is missing.
  For a newer firmware, add upstream's entry as a patch and its version to `NEEDED` in that tool.
- python3, clang/gcc with C++, and for the host build libcurl (`HOST_CURL`) and libarchive (`HOST_ARCHIVE`) and SQLite 3 (`libsqlite3`, with its header; the payload SDK has it).
- **Premiumize's sign-in needs this app's Premiumize OAuth client ID**: `PREMIUMIZE_CLIENT_ID` in the environment,
  or else `PREMIUMIZE_CLIENT_ID` in the project `.env` (with `../PS5VR/.env` as a legacy fallback). Only the public
  client ID is parsed (as data: the file is never sourced) and compiled into `debrid-manager.elf`, and nothing else
  carries it: not the title's own code, not the repository, not the build output. Never commit `.env`.
  Premiumize's device code flow (`POST /token` with `response_type=device_code` and `client_id`, then `grant_type=device_code`
  with the code and `client_id`) takes **no client secret**, so a `PREMIUMIZE_CLIENT_SECRET` in the file is ignored: it is
  never read, compiled in or printed. Without the ID a developer build warns and Premiumize cannot be signed in to
  (TorBox and Real-Debrid are not affected); a release build (`./build.sh title`) stops with one line.
  `DEBRID_ENV_FILE` names the one file to read instead (empty: none), which is how the tests build without an ID.

```sh
./build.sh host      # build for the PC, for testing        -> build/host/debrid-manager
./build.sh payload   # PS5 server payload, installer helper  -> build/debrid-manager.elf, build/pkg-installer.elf
./build.sh package   # zip with payload and README          -> build/debrid-manager-<version>.zip
./build.sh title     # the release (macOS): payload + title    -> build/PPSA83626.zip and .sha256
./build.sh all       # host, payload, package, and the title where its inputs exist
tests/test_host.sh   # end-to-end test of the PC build against tests/mock_torbox.py
tests/test_direct_install.sh   # direct installs, against a stand-in for the console
python3 -I tests/test_pkg_installer.py   # the installer helper alone
python3 -I tests/test_payload_firmware.py   # the check that a payload starts on the newest firmware
tests/test_unpack.sh # unpacking, on real zip and rar files
bash title/tests/run.sh   # the title's logic, against a fake service (run outside the sandbox: it binds ports)
title/tools/preview.sh <scene>   # renders a screen to a PNG on the Mac (--list names the scenes)
```

The host build and the tests also run on macOS (with Homebrew's bash). The CA certificates are compiled into the binary
by `tools/embed.py`; the service embeds nothing else.

### The release build (`./build.sh title`)

On an Apple Silicon Mac, with the inputs `title/tools/build-mac.sh` lists (see [title/README.md](../title/README.md)):

1. It stops with one line when the Premiumize client ID is missing, before building anything.
2. It builds `build/debrid-manager.elf` with the ID, and checks by count that the ELF carries it (the value is never printed).
3. `title/tools/build-mac.sh` builds the title with that ELF, the installer helper and `release-notes.txt` among its assets
   (`assets/debrid-manager.elf`, `assets/pkg-installer.elf`, `assets/dm/release-notes.txt`), and `build.sh` checks the title's copies are the same files.
4. `tools/package_title.py` packs `title/dist/PPSA83626` into `build/PPSA83626.zip` and writes `build/PPSA83626.zip.sha256`.
   It makes exactly what the service's title update accepts (every entry under `PPSA83626/`, folders included, no links,
   executables (`eboot.bin`, `.prx`, `.sprx`, `.elf`, `.self`) and folders 0755 and every other file 0644 whatever the build
   output's modes were, `eboot.bin`, `sce_sys/param.json` with `titleId` `PPSA83626` and a `contentVersion` equal to
   `APP_VERSION`, 2 GiB package and 4 GiB unpacked at most) and refuses test output, screenshots, klog and `.env`.
5. `tools/check_client_id.py` checks that the ID is in no file of the package except `assets/debrid-manager.elf`.

At release time `payloads.json` is regenerated from the exact release ELF (`tools/payload_catalog.py`) and published beside
`PPSA83626.zip` and its checksum; none of that is done by `build.sh`.

## Tests and code map

`tests/mock_torbox.py` imitates the TorBox, Real-Debrid, Premiumize and AllDebrid APIs, the four sign-ins with a code and
GitHub's release list (with its redirecting asset addresses and the files behind them), and serves test files with Range support, broken connections, throttling and errors.
`tests/test_host.sh` runs the PC build against it: signing in to each service with a device code, Real-Debrid's
token renewal, Premiumize's cloud, transfers and hoster links, AllDebrid's torrents, saved links and links that are prepared
first, the account status (slow, refused and unreachable services), rest mode (the service's socket reopened, a running
download finishing, a download that waited to retry asking for a new link), a new copy replacing the running one,
lists and paging, the folder browser, single and multi-connection downloads, resume after pause and after a
restart, readable errors, partial files kept when a server misbehaves, in-order USB writes, the log (no secrets in
it), cancel and checksums, and title updates (a swap, refused packages, a checksum mismatch, rollback, waiting for the
title to close, repair after a crash, and the package `tools/package_title.py` makes), the 404 at `/`, and installing downloads through a stand-in for ShadowMountPlus
(`tests/mock_smp.py`: classification, the queue, folders and images, guards, delete after install, auto-install, the
allow-list and the fallback through the console's own installer).
`tests/test_direct_install.sh` runs the direct install against `tests/fake_loader.py` (a stand-in for the payload loader and the
console's installer) with the real helper built for the PC, and `tests/test_pkg_installer.py` tests that helper alone. Both
`test_host.sh` and `test_direct_install.sh` run their parts side by side, and take part names to run only those.

The device code sign-ins and the rest mode handling were verified against that mock and on the PC build. The
download speeds above were measured on a console.

```
src/main.c       start-up: one copy at a time, stopping an older server
src/httpd.c      small HTTP/1.1 server (a thread per connection); reopens its socket after rest mode; stop signals
src/api.c        JSON API: health, status, signin, logout, list, rd/*, pm/*, ad/*, dirs, mkdir, download, jobs/*, settings,
                 sha256, title/update, installs/*, quit; no page (`/` is a 404)
src/signin.c     signing in with a device code: asking each service, polling, storing the key
src/net.c        providers, key storage, HTTPS client (libcurl), socket tuning
src/torbox.c     TorBox client and its part of the sign-in
src/realdebrid.c Real-Debrid client, its sign-in and the token renewal
src/premiumize.c Premiumize client and its part of the sign-in
src/alldebrid.c  AllDebrid client and its part of the sign-in
src/search.c     the live search: asking Knaben and BTDigg, what TorBox and Premiumize already have, adding a result
src/accounts.c   who is signed in where, asked in the background; which sign-in is no longer accepted
src/dl.c         queue and downloads: curl_multi on one thread, connection control, link refresh, resume
src/stream.c     serves a package to the console's installer: reads ahead from the service, renews its link
src/tbservers.c  TorBox's download servers: which one to try when one does not answer
src/instqueue.c  the install queue: one package at a time into the console's installer, and what became of it
src/instcheck.c  what a package is, read through its link, and what to ask before it is installed
src/installer.c  starts the installer helper through the payload loader and talks to it
installer/       that helper, pkg-installer.elf: makes the console's install call (GPL-3.0-or-later, a program of its own)
src/writer.c     disk writer thread
src/platform.c   PS5 payload / PC differences (paths, notifications, the console's address)
src/update.c     update check (and the title package's release data)
src/titleupdate.c  installs a new title (PPSA83626.zip) by renaming folders while the title is closed
src/smp.c        installing finished downloads through ShadowMountPlus: classification, queue, drives, guards, clean-up
src/installed.c  what is installed (app.db, /user/app, /user/patch, /user/addcont) and what a .pkg is, read-only
title/           the full-screen title (see title/README.md); core/ is its logic, kit/ its screens, tests/ its host tests
tools/           embed.py (CA bundle), package_title.py (the release package), check_client_id.py, payload_catalog.py
src/extract.c    unpacks downloaded archives (zip: the SDK's libarchive, or src/aeszip.c for AES; rar: src/rar.cpp with UnRAR); reads the
                 real unpacked size first (see Disk space)
third_party/unrar  UnRAR source from RARLAB, unmodified; its licence is third_party/unrar/license.txt
```

APIs used:
- TorBox: `GET /v1/api/user/auth/device/start`, `POST /v1/api/user/auth/device/token` (sign-in);
  `GET /user/me`, `GET /{torrents,webdl,usenet}/mylist`, `GET /{torrents,webdl,usenet}/requestdl`.
- Real-Debrid: `/oauth/v2/device/code`, `/oauth/v2/device/credentials`, `/oauth/v2/token` (sign-in and renewal);
  `/rest/1.0/user`, `/torrents`, `/torrents/info/{id}`, `/downloads`, `/unrestrict/link`.
- Premiumize: `POST /token` (sign-in); `/api/account/info`, `/api/folder/list`, `/api/item/details`,
  `/api/transfer/list`, `/api/transfer/directdl`.
- AllDebrid: `/v4.1/pin/get`, `/v4/pin/check` (sign-in); `/v4/user`, `/v4.1/magnet/status`, `/v4/magnet/files`, `/v4/user/links`,
  `/v4/link/unlock`, `/v4/link/delayed`, `/v4/magnet/upload` (search).
- Search: Knaben (`POST /v1`) and BTDigg (its result page); TorBox `GET` and `POST /torrents/checkcached` and
  `POST /torrents/createtorrent`, Real-Debrid `/torrents/addMagnet` and `/torrents/selectFiles/{id}`, Premiumize
  `/api/cache/check` and `/api/transfer/create`.
- DNS over HTTPS: 1.1.1.1 and 1.0.0.1 (Cloudflare), 8.8.8.8 and 8.8.4.4 (Google).
- GitHub: the latest releases of this project (update check, `api.github.com/repositories/1515296719/releases`) and its assets `PPSA83626.zip`, `PPSA83626.zip.sha256` and `SHA256SUMS`, from github.com and githubusercontent.com only.
- ShadowMountPlus: `POST /api/v1/scan` with `{"reset_attempts":true}` after a title update (best effort); for installing:
  `version`, `packages`, `packages/icon`, `packages/queue`, `sources/install`, `games/info`,
  `games/storage/status`, `games/storage/cancel`, `storage`, `files/mkdir` (see the section above).

## Credits and license

The installer helper's credits (PS5 React, ps5upload, ShadowMountPlus, elfldr and the PS5 payload SDK) are in
`installer/NOTICE`.

RAR archives are read with [UnRAR](https://www.rarlab.com/rar_add.htm) by Alexander Roshal: UnRAR source code may be
used in any software to handle RAR archives without limitations free of charge, but cannot be used to develop RAR
(WinRAR) compatible archiver and to re-create RAR compression algorithm, which is proprietary. Some RAR test files in
`tests/fixtures` come from libarchive (BSD) and SharpCompress (MIT).

Debrid Manager is based on [torbox-ps5](https://github.com/roieeedouek/torbox-ps5). The download engine of its
version 1.1 (curl_multi, the disk writer thread, connection control, link refresh, USB in-order mode) was written
by [temp-latif07](https://github.com/temp-latif07) in a fork.

The QR code is drawn by the QR Code generator library of [Project Nayuki](https://www.nayuki.io/page/qr-code-generator-library)
(MIT license), in `title/third_party/qrcodegen`. The title's interface is built on the PS5_VKHomebrewUI kit
(GPL-3.0-or-later, with its fonts and sounds under their own licences listed in `title/ps5/ASSETS.md`). The way the server survives rest mode and replaces a running copy follows
[PS5 Homebrew Starter](https://github.com/MiladRTX/ps5-homebrew-starter), whose patterns come from Breeze.
