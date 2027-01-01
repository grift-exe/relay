# Relay PS5 payload fork

This tree is a Relay-maintained fork of ProsperoDrop PS5 v2.2.7 at commit
`ea1ac1175a0d0fa20dd26cb6576e80a52746f8b6`.

It is Relay's own PS5-side transfer and install payload, with its own page, art, tile,
stream engine and data folder, and without the upstream updater.
It preserves the upstream GPL-3.0-or-later license and attribution. Changes made
in this tree belong to the Relay fork and are maintained here; running Relay will
not require installing the upstream ProsperoDrop application.

Initial Relay work targets the TorBox direct-link handoff and early CDN failover
path. The upstream source tree and history can be compared at:
https://github.com/G8Faelz/ProsperoDrop/tree/ea1ac1175a0d0fa20dd26cb6576e80a52746f8b6

The build uses PS5 payload SDK v0.50 with `crt1.o` built from SDK commit `dfcd88c5`
(`tools/get-sdk.sh`), because v0.50 itself has no kernel offsets for firmware above 14.22.
