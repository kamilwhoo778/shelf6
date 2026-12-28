# Assets

The assets the title ships, written from `ps5/assets.json` by
`ps5/tools/build-assets.py --notices`. Only assets with a clear licence are
shipped: in PS5_VulkanTemplate, the asset pack's other files (the `assets`
submodule) stay out, and the samples that use them get the replacements here.

| Path under `/app0/assets/` | Asset | Author | Licence | Samples |
| --- | --- | --- | --- | --- |
| `Roboto-Medium.ttf` | [Roboto Medium](https://fonts.google.com/specimen/Roboto) | Christian Robertson (Google Fonts) | Apache-2.0 | all |
| `dm/app-backdrop.png` | [Debrid Manager backdrop](https://github.com/johninnl-mirror/debrid-manager) (title/art/home-backdrop.png (the home-screen landscape) scaled to 1920x1080; debrid-manager: the shell dims it to about 35%) | The Debrid Manager project | MIT | all |
| `dm/release-notes.txt` | [Debrid Manager release notes](https://github.com/johninnl-mirror/debrid-manager) (a copy of the repository's release-notes.txt, made by title/tools/build-mac.sh before the build) | The Debrid Manager project | MIT | all |
| `debrid-manager.elf` | [Debrid Manager service](https://github.com/johninnl-mirror/debrid-manager) (the payload ./build.sh builds from this repository's src/ (build/debrid-manager.elf), copied by title/tools/build-mac.sh before the build) | The Debrid Manager project | MIT, except parts from TorBox for PS5 and UnRAR (see NOTICE) | all |
| `pkg-installer.elf` | [Debrid Manager installer helper](https://github.com/johninnl-mirror/debrid-manager) (the helper ./build.sh payload builds from this repository's installer/ (build/pkg-installer.elf), copied by title/tools/build-mac.sh before the build) | The Debrid Manager project | GPL-3.0-or-later | all |
| `hui/fonts/inter-regular.huifont` | [Inter Regular](https://github.com/rsms/inter) (European signed-distance-field atlas made with ps5-homebrew-ui's font baker) | The Inter Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/inter-semibold.huifont` | [Inter SemiBold](https://github.com/rsms/inter) (European signed-distance-field atlas made with ps5-homebrew-ui's font baker) | The Inter Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/montserrat-medium.huifont` | [Montserrat Medium](https://github.com/JulietaUla/Montserrat) (European signed-distance-field atlas made with ps5-homebrew-ui's font baker) | The Montserrat Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/dejavu-sans-mono.huifont` | [DejaVu Sans Mono](https://dejavu-fonts.github.io/) (a signed-distance-field atlas, made by ps5-homebrew-ui's tools/bake-fonts.sh) | Bitstream, Inc.; the DejaVu changes are in the public domain | Bitstream-Vera | the UI module |
| `hui/fonts/press-start-2p.huifont` | [Press Start 2P](https://fonts.google.com/specimen/Press+Start+2P) (a signed-distance-field atlas, made by ps5-homebrew-ui's tools/bake-fonts.sh) | The Press Start 2P Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/patrick-hand.huifont` | [Patrick Hand](https://fonts.google.com/specimen/Patrick+Hand) (a signed-distance-field atlas, made by ps5-homebrew-ui's tools/bake-fonts.sh) | Patrick Wagesreiter | OFL-1.1 | the UI module |
| `hui/audio/sfx/glass` | [The glass sound set (ProsperoEden's sound effects)](https://github.com/blackbearreloaded/ps5-homebrew-ui) (generated with ElevenLabs Sound Effects v2 for ProsperoEden, trimmed, faded and levelled by ps5-homebrew-ui's tools/process-sfx.py (its THIRD_PARTY_NOTICES.md)) | BlackBearReloaded | GPL-3.0-or-later | the UI module |
| `hui/audio/sfx/paper` | [The paper sound set (ProsperoPuzzles' sound effects)](https://github.com/blackbearreloaded/ps5-homebrew-ui) (generated with ElevenLabs Sound Effects v2 for ProsperoPuzzles, trimmed, faded and levelled by ps5-homebrew-ui's tools/process-sfx.py (its THIRD_PARTY_NOTICES.md)) | BlackBearReloaded | GPL-3.0-or-later | the UI module |
| `hui/audio/music` | [First Light, Open Strings and Quiet Hours](https://github.com/blackbearreloaded/ps5-homebrew-ui) (48 kHz OGG Vorbis at -18 LUFS, as ps5-homebrew-ui ships them; the home screen's music, sce_sys/snd0.at9, is a loop of 78 seconds of First Light (title/tools/make-home-music.py)) | BlackBearReloaded | GPL-3.0-or-later | the UI module |
| `hui/fonts/Inter-Regular.ttf` | [Inter Regular](https://github.com/rsms/inter) (the TrueType file, for the samples' settings windows in the title's theme) | The Inter Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/Inter-SemiBold.ttf` | [Inter SemiBold](https://github.com/rsms/inter) (the TrueType file, for the samples' settings windows in the title's theme) | The Inter Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/DejaVuSansMono.ttf` | [DejaVu Sans Mono](https://dejavu-fonts.github.io/) (the TrueType file, for the samples' settings windows in the title's theme) | Bitstream, Inc.; the DejaVu changes are in the public domain | Bitstream-Vera | the UI module |
| `hui/fonts/PressStart2P-Regular.ttf` | [Press Start 2P](https://fonts.google.com/specimen/Press+Start+2P) (the TrueType file, for the samples' settings windows in the title's theme) | The Press Start 2P Project Authors | OFL-1.1 | the UI module |
| `hui/fonts/PatrickHand-Regular.ttf` | [Patrick Hand](https://fonts.google.com/specimen/Patrick+Hand) (the TrueType file, for the samples' settings windows in the title's theme) | Patrick Wagesreiter | OFL-1.1 | the UI module |
