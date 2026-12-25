# Repository instructions

## Console debugging

Available services, when running on the console:

- TCP 2323: shsrv shell (for debugging only: the app does not use it).
- TCP 2120: FTP server.
- TCP 3232: klogsrv kernel logs.
- TCP 9021: elfldr payload loader.
- TCP 8084: Payload Manager web interface and API.
- TCP 744: ps5debug-NG server.
- TCP 755: ps5debug-NG asynchronous debug events.
- UDP 1010: ps5debug-NG console discovery broadcast.

## Git identity

- Use `JohninNL` as the Git author and committer name.
- Use `johninnl@proton.me` as the Git author and committer email.
- Publish to GitLab `johninnld/debrid-manager-ps5` (`https://gitlab.com/johninnld/debrid-manager-ps5`, project number `90242554`, remote `gitlab`; `glab` is logged in as `johninnld`). The app's update check, the payload catalog and the homebrew stores read its releases and its `main` branch. GitLab is the only home: the GitHub account was suspended, releases up to 2.0.2 were published there, and nothing may point to GitHub again. Verify the active `glab` account before pushing or releasing; the Git author and committer identity must remain `JohninNL <johninnl@proton.me>`.

## Release notes

- Keep `release-notes.txt` in sync with the release being built. The application embeds this file and displays it as What's new after an update.
- Put the release title on the first line, followed by a blank line and short, plain-language bullet points describing user-visible changes. The dialog supplies its own title and displays the remaining lines.
- Explain what changed and when it helps. Avoid internal implementation details, commit lists, unsupported claims and filler. Keep lines readable on the PS5 and on phones.
- Use the same file for the annotated release tag, for example `git tag -a vX.Y.Z -F release-notes.txt`, so the release and the app show the same notes.
- Regenerate the root `payloads.json` from the exact release ELF with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`; commit it and publish the same file as a release asset. Verify its checksum against the published ELF. Payload Manager reads it from `https://gitlab.com/johninnld/debrid-manager-ps5/-/raw/main/payloads.json`, so push `main` to the `gitlab` remote with it.
- Publish the release with `glab release create vX.Y.Z --notes-file release-notes.txt` and the five assets `PPSA83626.zip`, `PPSA83626.zip.sha256`, `debrid-manager.elf`, `payloads.json` and `SHA256SUMS`. GitLab gives no digest for an asset, so the app checks the title package against the published `PPSA83626.zip.sha256` (or its line in `SHA256SUMS`) and refuses a release that has neither. Push the tag to the `gitlab` remote first.

## Store listings (ProsperoStore and RecompStore)

The homebrew stores install and update Debrid Manager from the GitLab releases of `johninnld/debrid-manager-ps5`. Every release must keep to these rules, or listings break or updates stop:

- Publish a normal GitLab release on the project above, dated now (a release dated in the future is an upcoming release, which the app skips). The stores and the app read GitLab only; there is no GitHub copy. GitLab has no pre-release flag, so every release is offered to players: only publish one meant for them.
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
