# Debrid Manager title (`PPSA97630`)

The full-screen native front end of Debrid Manager: a PS5 homebrew title drawn with Vulkan
(RADV linked into the title) through the PS5_VKHomebrewUI kit.

This folder is a vendored copy of the PS5 Vulkan Template scaffold, made with

```bash
python3 ../PS5_VulkanTemplate/ps5/tools/new-title.py title --title-id PPSA97630 \
    --name "Debrid Manager" --ui settings --refresh 60
```

- Template revision: `91179df760df1e6c6f2d4d172bc435319d79ff3c` (PS5_VulkanTemplate).
- UI kit revision: `2188642afbcc8d84d36149124f3d9e39dc1b1a05` (PS5_VKHomebrewUI, pinned in
  `ps5/ui/setup-kit.sh`).
- Payload SDK fork revision: `611893fc25ef3e138f5bc2c90d829d8b58174cd2` (PS5_PayloadSDK, pinned in
  `ps5/tools/setup-sdk.sh`).
- Trimmed from the generated copy: the template's screenshots and reel (`ps5/screenshots/`) and glm's
  `doc/` and `test/` folders. Nothing the build or the licence notices need was removed.
- Changed from the generated copy: `param.json` (`contentVersion` `02.000.000`), `icon0.png` (the app's
  `web/icon0.png`), the Roboto font (kept in the repository), and a few scripts. Every script change is marked with a `# debrid-manager:` comment.
  They resolve the sibling PS5 repositories from `<repo>/..` (the title lives in `<repo>/title`), take the
  native tool from `PS5_NATIVE_TOOL`, and read the title's licence texts from this folder instead of a
  separate repository.

## Home-screen art

`art/` holds the source pictures: `home-monolith.png` (the app's tile, `sce_sys/icon0.png`),
`home-backdrop.png` (4032x2268, the 3840x2160 `pic0`/`pic1`/`pic2.dds` backdrops) and `emblem.png`
(the flat logo the in-app mark follows). `tools/make-home-art.py` makes the `sce_sys` files with
`../ddsconv`'s BC7 encoder; `build-mac.sh` runs it when they are missing or older than the art. The
DDS files are build outputs and are not committed.

## How it relates to `debrid-manager.elf`

`debrid-manager.elf` (built from `src/` in the repository root) stays the resident background service:
queue, transfers, extraction, Stream Install and provider requests. This title is its controller-driven
front end and talks to it only over loopback HTTP. The title is a separate program: the ELF contains
code with other licences and is shipped beside the title, never linked into it.

At this stage the title is still the generated "settings" design from the template; the Debrid Manager
screens replace it in later work.

## Building

On an Apple Silicon Mac, from the repository root:

```bash
bash title/tools/build-mac.sh
```

It writes `title/dist/PPSA97630/`: the signed `eboot.bin`, `sce_sys/` (`param.json`, `icon0.png`),
`sce_module/libc.prx`, the assets, and `LEGAL.txt` with `licenses/`. Build files go to `title/build/`
and the SDK fork install to `title/.deps/`; all three folders are git-ignored.

The script creates its own shims in `title/build/mac-shims/` (a no-op `flock`, GNU make as `make`, and a
clang whose resource directory carries the Linux compiler-rt builtins), then runs `ps5/tools/setup-sdk.sh`
and `ps5/tools/build.sh`. The first build installs the SDK fork into `title/.deps/` (it unpacks sample folders that include
`.vscode` files, which a restrictive sandbox refuses; run that first build outside it). The build needs no
network: `Roboto-Medium.ttf` is kept in `ps5/assets/` instead of being downloaded.

Inputs (each can be set in the environment; the defaults assume the PS5 repositories sit beside this
repository, i.e. in `<repo>/..`):

| Variable | Default | What it is |
| --- | --- | --- |
| `PS5_STACK_DIR` | `<repo>/..` | the directory that holds the repositories below |
| `PS5_VULKAN_DIR` | `<stack>/PS5_Vulkan` | RADV release archive (`.deps/native/radv-release`), link recipe, `libc.prx` |
| `PS5_PAYLOAD_SDK_FORK` | `<stack>/PS5_PayloadSDK` | the SDK fork installed into `title/.deps/` |
| `PS5_VKHOMEBREWUI_GIT` | `<stack>/PS5_VKHomebrewUI`, else `<stack>/PS5_VulkanTemplate/.deps/PS5_VKHomebrewUI.git` | a git repository that holds the pinned kit revision |
| `PS5_MESA_FORK` | `<stack>/PS5_Mesa` | read for the notices |
| `COMPILER_RT_ROOT` | `~/Library/Caches/ps5vr-temporal-upscale/compiler-rt-18.1.8` | `lib/linux/libclang_rt.builtins-x86_64.a` |
| `PS5_NATIVE_TOOL` | `<stack>/PS5VR/app/tools/native-mac/ps5-native-tool` | the macOS tool that signs the ELF into `eboot.bin` |

It also needs Homebrew LLVM 18 (`/opt/homebrew/opt/llvm@18`), GNU make 4 (`/opt/local/bin/gmake`), GNU
coreutils (`/opt/homebrew/opt/coreutils`), `cmake`, `ninja` and `python3`. The script stops with one line
when an input is missing.

## Licence

GPL-3.0-or-later. The UI kit, this title's program and screens, and the kit's sounds are
GPL-3.0-or-later (`ps5/licenses/GPL-3.0.txt`); the kit's fonts are OFL-1.1 and Bitstream Vera
(`ps5/ASSETS.md`). The rest of the foundation is MIT (`LICENSE.md`, Sascha Willems'). The built title
carries every part's licence and source reference in `LEGAL.txt` and `licenses/`.
