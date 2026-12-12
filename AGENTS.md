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
- Keep the asset name `PPSA97630.zip` (the title ID's name) on every release. RecompStore finds the file by asset name, and ProsperoStore pins its URL `.../releases/download/vX.Y.Z/PPSA97630.zip`.
- The zip is the app folder with `PPSA97630/` at the top, holding `eboot.bin` beside `sce_sys/param.json`. It is a `.zip` (not `.7z`, `.ffpkg` or `.ffpfsc`), with no links or special files, and `sce_sys/icon0.png` is present: it is the store icon (512x512 recommended, at least 256x256).
- Raise `contentVersion` in `title/ps5/sce_sys/param.json` on every release (`NN.NNN.NNN`, for example 2.0.1 is `02.000.001`). ProsperoStore offers an update only when it goes up.
- Never replace or re-upload an asset after it is published. ProsperoStore pins its SHA-256, and both stores check GitHub's asset digest. To fix a release, make a new version.
- Title ID: `PPSA97630` is shared with TorBox Downloader (`roieeedouek/torbox-ps5`) in both stores and lies inside `PPSA97001` to `PPSA97999`, the block RecompStore keeps for apps it moves, so RecompStore's form refuses it and ProsperoStore can only list it as `apps/PPSA97630-debrid-manager.json` with a conflict warning. Moving to our own ID is an open decision. A new ID must be outside that block and absent from `https://recompstore.com/api/ids.php` and `https://prosperostore.net/api/v1/index.json`, and once listed it never changes again. The name stays "Debrid Manager" (unique in both stores, and it must not contain a listed app's name).
- The release must not contain game files or other copyrighted material.
- Every release rebuilds `debrid-manager.elf` inside the zip. ProsperoStore flags an unreviewed helper ELF on each release until a maintainer has looked at it, and RecompStore scans every release on VirusTotal. Keep the service's source public in the repository, and expect a short hold on each update.
- `LICENSE` must allow redistribution of the release. ProsperoStore's `license` field must match the licence GitHub detects for the repository.
- After publishing, ProsperoStore's daily job opens the catalog update itself; RecompStore picks up the new release from GitHub. Neither needs a manual store edit for a normal release.
- Store records, for reference: ProsperoStore `apps/<TITLEID>.json` in `darkxex/ps5-homebrew-catalog` (kind `tool`, category `utilities`, `icon_member` `PPSA97630/sce_sys/icon0.png`, pull request from the `Debrid-Manager` account). RecompStore entry made through `https://recompstore.com/submit` (category `apps`, `source` `{"type":"github","repo":"Debrid-Manager/debrid-manager-ps5","asset":"PPSA97630.zip"}`, `requires` `loader`, `smp`, `internet`, `canMove` `false`).
