# Live search for PS5 and PS4 game torrents

Date: 2026-12-26
Status: Approved design, awaiting implementation plan
Research basis: `../../../../ps5-game-search/docs/PS5-PS4-SOURCE-RESEARCH.md`

## Goal

Let a player search live torrent indexes for PS5/PS4 game releases (fpkg game folders,
ffpkg images, `.pkg` installers, scene releases) from the native title, see which hits are
already cached on their TorBox or Premiumize account, and add a hit to that account so it
appears in the existing provider library and install flow. No self-hosted infrastructure:
the service talks to key-less public indexes directly.

## Scope

In scope

- A new rail screen **Search** in the title (`SectionId::Search`).
- Service routes `GET /api/search` and `POST /api/search/add`.
- Live sources: Knaben API v1 (JSON, key-less) and BTDigg search results (HTML scan, key-less).
- Cache probing for TorBox and Premiumize using their batch endpoints (protocol taken from
  Ghostlight `app/src/cloud_live.cpp`: up to 1000 hashes per request).
- Real-Debrid: no cache probing; hits are shown unchecked and can be added (`addMagnet` +
  `selectFiles`).
- Quick filter chips identical to the personal library: PS4, PS5, FPKG, PKG, PPSA.
- Cached-only toggle, default on for TorBox/Premiumize, with non-cached hits listed
  underneath cached ones when toggled off.
- Persistent on-disk search cache under the service's app directory so reopening Search
  shows results at once.

Out of scope for this pass

- Static catalogue built by GitHub Actions (BT4G RSS, dlpsgame DDL links, BitSearch, xrel).
- DDL hoster search results from dlpsgame.
- Paging beyond the first result pages returned for a query.
- `DM_PROTOCOL` remains 1; routes are additive. An older title ignores them, an older
  service answers 404 which the title shows as search unavailable.

## Service

### Networking additions (`src/net.c`)

- `net_request_json(method, url, bearer, json, timeout_ms, body, err, errlen)` — like
  `net_json` but with `Authorization: Bearer` when `bearer` is non-NULL, caller-chosen
  timeout, used by Knaben and TorBox `checkcached`.
- `net_multipart(url, bearer, const char *fields[][2], int n, timeout_ms, body, err,
  errlen)` — POST `multipart/form-data` for TorBox `createtorrent` (TorBox expects
  multipart, as Ghostlight sends it). Boundary is a fixed constant.
- `net_get_within` already exists for BTDigg and is reused with an 8 s timeout.

### Search module (`src/search.c`, `src/search.h`)

Constants

- Knaben base `https://api.knaben.org/v1` (env override `KNABEN_API_BASE` for tests).
- BTDigg base `https://btdig.com` (env override `BTDIG_BASE`).
- Result cap returned to the title: 1200 hits (`MAX_HITS`). Knaben requests pages of up to
  300 rows using `from`, until a short page, the requested size or the cap is reached.
- Timeouts: Knaben 10 s, BTDigg page 8 s, cache probe request 20 s.

`GET /api/search?q=&platform=&provider=&fresh=0`

Parameters

- `q`: search text (URL-decoded). Empty means browse.
- `platform`: optional `ps5` or `ps4` (set when only that quick chip is active, used for
  the empty-query catalogue only).
- `provider`: `torbox`, `realdebrid`, `premiumize` (required for probing; when absent or
  not signed in no probe runs and all hits are unchecked).
- `fresh`: `1` bypasses the on-disk result and verdict caches.

Query planning

| Condition | Knaben query (`search_field:"title"`, `search_type:"100%"`, cats `[7000000,7015000]`, order `seeders desc`) | BTDigg queries |
| --- | --- | --- |
| `q` empty, no platform or `ps5` | `[PS5]`, all pages up to cap (page size 300) | — |
| `q` empty, `platform=ps4` | `PS4 PKG`, all pages up to cap (page size 300) | — |
| `q` non-empty | `q`, size 100 | `q ffpfsc`, `q ffpkg`; also plain `q` when `q` contains `PS5` (case-insensitive) or matches `PS5-` |

