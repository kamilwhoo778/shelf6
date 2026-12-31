# Repository instructions

## Console debugging

Available services, when running on the console:

- TCP 2323: shsrv shell (for debugging only: the app does not use it).
- TCP 2121: FTP server (ftpsrv).
- TCP 3232: klogsrv kernel logs.
- TCP 9021: elfldr payload loader.
- TCP 8084: Payload Manager web interface and API.
- TCP 744: ps5debug-NG server.
- TCP 755: ps5debug-NG asynchronous debug events.
- UDP 1010: ps5debug-NG console discovery broadcast.

## Git identity

- Use `JohninNL` as the Git author and committer name.
- Use `johninnl@proton.me` as the Git author and committer email.
- Push source to GitHub `johninnl-mirror/debrid-manager` (`https://github.com/johninnl-mirror/debrid-manager`, remote `github`, branch `main`, which local `main` tracks). `gh` is logged in as `johninnl-mirror`: verify that this is the active `gh` account before pushing. The Git author and committer identity must remain `JohninNL <johninnl@proton.me>`.
- The GitHub history starts at one commit that holds the 2.4.1 source. Never push a commit, branch or tag made before it. Bring older work over with `git cherry-pick` or as a patch, never with a merge, which would bring the earlier history along. Push tags by name, never with `--tags`, `--all` or `--mirror`.
- GitLab `johninnld/debrid-manager-ps5` (`https://gitlab.com/johninnld/debrid-manager-ps5`, project number `90242554`, remote `gitlab`; `glab` is logged in as `johninnld`) is retired: nothing is pushed or released there any more. It must stay online as it is, see "Leaving GitLab".

## Leaving GitLab

Releases go to GitHub only, from 2.5.1 on (decided 2026-12-29). 2.5.0 is the last release on GitLab and the bridge for older apps: versions up to 2.4.1 look for updates on GitLab only and refuse release files from any other host. They update to 2.5.0 from there, and 2.5.0 finds everything newer on GitHub.

- Keep the GitLab project public, with release 2.5.0 as its newest release and that release's files untouched. Publish nothing newer there and delete nothing. If it goes, apps up to 2.4.1 stop finding updates and have to be updated by hand.
- Payload Manager set up with the old address reads `payloads.json` from GitLab's `main`. It stays at 2.5.0; `docs/GETTING-STARTED.md` tells players the new address.

Still open, in this order:

1. Have the RecompStore entry read the GitHub releases, if the app is still wanted there, and move the open GitLab issues.
2. Leave GitLab up long enough for players to update, then remove it. Ask the owner first.

## Release notes

- Keep `release-notes.txt` in sync with the release being built. The application embeds this file and displays it as What's new after an update.
- Put the release title on the first line, followed by a blank line and short, plain-language bullet points describing user-visible changes. The dialog supplies its own title and displays the remaining lines.
- Explain what changed and when it helps. Avoid internal implementation details, commit lists, unsupported claims and filler. Keep lines readable on the PS5 and on phones.
- Use the same file for the annotated release tag, for example `git tag -a vX.Y.Z -F release-notes.txt`, so the release and the app show the same notes.
- Regenerate the root `payloads.json` from the exact release ELF with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`; commit it and publish the same file as a release asset. Verify its checksum against the published ELF. Payload Manager reads it from `https://raw.githubusercontent.com/johninnl-mirror/debrid-manager/main/payloads.json`, so push `main` once the release is up.
- Publish the release on GitHub only: push the tag by name, then `gh release create vX.Y.Z --verify-tag --title "Debrid Manager X.Y.Z" --notes-file release-notes.txt` with the five assets `PPSA83626.zip`, `PPSA83626.zip.sha256`, `debrid-manager.elf`, `payloads.json` and `SHA256SUMS`. The app checks the title package against the published `PPSA83626.zip.sha256` (or its line in `SHA256SUMS`) and refuses a release that has neither.

## Store listings (ProsperoStore and RecompStore)

ProsperoStore takes public GitHub repositories and GitHub releases, so its listing uses `johninnl-mirror/debrid-manager`. The RecompStore entry was made for the GitLab releases of `johninnld/debrid-manager-ps5`; RecompStore did not list the app on 2026-12-29 (absent from `ids.php`), and the entry has to name GitHub before it can offer anything newer than 2.5.0. Every release must keep to these rules, or listings break or updates stop:

