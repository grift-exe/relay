# Homebrew → Recomps

Phase 1 research only, 2026-12-29. Start with Wave Race 64, then reuse the same workflow for Rush 2. See [compatibility notes](../desktop/RECOMP-COMPATIBILITY.md) and [disabled recipe drafts](../desktop/recomps.json). No runtime integration yet.

## Where work belongs

Use developer-built PS5 releases. Relay verifies and stages files. The PS5 imports the ROM, compiles shaders where needed and runs the game. No cloud builds or new companion service required. None of the seven reviewed projects requires end users to compile its executable for the documented release path.

The [Wave Race build guide](https://github.com/Marice/wave-race-64-ps5#readme) uses Linux or WSL, Docker and a cross-toolchain. The [PS5 SDK](https://github.com/ps5-payload-dev/sdk) documents host tools. I found no supported way to run this build directly under PS5 homebrew. CPU speed cannot resolve missing build tools. Treat source-only projects as unsupported until a reproducible build and compatible PS5 target exist. Keep source builds separate from installation.

[RecompStore](https://github.com/elripalda/RecompStore) already handles installs and per-game setup. Its [build script](https://github.com/elripalda/RecompStore/blob/main/app/tools/build-store.sh) packages separate helpers for installation, copying and launch. The [copier](https://github.com/elripalda/RecompStore/blob/main/app/payload/copier/copier.cpp) receives jobs from the store via files and runs separately on the console. This demonstrates console-side file processing. The internal job format is not a documented Relay API. Use upstream game instructions directly, without vendoring store code or requiring another service.

## Phase 2 order of work

1. Confirm the Wave Race ZIP and checksum from the developer release. Inspect actual layout, metadata, license and version. Pin the reviewed SHA-256 before enabling the recipe. Recheck changes manually. A checksum hosted beside an archive detects corruption but cannot independently establish publisher identity.
2. Build a local matcher with synthetic tests first. Scan only selected folders or a chosen file. Detect N64 byte order by header, normalize a copy to big-endian and compare the developer SHA-1 for revision identification only. Reject malformed, truncated and wrong-region inputs. Keep the original untouched. Future mounted storage or authorized URL providers should return candidates through the same matcher. No external ROM index evaluated or required.
3. Reuse desktop/homebrew.js discovery and the existing queue. In desktop/index.js automatic extraction can start as soon as a download finishes. Gate recipe jobs before extraction until verified. Extract into isolated staging with size limits, rejecting traversal, symlinks and extra titles. Check sce_sys/param.json title ID and eboot.bin. Place input.z64 next to eboot.bin. Allow only declarative steps.
4. Use desktop/files.js payload() on the exact title folder. Verify upload_dir and exact destination. Default /data maps to /data/homebrew. Honor custom destinations by checking with the user if incompatible. Do not silently redirect. Reuse Connections, ENGINE.md pairing, desktop/index.js queue and followUploads, plus desktop/library.js inventory. Existing package-only space checks and best-effort stat are insufficient. Check free space and require confirmed absence before upload. Stop on an existing folder, unknown state or conflicting title ID. Never delete saves or replace an existing installation.
5. Test offline with a mock engine before any console write. Check all three byte orders, wrong revision, bad digest, incorrect title ID, existing folder, offline console, disk full and interrupted transfer. A partial folder must be flagged for recovery. Verify staged files survive restart and cleanup never touches the source library.
6. With an authorized test console and matching game, confirm homebrew prerequisites and ShadowMountPlus, upload once using Relay's confirmation and check live registration. Start manually from the home screen and verify import, gameplay and saves after a restart. Record firmware and release in the matrix. Keep transferred, registered and playable distinct. Do not promise automated launch until supported and tested.

## Scope

First milestone ends with one verified clean install. Updates, repair, uninstall, remote providers, multi-title packages and desktop conversion remain deferred. Before updates, identify every writable path and test backups and recovery. Both pilot titles keep user data inside the installation folder.