All others of the Knaben request body stay: `order_direction:"desc"`,
`hide_unsafe:false`, `hide_xxx:true`. Pagination starts at `from:0` and advances by the
number of rows returned for each full page.

Normalisation per hit

- `hash` lower-case 40-hex (required; rows without one are dropped).
- `title`, `size_bytes` (number or `null`), `seeders` (`null` when unknown), `date` (ISO
  date or `null`), `origin` (`RuTracker.org`, `1337x`, `BTDigg`, …).
- `details`: details URL when the source gives one (`rutracker.org/forum/viewtopic.php`,
  `1337x.to/torrent/…`, `https://btdig.com/<hash>/<slug>`), else `null`.
- `magnet`: `magnetUrl` from Knaben; for BTDigg derived
  `magnet:?xt=urn:btih:<hash>&dn=<urlencoded name>`.
- `source`: `knaben` or `btdig`.
- `cached`: `true` / `false` after probing TorBox or Premiumize, `null` when unchecked.
- `checked`: `false` for Real-Debrid, absent provider, source failure, and for verdicts
  older than TTL until re-probed.
- `files`: array of file names when TorBox (`list_files=true`) or Premiumize returns them,
  else omitted.
- `error` for a hit is not used; per-source failures go to a `sources` object.

Dedupe: by lower-case hash. When both sources return a hash, the Knaben row wins (it
carries seeders, date and details); `source` lists `knaben`.

BTDigg parsing

- `GET {BTDIG_BASE}/search?q=<urlencoded>&p=<n>` with `User-Agent` from `net_get_within`.
- Rows matched on `class="torrent_name"` anchors; hash is path segment 3 of the href.
- Title: anchor text with tags stripped and HTML entities decoded (`&amp;`, `&#39;`,
  numeric).
- Optional `size` text from `torrent_size` field near the row; `age` from `torrent_age`
  (kept in `age_text`, display only).
- At most 2 pages for interactive search, 800 ms sleep between pages, stop when a page
  yields no rows.
- Query encoding strips nothing; caller passes plain tokens.

Cache probe (`search_probe`)

Verdict cache in memory and on disk (see below). For each hit lacking a fresh verdict for
this provider, probe in batches of at most 1000 hashes.

TorBox (`provider=torbox`, signed in)

1. `POST {TORBOX_API_BASE}/torrents/checkcached?format=object&list_files=true`,
   bearer key, JSON `{"hashes":[ … lower-case … ]}`.
2. Valid reply: `success == true` and `data` is an object or `null`. `data` is keyed by
   lowercase hash with `cached:true`, `size`, `files[]`. Requested hashes absent from
   `data`, or whose row has `cached` absent or false, are `false`. Any other reply shape
   (non-200, missing `success`, `data` neither object nor null) leaves every hash
   `checked:false`.
3. If POST returns 400, 404, 405, 413, 415, 422 or 501: fall back to
   `GET torrents/checkcached?hash=a%2Cb…&format=object&list_files=true` in chunks of 100.
4. On transport error or 5xx: retry once after 300 ms, then leave those hashes `checked:false`.
5. At least 250 ms between requests.

Premiumize (`provider=premiumize`, signed in)

1. `POST {PM_API_BASE}/api/cache/check` with bearer token, form body
   `items%5B%5D=<hash>&items%5B%5D=<hash>…` (≤1000).
2. Parse only when `status == "success"` and `response` is an array of booleans with
   exactly the requested length; index `i` maps to requested hash `i`. `filename[i]` and
   `filesize[i]` fill `files`/`size_bytes` when cached. An invalid reply leaves those
   hashes unchecked, never false.
3. Transport error or 5xx: retry once after 300 ms; 429/401/403 stop probing for this call.
4. At least 150 ms between requests.

Real-Debrid (`provider=realdebrid`, signed in): no request is made; every hit has
`cached:null`, `checked:false`.

Response