- Publish a normal GitHub release on the project above: not a draft and not a pre-release. Every release is offered to players, so only publish one meant for them.
- Tag every release `vX.Y.Z` with the version itself (never `latest` or `nightly`). ProsperoStore's `version` is the tag without the `v`.
- Keep the asset name `PPSA83626.zip` (the title ID's name) on every release. RecompStore finds the file by asset name, and ProsperoStore pins its URL `https://github.com/johninnl-mirror/debrid-manager/releases/download/vX.Y.Z/PPSA83626.zip`. Attach no second `.zip` to a release.
- The zip is the app folder with `PPSA83626/` at the top, holding `eboot.bin` beside `sce_sys/param.json`. It is a `.zip` (not `.7z`, `.ffpkg` or `.ffpfsc`), with no links or special files, and `sce_sys/icon0.png` is present: it is the store icon (512x512 recommended, at least 256x256).
- Raise `contentVersion` in `title/ps5/sce_sys/param.json` on every release (`NN.NNN.NNN`, for example 2.0.1 is `02.000.001`). ProsperoStore offers an update only when it goes up.
- Never replace or re-upload an asset after it is published. ProsperoStore pins its SHA-256, and the app's updater trusts the published `PPSA83626.zip.sha256` and `SHA256SUMS` (publish both with every release, made from the exact zip). To fix a release, make a new version.
- Title ID: `PPSA83626` (since 2.0.1). It was checked free on 2026-12-13: absent from `https://recompstore.com/api/ids.php` (taken, reserved and catalog), `https://prosperostore.net/api/v1/index.json`, GitHub code search and the web, and outside `PPSA97001` to `PPSA97999` (the block RecompStore keeps for apps it moves). Never change it again: consoles, both stores and the in-app updater know the app by it. Releases up to 2.0.0 used `PPSA97630`, which belongs to TorBox Downloader (`roieeedouek/torbox-ps5`); never reuse it and never touch a `PPSA97630` folder on a console. The name stays "Debrid Manager" (unique in both stores, and it must not contain a listed app's name).
- The release must not contain game files or other copyrighted material.
- Every release rebuilds two ELFs inside the zip: `assets/debrid-manager.elf` (the service, `src/`) and `assets/pkg-installer.elf` (the installer helper, `installer/`, which the service sends to the payload loader). ProsperoStore flags an unreviewed helper ELF on each release until a maintainer has looked at it, and RecompStore scans every release on VirusTotal. Keep the source of both public in the repository, and expect a short hold on each update.
- The repository is MIT licensed (`LICENSE`, plain MIT text so that GitHub detects it; keep it that way) and ProsperoStore's `license` field is `MIT`. `NOTICE` names the service files that still hold lines from TorBox for PS5 (published without a licence, so those lines stay with their authors) and carries the UnRAR notice; delete that part of `NOTICE` only if its authors allow MIT, and update its file list when such code is rewritten. The bundled service ships with both files (`title/ps5/assets.json`). The installer helper (`installer/`) is GPL-3.0-or-later with its own `LICENSE` and `NOTICE`; keep it a program of its own, and put no GPL code in `src/`. The unRAR licence rules out GPL for the service; the app's `eboot.bin` is GPL-3.0-or-later as a whole because it links GPL parts.
- ProsperoStore listed 2.0.1 on 2026-12-13 and withdrew it the same day because the GitHub repository it named was gone: a listing goes when its repository goes, so never delete or rename `johninnl-mirror/debrid-manager` while it is listed. It is listed again since 2026-12-28 (pull request 2200, with 2.5.0): the catalog looks for a newer GitHub release every day and proposes the update itself.
- Store records, for reference: ProsperoStore `apps/<TITLEID>.json` in `darkxex/ps5-homebrew-catalog` (kind `tool`, category `utilities`, `internalOnly` `true` because the app must live in `/data/homebrew`, `icon_url` the `title/ps5/sce_sys/icon0.png` of the release tag on `raw.githubusercontent.com`; check it with `python3 -m catalog check` and `verify PPSA83626` in a clone of that repository; sent by pull request from `johninnl-mirror`, the account that owns the listed repository). RecompStore entry made through `https://recompstore.com/submit` (category `apps`, `source` `{"type":"gitlab","repo":"johninnld/debrid-manager-ps5","asset":"PPSA83626.zip"}`; its form needs no GitHub sign-in for a gitlab.com project; `requires` `loader`, `smp`, `internet`, `canMove` `false`).
