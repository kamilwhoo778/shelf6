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
- GitLab `johninnld/debrid-manager-ps5` (`https://gitlab.com/johninnld/debrid-manager-ps5`, project number `90242554`, remote `gitlab`; `glab` is logged in as `johninnld`) is being retired. Day-to-day pushes no longer go there, but it must stay up until the steps under "Leaving GitLab" are done.

## Leaving GitLab

Versions up to 2.4.1 look for updates on GitLab only and refuse release files from any other host; 2.5.0 is the first that reads GitHub. Steps 1 and 2 are done with 2.5.0; 3 and 4 are open. Payload Manager reads `payloads.json` from GitLab's `main`, and RecompStore reads the GitLab releases. If GitLab goes first, installed apps stop finding updates. In order:

1. Make a release that reads GitHub: the update check (`src/app.h`), the allowed hosts and redirects (`src/titleupdate.c`), the address in the startup help (`title/examples/debridmanager/core/shell_model.cpp`), `tools/payload_catalog.py`, `title/ps5/tools/stage-notices.py`, `title/ps5/assets.json`, `title/ps5/ASSETS.md`, `README.md` and the tests. `tools/package_title.py` treats a GitHub address of this project as an error: change that rule too.
2. Publish that release on GitHub and on GitLab, with the same files. The GitLab copy is the only one that installed apps can find.
3. Have the store entries read the GitHub releases, and move the open GitLab issues.
4. Leave GitLab up long enough for players to update, then remove it. An app that has not updated by then has to be updated by hand.

Until GitLab is gone, every release goes to both, with the same files, and the release and store rules below that name GitLab still apply. GitLab's `main` keeps the earlier history, so it does not take a push of the new `main`: commit what a release needs there (the release source and `payloads.json`) on top of `gitlab/main`, and tag that commit.

## Release notes

- Keep `release-notes.txt` in sync with the release being built. The application embeds this file and displays it as What's new after an update.
- Put the release title on the first line, followed by a blank line and short, plain-language bullet points describing user-visible changes. The dialog supplies its own title and displays the remaining lines.
- Explain what changed and when it helps. Avoid internal implementation details, commit lists, unsupported claims and filler. Keep lines readable on the PS5 and on phones.
- Use the same file for the annotated release tag, for example `git tag -a vX.Y.Z -F release-notes.txt`, so the release and the app show the same notes.
- Regenerate the root `payloads.json` from the exact release ELF with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`; commit it and publish the same file as a release asset. Verify its checksum against the published ELF. Payload Manager reads it from `https://gitlab.com/johninnld/debrid-manager-ps5/-/raw/main/payloads.json`, so it has to be committed on GitLab's `main` too (see "Leaving GitLab").
- Publish the release on GitHub (`gh release create vX.Y.Z --verify-tag --notes-file release-notes.txt`) and on GitLab (`glab release create vX.Y.Z --notes-file release-notes.txt`), each with the five assets `PPSA83626.zip`, `PPSA83626.zip.sha256`, `debrid-manager.elf`, `payloads.json` and `SHA256SUMS`. GitLab gives no digest for an asset, so the app checks the title package against the published `PPSA83626.zip.sha256` (or its line in `SHA256SUMS`) and refuses a release that has neither. Push the tag to each remote first: on GitHub it names the commit on `main`, on GitLab the commit on top of `gitlab/main`.

## Store listings (ProsperoStore and RecompStore)

The homebrew stores install and update Debrid Manager from the GitLab releases of `johninnld/debrid-manager-ps5`. Every release must keep to these rules, or listings break or updates stop:

