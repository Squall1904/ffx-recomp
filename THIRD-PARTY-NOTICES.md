# Third-party notices

FFX Recomp is built on other people's work. Each part keeps its own license.

## In this repository

| Part | License | Where |
|------|---------|-------|
| [ps2-native-recomp](https://github.com/exoteric33/ps2-native-recomp), by Samir Nuri and exoteric33 (the engine) | MIT | `framework/engines/ps2-native-recomp/LICENSE` |
| [Recomp Achievements](https://github.com/elripalda/recompachievements), by Ripalda | Recomp Achievements License 1.0 | `framework/engines/ps2-native-recomp/third_party/recompachievements/LICENSE` |
| rcheevos (in Recomp Achievements) | MIT | `.../recompachievements/third_party/rcheevos/LICENSE` |
| cJSON (in Recomp Achievements) | MIT | `.../recompachievements/third_party/cjson/LICENSE` |
| xxHash | BSD 2-Clause | the top of `framework/engines/ps2-native-recomp/runtime/src/gs/gpu/xxhash.h` |
| SMAA (area and search textures) | MIT | the top of `.../runtime/src/gs/gpu/smaa_area_tex.h` and `smaa_search_tex.h` |
| [Real-ESRGAN](https://github.com/xinntao/Real-ESRGAN), by Xintao Wang (the networks "realesr-general-x4v3" behind the HD scenery option and "realesr-general-wdn-x4v3" behind HD films) | BSD 3-Clause | `games/SCES-50490/assets/effects/hd-scenery.LICENSE.txt` |
| [ArtCNN](https://github.com/Artoriuz/ArtCNN), by João Chrisóstomo (the small network "C4F16 DN" behind the HD films option) | MIT | `framework/engines/ps2-native-recomp/runtime/src/gs/gpu/film_net.LICENSE.txt` |
| [M PLUS 2 and M PLUS 1p](https://github.com/coz-m/MPLUS_FONTS), by The M+ FONTS Project Authors (the letters drawn again for HD, the Japanese letters of the launcher and the quick menu, and the mod "English titles") | SIL Open Font License 1.1 | `games/SCES-50490/assets/letters/letters.LICENSE.txt`, `games/SCES-50490/assets/fonts/OFL.txt` |
| [STIX Two Text](https://github.com/stipub/stixfonts), by The STIX Fonts Project Authors (the damage numbers drawn again for HD) | SIL Open Font License 1.1 | `games/SCES-50490/assets/letters/letters.LICENSE.txt` |
| stb_truetype | MIT or public domain | the end of `framework/engines/ps2-native-recomp/host/host_stb_truetype.h` |
| Play! (the IPU decoder's VLC tables) | see the file | `framework/engines/ps2-native-recomp/runtime/src/ipu/NOTICE` |

## Downloaded when building (not in this repository)

| Part | Version | License | How |
|------|---------|---------|-----|
| [SDL2](https://github.com/libsdl-org/SDL) | 2.32.10 | zlib | `framework/engines/ps2-native-recomp/scripts/fetch_sdl2.sh` |
| [wgpu-native](https://github.com/gfx-rs/wgpu-native) | v29.0.1.1 | MIT or Apache 2.0 | `.../scripts/fetch_wgpu.sh` |
| [DirectX Shader Compiler](https://github.com/microsoft/DirectXShaderCompiler) | v1.9.2609 | LLVM, MIT and Microsoft licenses | `.../scripts/fetch_dxc.sh` |
| [LLVM-MinGW](https://github.com/mstorsjo/llvm-mingw) | UCRT x86_64 | Apache 2.0 with LLVM Exceptions; mingw-w64's own licenses | installed separately (BUILDING.md) |

A release zip has all of these texts in `THIRD-PARTY-NOTICES.txt`, made by `games/SCES-50490/scripts/make_sdk.sh`.