```json
{
  "ok": true,
  "query": "mafia",
  "platform": "",
  "provider": "torbox",
  "cached_from_cache": true,
  "generated_at": 1798266000,
  "stale": false,
  "sources": {"knaben": "ok", "btdig": "ok"},
  "hits": [
    {
      "hash": "5bc32557c68200a64df1d320729c101da6268ec2",
      "title": "[PS5] Mafia - The Old Country (Deluxe Edition) (PPSA14251) v1.008 (ffpfsc)",
      "source": "knaben", "origin": "RuTracker.org",
      "size_bytes": 86780000000, "seeders": 7, "date": "2026-08-01",
      "details": "https://rutracker.org/forum/viewtopic.php?t=7000001",
      "magnet": "magnet:?xt=urn:btih:5bc3…",
      "cached": true, "checked": true,
      "files": ["PPSA14251-app.ffpfsc"]
    }
  ]
}
```

`sources` values: `ok`, `timeout`, `rate-limited`, `error`, `skipped`. An upstream failure
never fails the whole request while another source answered; if all fail and no cache
exists the route answers `502`.

### On-disk cache

Directory `search/` under `plat_app_dir()` (`/data/debrid-manager/search/`).

- `lists/<key>.json`: one normalised response per `(q, platform)` without the verdict block,
  holding `generated_at` and hits. `<key>` is the SHA-256 of `q + '\n' + platform`, first
  16 hex characters. Written after every successful live search; previous file replaced
  atomically (write `.tmp`, rename).
- `verdicts.json`: `provider -> hash -> {checked_at, cached, size_bytes, files[]}`.
  Reused while `now − checked_at < 300 s`. Persisted on every probe round.
- `last.json`: the most recent response including `generated_at`.

Behaviour of `GET /api/search`

- `fresh=0`: if a list file exists for this query key, answer from it immediately with
  `cached_from_cache:true` and `stale` true when `generated_at` is older than 900 s.
  Verdicts for the selected provider are merged from memory/disk when still within the
  300 s TTL (`checked:true`); otherwise hits are returned `checked:false`, `cached:null`.
  No upstream request is made on this path.
- `fresh=1` (or no list file): run live query, probe missing/expired verdicts, write list
  and verdict files, answer with `cached_from_cache:false`, `stale:false`.
- `fresh=1` with unchanged query never blocks another title request: search runs on the
  request thread (httpd already handles each request on its own thread); the title issues
  it as a second call after rendering cached results.

### Add route

`POST /api/search/add` (form fields `provider`, `hash`, `magnet`, `name`, `cached`,
`action=add|download|install`)

Resolves via stored credential (`cred_get`), never accepts a token from the title.

- TorBox: `POST {TORBOX_API_BASE}/torrents/createtorrent` multipart fields
  `magnet=<magnet>` (or reconstructed `magnet:?xt=urn:btih:<hash>` when absent) and
  `add_only_if_cached=true` when form `cached=1`, `details=false`, `name=<name>` when
  non-empty. Reply `data.torrent_id` or `data.queued_id` returned as `id`.
- Premiumize: `POST {PM_API_BASE}/api/transfer/create` bearer token, form `src=<magnet>`;
  reply `id`. Existing `pm_call` helper is reused.
- Real-Debrid: `POST /torrents/addMagnet` bearer token form `magnet=<magnet>`; reply `id`,
  then `POST /torrents/selectFiles/<id>` form `files=all`. Existing RD request helper
  (rate limited, token renewed) is reused. Second step failure returns `ok:true` with
  `select_error` text; item still appears in RD library once selected.
- `action=download` / `action=install` (TorBox and Premiumize only): after the add returns
  `id`, the service resolves the item's files and queues the download (`dl_add`, TorBox
  `kind=torrents`, file ids from `mylist`) or starts the install exactly as `/api/download`
  and `/api/install` do for a library item. If the queue refuses (no space, guards), the
  reply is `{"ok":false,"added":true,"id":"…","error":"…"}` with HTTP 409/507 so the
  title can say the item is in the library but was not queued. `action=add` (default)
  performs only the cloud add. For Real-Debrid `action=download|install` behaves like
  `add` and returns `{"ok":true,"added":true,"next":"library"}`.
