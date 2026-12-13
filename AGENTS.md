# Repository instructions

## Console debugging

Available services, when running on the console:

- TCP 2323: shsrv shell.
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
- Publish to GitHub `Debrid-Manager/debrid-manager-ps5` with the repository-owner account `Debrid-Manager` (remote `github`). The app's update check and the homebrew stores read its releases. Verify the active account before pushing or releasing; the Git author and committer identity must remain `JohninNL <johninnl@proton.me>`.

## Release notes

- Keep `release-notes.txt` in sync with the release being built. The application embeds this file and displays it as What's new after an update.
- Put the release title on the first line, followed by a blank line and short, plain-language bullet points describing user-visible changes. The dialog supplies its own title and displays the remaining lines.
- Explain what changed and when it helps. Avoid internal implementation details, commit lists, unsupported claims and filler. Keep lines readable on the PS5 and on phones.
- Use the same file for the annotated release tag, for example `git tag -a vX.Y.Z -F release-notes.txt`, so the release and the app show the same notes.
- Regenerate the root `payloads.json` from the exact release ELF with `python3 tools/payload_catalog.py vX.Y.Z build/debrid-manager.elf > payloads.json`; commit it and publish the same file as a release asset. Verify its checksum against the published ELF.

## Store listings (ProsperoStore and RecompStore)

The homebrew stores install and update Debrid Manager from the GitHub releases of `Debrid-Manager/debrid-manager-ps5`. Every release must keep to these rules, or listings break or updates stop:

- Publish a normal GitHub release, never a draft, on the repository above. The stores read GitHub only, so GitLab mirrors do not count. Pre-releases are offered to players too, so only publish a pre-release meant for them.
- Tag every release `vX.Y.Z` with the version itself (never `latest` or `nightly`). ProsperoStore's `version` is the tag without the `v`.
- Keep the asset name `PPSA83626.zip` (the title ID's name) on every release. RecompStore finds the file by asset name, and ProsperoStore pins its URL `.../releases/download/vX.Y.Z/PPSA83626.zip`.
- The zip is the app folder with `PPSA83626/` at the top, holding `eboot.bin` beside `sce_sys/param.json`. It is a `.zip` (not `.7z`, `.ffpkg` or `.ffpfsc`), with no links or special files, and `sce_sys/icon0.png` is present: it is the store icon (512x512 recommended, at least 256x256).
- Raise `contentVersion` in `title/ps5/sce_sys/param.json` on every release (`NN.NNN.NNN`, for example 2.0.1 is `02.000.001`). ProsperoStore offers an update only when it goes up.
- Never replace or re-upload an asset after it is published. ProsperoStore pins its SHA-256, and both stores check GitHub's asset digest. To fix a release, make a new version.
- Title ID: `PPSA83626` (since 2.0.1). It was checked free on 2026-12-13: absent from `https://recompstore.com/api/ids.php` (taken, reserved and catalog), `https://prosperostore.net/api/v1/index.json`, GitHub code search and the web, and outside `PPSA97001` to `PPSA97999` (the block RecompStore keeps for apps it moves). Never change it again: consoles, both stores and the in-app updater know the app by it. Releases up to 2.0.0 used `PPSA97630`, which belongs to TorBox Downloader (`roieeedouek/torbox-ps5`); never reuse it and never touch a `PPSA97630` folder on a console. The name stays "Debrid Manager" (unique in both stores, and it must not contain a listed app's name).
- The release must not contain game files or other copyrighted material.
- Every release rebuilds `debrid-manager.elf` inside the zip. ProsperoStore flags an unreviewed helper ELF on each release until a maintainer has looked at it, and RecompStore scans every release on VirusTotal. Keep the service's source public in the repository, and expect a short hold on each update.
- The repository is MIT licensed (`LICENSE`, plain MIT text so GitHub detects it; keep it that way) and ProsperoStore's `license` field is `MIT`. `NOTICE` names the service files that still hold lines from TorBox for PS5 (published without a licence, so those lines stay with their authors) and carries the UnRAR notice; delete that part of `NOTICE` only if its authors allow MIT, and update its file list when such code is rewritten. The bundled service ships with both files (`title/ps5/assets.json`). The unRAR licence rules out GPL for the service; the app's `eboot.bin` is GPL-3.0-or-later as a whole because it links GPL parts.
- After publishing, ProsperoStore's daily job opens the catalog update itself; RecompStore picks up the new release from GitHub. Neither needs a manual store edit for a normal release.
- Store records, for reference: ProsperoStore `apps/<TITLEID>.json` in `darkxex/ps5-homebrew-catalog` (kind `tool`, category `utilities`, `icon_member` `PPSA83626/sce_sys/icon0.png`, pull request from the `Debrid-Manager` account). RecompStore entry made through `https://recompstore.com/submit` (category `apps`, `source` `{"type":"github","repo":"Debrid-Manager/debrid-manager-ps5","asset":"PPSA83626.zip"}`, `requires` `loader`, `smp`, `internet`, `canMove` `false`).