- Publish a normal GitLab release on the project above, dated now (a release dated in the future is an upcoming release, which the app skips). The stores and the apps up to 2.4.1 read GitLab only, so they do not see a release that is only on GitHub. GitLab has no pre-release flag, so every release is offered to players: only publish one meant for them.
- Tag every release `vX.Y.Z` with the version itself (never `latest` or `nightly`). ProsperoStore's `version` is the tag without the `v`.
- Keep the asset name `PPSA83626.zip` (the title ID's name) on every release. RecompStore finds the file by asset name, and ProsperoStore pins its URL `https://gitlab.com/johninnld/debrid-manager-ps5/-/releases/vX.Y.Z/downloads/PPSA83626.zip`.
- The zip is the app folder with `PPSA83626/` at the top, holding `eboot.bin` beside `sce_sys/param.json`. It is a `.zip` (not `.7z`, `.ffpkg` or `.ffpfsc`), with no links or special files, and `sce_sys/icon0.png` is present: it is the store icon (512x512 recommended, at least 256x256).
- Raise `contentVersion` in `title/ps5/sce_sys/param.json` on every release (`NN.NNN.NNN`, for example 2.0.1 is `02.000.001`). ProsperoStore offers an update only when it goes up.
- Never replace or re-upload an asset after it is published. ProsperoStore pins its SHA-256, and the app's updater trusts the published `PPSA83626.zip.sha256` and `SHA256SUMS` (GitLab gives no asset digest, so publish both with every release, made from the exact zip). To fix a release, make a new version.
- Title ID: `PPSA83626` (since 2.0.1). It was checked free on 2026-12-13: absent from `https://recompstore.com/api/ids.php` (taken, reserved and catalog), `https://prosperostore.net/api/v1/index.json`, GitHub code search and the web, and outside `PPSA97001` to `PPSA97999` (the block RecompStore keeps for apps it moves). Never change it again: consoles, both stores and the in-app updater know the app by it. Releases up to 2.0.0 used `PPSA97630`, which belongs to TorBox Downloader (`roieeedouek/torbox-ps5`); never reuse it and never touch a `PPSA97630` folder on a console. The name stays "Debrid Manager" (unique in both stores, and it must not contain a listed app's name).
- The release must not contain game files or other copyrighted material.
- Every release rebuilds two ELFs inside the zip: `assets/debrid-manager.elf` (the service, `src/`) and `assets/pkg-installer.elf` (the installer helper, `installer/`, which the service sends to the payload loader). ProsperoStore flags an unreviewed helper ELF on each release until a maintainer has looked at it, and RecompStore scans every release on VirusTotal. Keep the source of both public in the repository, and expect a short hold on each update.
- The repository is MIT licensed (`LICENSE`, plain MIT text so that GitLab detects it; keep it that way) and ProsperoStore's `license` field is `MIT`. `NOTICE` names the service files that still hold lines from TorBox for PS5 (published without a licence, so those lines stay with their authors) and carries the UnRAR notice; delete that part of `NOTICE` only if its authors allow MIT, and update its file list when such code is rewritten. The bundled service ships with both files (`title/ps5/assets.json`). The installer helper (`installer/`) is GPL-3.0-or-later with its own `LICENSE` and `NOTICE`; keep it a program of its own, and put no GPL code in `src/`. The unRAR licence rules out GPL for the service; the app's `eboot.bin` is GPL-3.0-or-later as a whole because it links GPL parts.
- After publishing, RecompStore picks up the new release from GitLab. ProsperoStore's entry is still to be added by its maintainer, with the RecompStore link and the GitLab release URL (no GitHub account is needed). Once it exists, check that its update job follows the GitLab release before counting on it.
- Store records, for reference: ProsperoStore `apps/<TITLEID>.json` in `darkxex/ps5-homebrew-catalog` (kind `tool`, category `utilities`, `icon_member` `PPSA83626/sce_sys/icon0.png`, to be added through its maintainer, not by a pull request from a project account). RecompStore entry made through `https://recompstore.com/submit` (category `apps`, `source` `{"type":"gitlab","repo":"johninnld/debrid-manager-ps5","asset":"PPSA83626.zip"}`; its form needs no GitHub sign-in for a gitlab.com project; `requires` `loader`, `smp`, `internet`, `canMove` `false`).
