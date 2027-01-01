# Relay engine development

Relay can run an upstream PS5Upload engine as an app-owned sidecar. The existing
installation without a bundled engine still connects to the external engine on
127.0.0.1:19113. The bundled engine uses TCP port 19114 by default and a separate Relay
data directory. Its listener also serves package streams to the console, so it
binds to the network. Upstream gates the control API to loopback by default.
Use a trusted network and do not forward the port to the internet.

## Build locally

Install Git, Rust via rustup, the native compiler and the platform dependencies
required by upstream. The pinned upstream toolchain is selected automatically.
Run `npm run engine:build` to fetch and build the pinned source for this OS and
architecture. Set `RELAY_ENGINE_SOURCE` to use an existing clean checkout at
the pinned revision. `node tools/build-engine.cjs --debug` builds a development
binary for local testing. Run `npm start` to use the staged binary. Remove or
rename `engine-bin` to return to the external engine. Set
`RELAY_ENGINE_EXTERNAL=1` to force external mode for development or testing.

`npm run dist:engine` packages the staged release engine for the current
platform. Build separately on each target OS and architecture. The ordinary
`npm run dist` remains unchanged and does not bundle the engine.

## Source and licensing

The build pins https://github.com/phantomptr/ps5upload at
`e546d8d4a7c5c57507aaa03bb5d3b6cda81691fe`, including its pinned submodules.
The staged resources include upstream's license and notices. Upstream includes
GPLv3 and other licensed components, including AGPLv3 code and third-party
notices. Review upstream's LICENSE and LICENSES before distribution. A binary
release must also provide the corresponding complete source, including any
modifications and required build material, under the applicable terms. The
packaging command alone does not create a compliant source distribution.

This first integration uses the upstream engine unchanged. For a managed engine, enter the console IP in Connections and select Pair
console. Enter the code shown on the console. Each engine has its own AVA1
identity, so an existing PS5Upload pairing does not automatically carry over.
The console must allow a new pairing. Console payload
availability still depends on the console setup. No payload is installed by
starting Relay.

The managed listener uses port 19114 across restarts. Set RELAY_ENGINE_PORT
before starting Relay to choose another port. If the port is occupied, Relay
reports the conflict instead of silently changing ports. Console streaming
requires the console to reach the PC on this port. Restrict any firewall rule
to the console's IP and the PC's LAN address. VPN LAN restrictions can also
block this connection.

## Streaming diagnostics

Relay prepares a URL in `desktop/stream-check.js`. PS5Upload probes the package and,
for PC streams, fetches ranges itself. For a direct handoff, the console
needs its own route to the CDN. Keep the failure stages separate.

| Evidence | Interpretation |
| --- | --- |
| TorBox link request fails | Check TorBox availability and the selected web download and file IDs. |
| PS5Upload probe returns 502 | The engine wraps network and parsing errors in 502. Its reader can report an unreadable header when a range fetch failed. |
| Connection reset before TLS completes | No HTTP response arrived. The same signed link can fail repeatedly. Retry with another TorBox-issued link for the same file. |
| Package server returns 404 | The tested URL did not serve that range. Relay discards the candidate before queueing. |
| Local install status returns 404 | That engine no longer recognizes the job. Check engine mode and queue history. This says nothing about the CDN response. |
| `stream_unreachable` | The console could not reach the PC listener. Check the port and LAN route. |
| `header_only` | An early idle signal based on byte counters. Check available space, other tasks and upstream reads. |
| `destructive_guard` | PS5Upload blocked a reinstall that could remove an existing game. Relay never overrides this guard. |

The [single-file](https://api-docs.torbox.app/operations/request_web_download_link)
and [batch](https://api-docs.torbox.app/operations/request_web_download_links_get)
requests can return the same host or different hosts. Relay never edits a
signed URL to force a host. Keep tokens, URLs and raw queue files out of reports.

The pinned engine starts with eight workers and can increase to 32. To stay
within [TorBox's connection guidance](https://support.torbox.app/en/articles/15315517-why-are-my-download-links-not-working),
Relay pins four workers per remote source for the managed child. It requests
4 MiB chunks in 16 MiB windows, reads up to six windows ahead (96 MiB) and disables
connection rotation. The cache holds 16 windows (256 MiB per remote source)
so two readers can keep separate positions with two spare windows. This can reduce peak speed on unrestricted servers. The settings
apply to all remote packages in that process. External engines retain their
own settings.

### Reproduce without a console

Run `node tests/stream-engine-test.js` after staging the pinned release binary,
or supply its path as the first argument. The test starts two isolated engines
in sequence on loopback with empty profiles. It probes a synthetic 64 MiB
package from a local server that drops requests after more than four overlap.
Upstream defaults trigger a 502. The managed settings return 200 with the
expected content ID, size and a fingerprint. This exercises the real engine
reader without queueing an install. The fixture's threshold models a burst
failure and does not establish what caused a particular remote reset.
