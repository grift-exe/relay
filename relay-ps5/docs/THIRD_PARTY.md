# Relay PS5: third-party components

Relay PS5 is **GPL-3.0-or-later**. The parts below come from elsewhere.

## ProsperoDrop PS5 (GPL-3.0-or-later)

Relay PS5 is a modified fork of [ProsperoDrop PS5](https://github.com/G8Faelz/ProsperoDrop) `v2.2.7` by **G8Faelz**, commit `ea1ac1175a0d0fa20dd26cb6576e80a52746f8b6`. Relay changed the page, art, tile, stream engine and TorBox handling, and removed the self-updater, in December 2026.

## PS5 Download Manager (GPL-3.0-or-later)

ProsperoDrop PS5 is a modified fork of [PS5 Download Manager](https://github.com/jpemendonca/PS5-Download-Manager) (`v2.1.1`) by **jpemendonca**, licensed under GPL-3.0-or-later. All core download, extraction, file manager, PKG installer, and dashboard architecture originates from that project. ProsperoDrop PS5 added firmware 14.00–14.42 support, TorBox enhancements and the automated install workflow.

## BlueBird (GPL-3.0-or-later)

From BlueBird, the upstream author's sibling project, which took them from OmniPad CE:

- `src/log.c`, `src/log.h`: unchanged but for the kernel log tag.
- `src/util.c`, `src/launcher.c`, `src/ui_text.c`, `src/web.c`, `src/main.c`: adapted (names, paths, texts, routes).
- `tools/embed_web.py`, `tools/check_i18n.py`, `tools/mk/ps5.mk`, `Makefile`: adapted.

## PatchDL (GPL-3.0-or-later, with additional terms under section 7)

Game updates build on [PatchDL](https://github.com/knutwurst/ps5-patchdl), **Copyright (C) 2026 Knutwurst**. Relay's own code follows what PatchDL worked out: where Sony lists a game's versions, how the list of an update's parts is read and handed to the PS5's installer, that the last part comes from a server with Sony's own certificate, and that an update only fits the base it was made for. The files concerned (`src/updates.c`, `src/parts.c`, `src/names.c`) say so. PatchDL's terms ask for this line in the program's notices, where Relay PS5 shows it too:

PatchDL · Copyright © 2026 Knutwurst https://github.com/knutwurst/ps5-patchdl

## Sony's root certificate

`assets/certs/sony-root.pem` is the public certificate "SCEI DNAS Root 05", as Sony's update server sends it. Relay PS5 uses it only to check that it is really talking to that server.

## Mozilla root certificates (MPL-2.0)

`assets/certs/mozilla-roots.pem` holds the root certificates Mozilla trusts for websites, as shipped by Ubuntu's `ca-certificates` package (version 20260601~26.04.1, 121 roots). The payload embeds them because the PS5 gives a payload no certificate store of its own. Refresh the file with each release from a current `ca-certificates`:

```bash
cat /usr/share/ca-certificates/mozilla/*.crt > assets/certs/mozilla-roots.pem
```

The certificate data is under the [Mozilla Public License 2.0](https://www.mozilla.org/MPL/2.0/).

## Extraction libraries

Fetched by `tools/get-deps.sh` with fixed versions and checksums, and linked into the ELF:

| Library | Version | Licence |
|---|---|---|
| [libarchive](https://github.com/libarchive/libarchive) | 3.8.11, with the two changes in `tools/patch_libarchive.py` | BSD 2-clause |
| [mbedTLS](https://github.com/Mbed-TLS/mbedtls) | 3.6.8 | Apache-2.0 or GPL-2.0-or-later |
| [zlib](https://github.com/madler/zlib) | 1.3.2 | zlib |
| [liblzma (XZ Utils)](https://github.com/tukaani-project/xz) | 5.8.4 | 0BSD |
| [zstd](https://github.com/facebook/zstd) | 1.5.7 | BSD 3-clause |

## Torrent engine

Fetched by `tools/get-deps.sh` with fixed versions and checksums, and linked into the ELF:

| Library | Version | Licence |
|---|---|---|
| [libtorrent-rasterbar](https://github.com/arvidn/libtorrent) | 2.1.3, with the two changes in `tools/patch_libtorrent.py` | BSD 3-clause |
| [Boost](https://github.com/boostorg/boost), headers only | 1.93.0 | BSL-1.0 |
| [OpenSSL](https://github.com/openssl/openssl) | 3.5.10 | Apache-2.0 |

## Archivo Black

`web/art/archivo.ttf` is [Archivo Black](https://github.com/Omnibus-Type/ArchivoBlack), copyright 2017 The Archivo Black Project Authors, under the SIL Open Font License 1.1.

## JetBrains Mono

`web/art/mono.ttf` holds the Latin letters of [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) 2.304, from the Nerd Fonts 3.5.1 build, copyright 2020 The JetBrains Mono Project Authors, under the SIL Open Font License 1.1.

## PS5 React (GPL-3.0-or-later, with additional terms under section 7)

The full-screen app in `app/` is written with [PS5 React](https://github.com/half144/ps5-react) and built from its source at commit `70ef563be79f58addcc36c52529c0c58e74dd138`. Its terms ask for this line, which Relay's credits show too:

PS5 React — created by half144 and PS5 React contributors. https://github.com/half144/ps5-react

The licences of everything PS5 React brings along are in the app's own `notices` folder.