- Response `{"ok":true,"provider":"torbox","id":"…","queued":true,"job_id":N}`, or error
  JSON with status 400/401/409/502 following existing route style (`json_err`).

## Title

### Core (`title/examples/debridmanager/core`)

`search.hpp` / `search.cpp` (no network, no kit):

- `SearchHit` fields mirroring the service hit (`hash`, `title`, `source`, `origin`,
  `size`, `seeders`, `date`, `details`, `magnet`, `cached` tri-state `Unknown/Cached/NotCached`,
  `checked`, `files`, `age_text`).
- `SearchReply parse_reply(const json::Value&)` incl. `sources` and `generated_at`.
- `bool hit_matches(const SearchHit&, std::string_view query, const lib::QuickSet&)` —
  query substring against title/files like `lib::matches`, then `lib::quick_matches` over
  `hit.title` plus returned file names (same PS4/PS5-either rule as library).
- `void arrange(std::vector<const SearchHit*>&, bool cached_only)` — hides unchecked or
  uncached hits when `cached_only` is on (only meaningful for TorBox/Premiumize); with
  `cached_only` off orders cached hits first, then uncached, each group by seeders
  descending then title.
- `bool probeable(lib::Provider)` — true for TorBox/Premiumize, false for Real-Debrid.
- `std::vector<std::string> probe_hashes(const std::vector<SearchHit>&)` — hashes lacking
  a TTL-fresh verdict that need a `fresh=1` refresh.

`client.hpp`: `search(q, platform, provider, fresh)` → `SearchReply`; `search_add(hit,
provider)` → result with error text.

### Screen (`kit/search_section.cpp/.hpp`, rail wiring)

- Rail item **Search** (`SectionId::Search`) between Premiumize and Downloads, with a
  magnifier icon (`kit/icons.cpp`). Label "Search"; section title "Search".
- Header left: title and status line (`Searching Knaben…`, `updated 4 min ago`, per-source
  failure note). Right: Search pill (opens on-screen keyboard as in the library screen),
  Refresh pill (Square shortcut, issues `fresh=1`).
- Provider chips row: TorBox / Real-Debrid / Premiumize, only signed-in ones enabled,
  initial selection inherited from the provider section last open (`navigation.provider`)
  or persisted last choice (`searchProvider`).
- Quick chips row (reuses `lib::quick_label` and `quick_pattern` via `hit_matches`):
  PS4, PS5, FPKG, PKG, PPSA. "PS4 + PS5 together means either".
- **Cached only** pill: available for TorBox/Premiumize, default ON, stored in title
  preferences (`searchCachedOnly`). For Real-Debrid the pill is hidden and the status line
  reads "Real-Debrid does not check cache".
- Result grid cards: title (up to two lines), size, title ID badge if matched (`PPSA`,
  `CUSA`), format chip (`FFPFSC`, `FFPKG`, `PKG`, `EXFAT`, scene group), source line
  (`Knaben · RuTracker.org`, `BTDigg`), secondary line `seeders · date` when known, cache
  badge (`Cached`, `Not cached`, `Not checked`).
- States: loading with no cached list (spinner text per source), empty after filters
  ("No matches for these filters"), error banner for source failures, offline banner when
  `plat_net_online` is false while showing disk-cached results.
- Provider chip role (account selector): it decides which account is probed for cache
  (`probeable` false for Real-Debrid, whose hits stay unchecked) and which actions a hit
  offers. When only one provider is signed in the chip row shows just that provider.
