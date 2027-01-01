# Credits and licences

Relay is free software under the [GNU General Public License, version 3 or later](../LICENSE). These are the projects it is made from and with. Thank you to everyone behind them.

## Relay on the PS5

| Part | By | Licence |
|---|---|---|
| [ProsperoDrop PS5](https://github.com/G8Faelz/ProsperoDrop) 2.2.7, which Relay PS5 is a modified fork of | G8Faelz | GPL-3.0-or-later |
| [PS5 Download Manager](https://github.com/jpemendonca/PS5-Download-Manager) 2.1.1, which ProsperoDrop is a modified fork of | jpemendonca | GPL-3.0-or-later |
| [PatchDL](https://github.com/knutwurst/ps5-patchdl), which game updates build on | Copyright © 2026 Knutwurst | GPL-3.0-or-later, with additional terms |
| [PS5 React](https://github.com/half144/ps5-react), which the full-screen app is written with | half144 and PS5 React contributors | GPL-3.0-or-later, with additional terms |
| [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk) | John Törnblom and contributors | GPL-3.0-or-later |
| [PS5 homebrew catalog](https://github.com/darkxex/ps5-homebrew-catalog), which Homebrew shows. It is read from prosperostore.net, and is not part of Relay | darkxex and contributors | GPL-3.0 |

PatchDL · Copyright © 2026 Knutwurst https://github.com/knutwurst/ps5-patchdl

PS5 React — created by half144 and PS5 React contributors. https://github.com/half144/ps5-react

[Relay PS5's own list](../relay-ps5/docs/THIRD_PARTY.md) has the libraries linked into it, with versions: libarchive, mbedTLS, zlib, XZ Utils, zstd, libtorrent, Boost and OpenSSL. The full-screen app carries its licences in its `notices` folder.

## Relay on the computer

| Part | By | Licence |
|---|---|---|
| [PS5Upload](https://github.com/phantomptr/ps5upload), the engine that talks to the console, unchanged, at commit `e546d8d4a7c5c57507aaa03bb5d3b6cda81691fe` | phantomptr and contributors | GPL-3.0, with parts under AGPL-3.0 and others; the texts are next to the engine |
| [7-Zip](https://www.7-zip.org) 26.06, unchanged, run as a separate program | Igor Pavlov | LGPL-2.1-or-later, BSD 3-clause, and the unRAR restriction |
| [Electron](https://www.electronjs.org) | OpenJS Foundation and contributors | MIT; Chromium's list comes with the app |
| [Ghostery's ad blocker](https://github.com/ghostery/adblocker) | Ghostery | MPL-2.0 |
| [electron-updater](https://www.electron.build) | Electron userland | MIT |

## Type

[Archivo Black](https://github.com/Omnibus-Type/ArchivoBlack) by the Archivo Black Project Authors and [JetBrains Mono](https://github.com/JetBrains/JetBrainsMono) by the JetBrains Mono Project Authors, both under the SIL Open Font License 1.1.

## Source code

Every release says which commit it was built from. This repository has Relay's own source and the scripts that fetch the rest at fixed versions, checked against fixed checksums. [Building Relay](BUILDING.md) explains how to make the same files. Each release also carries the source of the PS5Upload engine and of 7-Zip as it was used.

Names of products and companies belong to their owners. None of these projects endorse Relay.