- Actions on a focused hit depend on provider and hit state (mirrors library buttons):

  | Provider and hit state | Confirm (Cross) | Triangle |
  | --- | --- | --- |
  | TorBox/Premiumize, `cached=true` | **Install** when the hit is an installable `.pkg`, else **Download**: calls `/api/search/add` with `action=download|install`; the service creates the cached cloud item (`add_only_if_cached=true` on TorBox, `transfer/create` on Premiumize), resolves its link(s) through the existing download/install path, queues it in Downloads/Install and the item appears in that provider's library | Details |
  | TorBox/Premiumize, `cached=false` (only listed when Cached only is off) | **Add to cloud** (`action=add`): queues the transfer on the provider; no download/install offered until it is ready in the library | Details |
  | Real-Debrid, any hit (`checked=false`) | **Add to cloud** (`action=add`): `addMagnet` + `selectFiles/files=all`; toast `Added to Real-Debrid`, item appears in RD library where existing Download/Install actions apply | Details |

  Details opens the text viewer showing title, hash, size (size after cache probe may
  replace the source's size), seeders, date, details URL. Square refreshes.
- Why Download/Install needs a cloud item even for a cached hit: TorBox `requestdl` takes
  a `torrent_id` and Premiumize resolves links from a transfer, so a download is always
  preceded by an account-side add. `add_only_if_cached=true` keeps uncached TorBox slot
  limits untouched for a cached hit.
- Behaviour on entry: if `Cache` holds results for current query/provider, show them
  immediately and mark stale if > 15 min old, then automatically issue one `fresh=1`;
  a `fresh=1` refusal/timeout keeps cached list with status note. Empty query triggers
  catalogue request for `[PS5]` (or `PS4 PKG` when only PS4 chip is set at first load;
  switching chips after load filters locally until next Search/Refresh).
- Changing query resets provider list scroll/focus; quick chips keep focus on nearest
  surviving hit; keyboard input handled like library search.

### Preferences

`preferences.cpp`: add `searchCachedOnly` (bool, default true) and `searchProvider`
(string, default empty) to the title's preferences JSON, tolerant of absence.

## Tests

Service (`tests/test_host.sh` new part `search`, mocked by `tests/mock_torbox.py`
extensions or a new mock module):

- Knaben request body captures query, categories, size, order on empty browse (`[PS5]`),
  `platform=ps4` (`PS4 PKG`) and typed query.
- BTDigg HTML fixture parsed: title entity decoding, hash from href, derived magnet, sizes.
- Dedupe by hash picks Knaben row when both sources return it.
- TorBox probe sends one POST batch (`hashes` array ≤1000, lower-case), parses object
  reply incl. `files`, reports absent hashes uncached.
- TorBox POST rejected with 405 → fallback GET path is used in chunks of 100.
- Premiumize probe sends `items[]` form, parses parallel arrays; invalid reply leaves
  `checked:false`.
- Real-Debrid sends no probe request; all hits unchecked.
- `GET /api/search` twice: second (fresh=0) answers `cached_from_cache:true` without
  hitting mock upstream counters; `fresh=1` hits upstream again.
- `POST /api/search/add`: TorBox multipart with `magnet` and `add_only_if_cached=true`,
  Premiumize `transfer/create src=`, Real-Debrid `addMagnet` then `selectFiles/<id>` with
  `files=all`.

Title (`title/tests/test_search.cpp` in `title/tests/run.sh`):

- Reply parsing incl. unknown fields tolerance and missing sources.
- Quick filter matrix: PS4 only, PS5 only, both, FPKG, PKG, PPSA, combos with typed query.
- Cached-only hides unchecked/uncached for TorBox/Premiumize; Real-Debrid ignores it.
- Off mode orders cached before uncached, then seeders.
- `probeable` false for Real-Debrid.

## Risks

- TorBox batch endpoint shape (`{"hashes":[…]}` POST) is taken from Ghostlight's working
  code; the GET fallback covers a change. Premiumize array alignment requires strict
  length check.
- BTDigg markup changes break HTML scan; failure surfaces per-source without hiding
  Knaben results.
- Knaben `lastSeen` lag means seeders are indicative; cache probe verdict is the only
  live availability claim shown to the player.
- Searching copyrighted game indexes carries no redistribution: service stores only
  metadata (hash/title/size/links) in its disk cache under `/data/debrid-manager/search`.
