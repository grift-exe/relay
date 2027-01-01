# Relay in detail

How each part of the desktop app behaves, with the version it came in. For setup, read the [guide](GUIDE.md).

Use Node 22, then run `npm ci`, `npm start` or `npm run dist`. The manual GitHub Actions workflow builds on each desktop OS.

Paste one direct URL per line in Downloads. Each batch gets a new folder. Include every archive volume together, with matching file names in the URLs. Once all volumes finish, choose Extract on the first part. The button then changes to Send to PS5. Linux x64, Windows x64 and both Mac builds bundle 7-Zip 26.06. Relay tries the source's usual password itself and only asks when that fails. Passwords are passed through standard input and are never saved in the queue.

Relay normalizes GitHub blob URLs, Dropbox file shares and Google Drive file links. If the host requires a sign-in or browser interaction, use Browser or submit the link to TorBox. Connections checks the local PS5Upload engine on port 19113. Enter a console IP, a destination folder and optionally a TorBox key. Saving a key checks it against the TorBox web download list.

When TorBox is disconnected and a direct download returns a web page, Relay opens the mirror in an overlay. **Browser** on the queue item reopens it. The isolated browser blocks pop-up windows and uses Ghostery’s ad, tracker and annoyance filters. Relay caches the filters locally and shows **Basic ad blocking on** when it has no cached filters and cannot fetch the full lists. Once Relay starts the file transfer, choose **Minimize** or press **Esc** to return to the queue while it downloads. **Show browser** restores the overlay. Relay attaches a download with the expected filename to the queue item. **Open in system browser** uses your usual browser profile. If you already have a direct URL for the same file, choose **Use direct link** to start the download from zero.

When the browser catches a single `.pkg` and Relay PS5 is running, Relay checks whether the host lets the PS5 download it in pieces. If it does, Relay offers **Install on PS5**: the PS5 downloads it straight from the host and nothing is saved on the PC. The PS5 receives the final link with that site's cookie, the page address and the browser name, and sends the cookie only to that site. Hosts that allow one connection, archives and everything else download to this PC as before. These links expire, so if a paused install cannot continue, **Retry** opens the download page again and the install starts over.

Relay automatically extracts complete archives, including ZIPs saved through the browser. The browser shows extraction progress or offers **Extract** when the archive needs attention. A file is offered for PS5 transfer after extraction succeeds.

For extracted folders containing multiple packages, **Choose package to install** lists the package files with their archive paths and sizes. Relay sends only the selected package to the installer. Once PS5Upload reports success, Relay checks for that title in the console’s installed library. **Copy folder** transfers the extracted files as a group.

IGDB is an optional metadata-only source for collection artwork, descriptions and platform labels. Create a confidential application in the Twitch Developer Console, enter its Client ID and Client Secret under Connections, then choose Sources → Sync collections. Titles without artwork are searched one at a time to stay within IGDB’s limit of four requests per second, so a first sync can take about 40 seconds. Matches are saved as they arrive, and an interrupted sync picks up where it stopped. Credentials use OS encryption when available. IGDB records add no download links; their detail pages link to PlayStation Store search. Relay credits IGDB.com in Connections.

Closing Relay interrupts transfers. Reopen Downloads and choose Resume. Servers that ignore range requests restart from zero. The local queue.json in Electron user data contains full download URLs, which can include access tokens. Keep it private. Save key verifies the TorBox key and stores it using OS encryption when available. Otherwise the connection lasts for this session. Disconnect TorBox removes the saved key.

Run `npm test` for unit tests. On Linux, test process recovery with the following commands from the project directory.

```sh
export RELAY_TEST=$(mktemp -d)
xvfb-run -a node_modules/.bin/electron tests/restart-test.js
xvfb-run -a node_modules/.bin/electron tests/restart-test.js
```

The recovery test blocks external catalog traffic by design.

## Downloads in 1.0.6

Use Pause all to stop queued and active transfers, or Resume all to restart paused items. Closing the window during downloads offers to minimize Relay and keep downloading. Quitting stops network transfers. The Downloads screen shows current speed, estimated time when size is known, completed files and tracked PS5Upload queue status.

Archives extract on their own once every file of a download completes, one archive at a time. Originals stay in Downloads. The Extract button appears only if that did not work. Encrypted archives use the source's usual password. A failed extraction removes its partial folder.

Recommended single-file direct downloads can retry another host if the catalog source, release label and filename match. With TorBox disconnected, Relay checks these links before a fresh download. A mirror that returns a valid byte range comes first, followed by a direct file response and then unverified links. Browser pages come last. Each different mirror starts at byte zero. This does not verify file contents. TorBox and multipart sets keep their original hosts.

Files on PC indicates at least one file downloaded directly from a game page remains on disk. It does not certify a complete game or console installation. Older downloads and arbitrary pasted links have no title association.

## Library in 1.0.8

Opening Library refreshes PS5Upload over the local engine on port 19113. Relay uses your configured console address, then the engine default, then a single saved console. Choose a console in Connections if there are several. Refresh console repeats the read. Library does not wake a console or install a helper.

All combines saved entries, files associated with catalog entries and console titles. The PS5 tab uses exact title IDs. Titles missing from enabled catalogs appear under Outside the catalog. When the console helper is unavailable, Relay uses PS5Upload’s last known inventory for that host and marks those entries as cached. Storage requires a live volume read.

Opening a matching live game page checks the installed version from appinfo. Relay flags a higher numbered catalog update only when a listing includes an explicit update or patch version. This is a catalog comparison, not a compatibility guarantee or a check against Sony’s servers.

Run the isolated library UI test on Linux with `xvfb-run -a node_modules/.bin/electron tests/library-test.js`. Set RELAY_READ_LOCAL=1 to include a read-only local engine check before the simulated checks.

## Desktop release 1.0.9

The tray shows active, paused and failed transfers. Use Run in background in Downloads to hide the window. Reopening Relay from the launcher restores it. Closing an idle window quits the app.

For a Linux user installation run `tools/install-linux.sh` with an optional absolute path to the executable AppImage. This installs a versioned extracted copy in the user data directory and registers relay-games.desktop. The launcher uses the extracted executable directly so FUSE is unnecessary. Earlier installation directories are retained.

The platform workflow builds NSIS on Windows and DMG on macOS. The unsigned Linux cross-build of NSIS uses `node tools/build-windows.cjs` after building the win-unpacked directory. It depends on the pinned electron-builder internals. Test installers on their target systems before distribution.

No update provider is configured in local builds. For release builds configure electron-builder publish with a generic HTTPS provider under your control, sign the platform artifacts, and include the Mac zip target alongside DMG. Deploy the matching update metadata and artifacts to the configured feed. Packaged apps with that feed check at launch, ask before downloading and install on normal quit. Extracted Linux installs require a manual refresh via tools/install-linux.sh. Do not publish the project or any build artifacts without authorization.

## Deck · 1.1.0

Choose Deck and pick a saved console from PS5Upload, add a console by IPv4 address, or select Local services. Deck's console selection is independent of the transfer destination in Connections. Use Add dashboard to save a name, icon and a port such as 8080, a path such as 8080/app, or a complete HTTP or HTTPS URL. Use the three dots to edit, open externally or remove a shortcut. Drag cards to reorder them.

Deck includes the local PS5Upload web page and, for console profiles, a websrv shortcut. When available, the websrv directory at port 8080 under /mdns supplies additional HTTP services advertising the selected console's address. Refresh checks the directory again. Health labels reflect responses to an unauthenticated HEAD request to the service root every 30 seconds while Deck is visible. They don't verify the dashboard path, your login or the service's features.

Inside a dashboard, move the pointer to the top edge to show the toolbar. Use Fullscreen or F11 for display fullscreen and Escape to return. Each origin gets a separate persistent browser session, with no Relay bridge. New windows, cross-origin page navigation and browser permission requests are blocked. Use Browser for external sign-in flows. Only use trusted services. Saved URLs are stored as plain text, so keep tokens and passwords out of them.

Run `xvfb-run -a node_modules/.bin/electron tests/deck-test.js` to test the embedded viewer with a temporary profile and a local fixture.

## Deck icons · 1.2.0

Open Deck and select Add dashboard or the three dots on a tile. Search by name or keyword, or browse Original, PS5, Utilities and Entertainment. The preview updates as you edit the name, address, icon and color. Save dashboard stores the choice with that console profile. Older tiles keep their orange accent. New tiles default to Mono. Hover motion respects the system reduced-motion preference.

To check both window sizes on Wayland, use `xvfb-run -a -s '-screen 0 1600x1100x24' node_modules/.bin/electron --ozone-platform=x11 --force-device-scale-factor=1 tests/deck-test.js`.

## Discover · 1.3.0

The five hero slots rotate daily at UTC midnight. Mix advances the rotation locally. With sufficient qualifying titles, the lineup includes two recent releases, an editorial choice, a player favorite and a lower-profile game. A release must have art and a cover, a past or current release date, a score of at least 4.2 out of 5 and at least 150 votes. A catalog with no vote data can still show handpicked features. Scores are weighted toward 4.0 with a prior of 400 ratings. The recent shelf uses 120 days from release. Recently added tracks catalog dates. Neither is a live popularity chart.

Collections appear when at least two matching games are available. Use the arrows to browse sets of three. Select Browse all for genre, year and sorting options. No new third-party API is required.

## Sending to PS5 · 1.3.15

A finished archive offers Extract only. Once extracted, the button becomes Send to PS5 and sends the extracted game, never the archive. Files that aren't archives go straight to Send to PS5. Relay finds the game folder by its sce_sys parameters, or a single game image or package, and otherwise sends the whole extracted folder.

With the default /data destination, game folders and images go to /data/homebrew, where ShadowMount+ looks. Game folders are named by title ID. Any other destination set in Connections is used as given.

Downloads shows PS5Upload's progress, speed and time left. The × clears an entry and keeps its files. Delete from PC permanently removes the download, all volumes of its archive and the extracted folder after a confirmation. Neither is offered while a transfer is active.

## TorBox progress · 1.3.16

Sending a link opens TorBox with that link at the top and a moving bar while TorBox checks it. The row then follows TorBox's own state, percentage, speed and time left, refreshed every five seconds while something is active and the tab is open. Finished items offer Download to PC. A refused link stays listed with TorBox's reason and Try again.

## Transfers bar, passwords and Homebrew · 1.4.0

A bar along the bottom of every page shows what is downloading, extracting or on its way to the PS5 or TorBox, with percentage and speed. Items waiting for one click show that button. It hides on the page that already lists the item.

Extract tries no password, then those in the source's listing, then the two the built-in sources use. It asks only when all fail and never saves what is typed. Extraction shows 7-Zip's real percentage and unpacked size, and stops early if the disk is too small.

Homebrew lists projects from desktop/homebrew.js, chosen by hand because a plain GitHub search also returns fake and copied projects. Being listed is not a security review. Star counts come from GitHub without an account and are cached for six hours. Get it shows the newest stable release's files. ELF files offer Run on PS5, which sends them to the console's loader through PS5Upload after a confirmation.

## Smaller versions first · 1.5.0

The recommendation prefers a format the live PS5 capability check supports, then FPKG, compressed versions (zstd, LZ4, FFPFSC), and the full-size release, which stays one click away as Full-size version. Sizes are shown only when the listing gives one for that format. FPKG stays outside Relay’s conservative firmware 14.42 range unless live kstuff is detected. Many compact listings state no firmware, and Relay says so.

When the PS5Upload engine supports process listing, Relay reads active payload names without starting, stopping or changing anything on the console. It recognizes kstuff and ShadowMount+; an active AMPR Emu process can confirm compressed-game support. Relay compares known title IDs and package formats, moves known compatible choices ahead of unknown ones, and blocks one-click install for a mismatch or a missing required payload. If the process list or package identity is incomplete, Relay labels compatibility unconfirmed and leaves the install decision to you. A running payload alone does not guarantee a particular game will work.

A finished .pkg shows Install on PS5. PS5Upload streams it from this PC and Relay follows the install. A download holding several packages is copied instead, to be installed from PS5Upload.

## Install straight from TorBox · 1.6.0

A finished .pkg in the TorBox tab has Install on PS5. PS5Upload first reads the package from its link, and Relay asks before anything starts. PS5Upload then downloads it on this PC and passes it to the console without saving it, so the PC, PS5Upload and the PS5 must stay awake. Relay asks TorBox for a new link at each attempt and never saves or shows the link. Archives still use Download to PC, and so do packages split into numbered pieces.

## Automatic extraction · 1.7.0

The extract checkbox is gone. Every finished archive extracts by itself, wherever the download came from. The archive and the extracted copy both stay until Delete from PC. Set several parts downloading together, or let the later ones finish: Relay tries again as each part arrives.

## Smart downloads · 1.8.0

Get game builds a list of up to 12 suitable links and asks TorBox which it already holds. Those go first, because they start at once and never touch the file host. If a link is dead, fails, turns out to be a web page, or shows no progress for ten minutes, Relay moves to the next. It never swaps a smaller version for a full-size one; that stays a button. A busy TorBox account or a lost connection makes it wait instead of using up links.

A finished package waits for Install on PS5. Anything else downloads to this PC and extracts by itself. PC downloads continue from where they stopped after a drop, a silent connection, an expired TorBox link, or restarting Relay. Items you paused stay paused.

TorBox talks to the file hosts. Relay does not open or solve captchas; a link that needs one is skipped. desktop/grab.js holds the link logic, tests/resilience-test.js the connection tests.

1.8.1: Listing labels are often wrong, so Relay reads the real file name and size of everything TorBox holds and ranks by that. Near-empty files, stray volumes and tiny patches are dropped, separate copies labelled as parts are kept apart, and a plain .pkg beats one inside an archive. Links TorBox does not hold are checked once it has them, before anything downloads to this PC.

1.8.2 ignores repeat clicks on a download. 1.8.3: when a game has no package that streams, its page checks other PS5 releases with exactly the same title and offers Stream to PS5 if one of them has a plain .pkg on TorBox.

## Ready to install · 1.9.0

Discover opens with games whose own PS5 package TorBox already holds, checked by real file name and size against your firmware. See all adds top picks, new releases and quick installs under 10 GB. Install checks the links again, asks TorBox for the package, then opens the install confirmation by itself. Relay checks the whole list at launch if the last check is over six hours old, or with Check again. DLC, updates, PS4 titles and games already on the console have no Install button.

## Streamed install confirmation · 1.10.0

When Relay knows both title IDs, it compares the selected release with the package PS5Upload inspected. If they differ, the confirmation shows both IDs and defaults to Cancel. Choose Install anyway only if you want the other release. Saves and DLC may be specific to the release. If either ID is unavailable, Relay shows the standard confirmation.

## Console and storage checks · 1.10.0

Before confirming a single package install from TorBox or this PC, Relay asks PS5Upload for the selected console’s status and writable drives. The dialog shows free space on each reported drive. Compare the package size with the drive your PS5 will use. Relay cannot identify the install drive or predict extra space needed during installation.

If the console cannot be verified or every reported drive has less free space than the package size, Cancel is selected by default. Install anyway remains available. A missing storage reading is shown as unavailable. Relay does not wake the console or change its install location.

## Download options · 1.10.0

Expand All download options to search by release, host or source. Use the source selector to narrow the list. Select the part count to inspect individual links. Direct all queues the listed parts together on your PC. TorBox all submits each link in numerical order and shows individual results in TorBox. Relay hides bulk actions when it detects gaps or duplicates in a set. It cannot detect an unlisted final part.

## Transfer recovery · 1.10.0

If PS5Upload stops responding, Relay keeps checking automatically and shows the last known progress. Clear and Delete from PC stay unavailable while Relay tracks the transfer. A missing entry must be absent from three successful queue checks before Relay offers a retry. Check the console first because a missing entry does not prove the transfer failed.

Retry install and Retry send open the usual confirmation. A streamed retry requests a fresh TorBox link. Relay does not automatically resubmit a console transfer. PC downloads show the next retry countdown in Downloads and a retry status in the transfers bar.

## Library releases and PC storage · 1.10.0

Library keeps separate title IDs visible. Multiple releases groups library entries with matching titles and different IDs. Search for one ID to see the whole group. These are possible matches, not verified duplicates. Cached console entries are marked.

PC storage measures files still tracked by Relay, largest first. It includes partial downloads, archive volumes and extracted files, and excludes cloud-only installs. Totals are file sizes at scan time, not a measurement of allocated disk blocks. Use Rescan after transfers or external file changes. Multiple downloads under one game key may include patches or other distinct content.

Reveal opens a local file location. Delete from PC uses the same confirmation as Downloads and applies to the entire listed set, including extracted files. Active sets are protected. Nothing is deleted automatically.

## Relay identity · 1.10.0

Five runners cast shadows that spell Relay on the startup screen. The application uses desktop/relay-shadows.png.

## Runner artwork · 1.10.1

The five runners and their shadows appear in the Library and Ready to install headers. Downloads and TorBox show a quieter version when their lists are empty. Run tests/art-test.js on a virtual display to check both window sizes.

## One runner everywhere

The single runner is the first of the five in the startup picture, cut out of desktop/relay-runners-hero.png. The desktop header, app icon, tray and missing-cover tiles share desktop/relay.png, the Windows icon is build/icon.ico, and the PS5 app and Relay PS5's own page use mark.png. The transparent master is docs/branding/single-runner.png.

## PC storage filters · 1.11.0

In Library → PC storage, select Live PS5 match, Extracted or Multiple downloads. Search narrows each count and the subtotal includes each visible download set in full. Extracted includes the original archives. Multiple downloads means that sets share a catalog key and may have different contents.

Live PS5 match compares the download’s catalog key with title IDs reported by the last live console scan. It excludes cached entries and requires every tracked part to be complete, present, idle and assigned the same key at scan time. Refresh console updates the title list. Rescan updates local file sizes and status. Matching IDs do not verify contents, versions or DLC. Delete from PC still requires individual confirmation.

## Game pages and Discover · 1.12.0

About shows a game synopsis when one is supplied separately by the catalog. Otherwise Relay checks saved summaries, then looks up the title on IGDB if connected. Opening a game can send the game title to IGDB. Matches use PlayStation titles and accept spelling, numeral and edition differences. Summaries may describe the base game. Up to 250 successful lookups are cached locally. A failed lookup offers a retry. A missing summary offers a PlayStation Store search.

Dump details preserves the original listing text below About. Identical notes share source credits. Open additional listings to compare their details.

Discover keeps the last 24 opened game keys locally and shows up to six distinct recently viewed titles. Clear history removes those keys. For you ranks other games by shared genres, weighting library titles twice as heavily as recently viewed games and using catalog ratings to break ties. Jump to opens a collection directly.

## Nested dump details · 1.12.1

Dump details starts collapsed. Expand a variant to see its notes and copy a listed password. Listings without variant headings are grouped by source. Relay converts catalog HTML to plain text for About and Dump details, retaining paragraph breaks and list items.

## Automatic dashboard detection · 1.13.0

Choose the console in Deck. Relay checks the Payload Manager and ViceTuner web page titles on the selected PS5 and lists matching dashboards under Detected on PS5. Open a card directly or choose Pin to keep it with your saved dashboards. Unpinned cards disappear when the service stops responding. An existing shortcut to the same origin takes precedence.

Deck also lists HTTP and HTTPS services advertised for that console by websrv. Advertised cards have not had their identity verified. These checks run when opening Deck, on Refresh, and every 30 seconds while viewing the dashboard list. They do not launch payloads or enumerate console processes.

## Deck tool browser · 1.14.0

Select Browse tools in Deck to search 12 projects selected from the Homebrew catalog. Category filters and project information work offline. Add dashboard saves a web shortcut for the selected console. Pin to Deck saves a shortcut to a project's release files for that profile. Unpin removes the shortcut. Neither action installs or starts a service.

Releases checks GitHub for downloadable files. Confirm firmware support with the linked project before using a file. Inclusion is not a security or compatibility review. Downloads and console transfers still use the normal Downloads workflow and the destination in Connections.

## PS5-only GitHub release files · 1.14.1

Deck tool release lists omit Windows, macOS, Linux desktop and Android builds. PS5 payloads and archives remain available. Downloads still go through the normal Relay queue.

## More Deck tools · 1.14.2

Browse tools now includes 18 curated projects. New entries cover ELF payload loading, FTP access, ShadowMount+, offline account activation, PS5 cleanup and fan monitoring. The list stays curated from the Homebrew catalog; category filters and project details remain available offline. Release downloads still pass through the normal Relay queue and the PS5-only asset filter.

## More media apps · 1.14.3

The Homebrew catalog’s Media & apps group now includes Nuvio PS5, Stremio PS5, Ghost Play and ProsperoPlayer, alongside EVO Player and the existing media and streaming projects. These are community PS5 homebrew projects. Check each project’s release notes and firmware requirements before installing. Their downloadable release files use the normal Relay queue.

## Using Relay without TorBox

TorBox is optional. Direct HTTP and HTTPS links can be downloaded to this PC, and Relay’s catalog, library, Homebrew, local storage and PS5 connection features remain available. The Ready to install shelf and sending links to TorBox require a TorBox API key. Hosts that require a browser sign-in or interaction can be opened in Browser or sent through TorBox.

## Setting up Relay PS5

Open **Connections → Relay PS5 → Set up** with your PS5 on and jailbroken.

- **Start on PS5** runs it now and adds a Relay tile to the home screen.
- **Always start with my PS5** stores it in Payload Manager and adds it to the end of the startup list. The rest of the list is left as it is, and **Turn off** removes only Relay's entry. When a newer Relay includes a newer copy, the button becomes **Update**.
- The **Relay** tile opens Relay PS5. When it is not running, the tile starts it from the copy in Payload Manager. This needs a payload loader that accepts links on port 9021, such as a current elfldr.
- With another autoloader, use **Save the file** and put `Relay-PS5.elf` last in that list.

After a full restart the PS5 has to be jailbroken again before anything in the list can start.

## Choosing how to install

The install window offers three ways, with the best one already picked:

- **Straight to PS5** is the default when Relay PS5 is running. The console downloads the package itself and nothing is saved on the PC. Without Relay PS5 it goes through PS5Upload instead, which starts over if interrupted, so Relay picks it only when the PC is short on space.
- **Through this PC** downloads here, then installs, and resumes if interrupted. It is the default when Relay PS5 is not running, and for archives, which have to be unpacked first.
- **Save to this PC** only downloads.

Streaming through the PC is no longer offered for new installs. Transfers already using it keep their retry and switch options.

### Installing several games

Relay PS5 installs one game at a time. While it is busy, **Straight to PS5** becomes **Add to queue**, and the game waits in **Transfers** under **Install queue**. You can move games up or down, or remove them.

- Keep Relay open until the last game has started. The one already installing carries on without it. If you close Relay, the queue continues when you open it again.
- Relay checks each package and your PS5's free space again before starting it.
- If a game cannot start, Relay tries it again later and lets the others go first. After a few tries it asks you what to do.
- If the PS5 restarts, start Relay PS5 again and the queue continues.

## TorBox package checks

Relay checks the package up to three times before asking how to proceed. It starts with a regular TorBox link, then requests a link with the filename and finally a one-file batch link. These can reach different servers for the same file. TorBox may still return the same server. If that server keeps failing, try another [TorBox CDN region](https://support.torbox.app/en/articles/10199645-torbox-cdn-hyperdrive) or try again later. Relay leaves your account settings alone.

Relay reads up to 64 KiB each at the beginning, middle and end, checking the returned positions, total size and actual byte counts. **Straight to PS5** uses the link that passed. After a long confirmation delay, Relay checks the package again. If PS5Upload cannot identify the package, **Retry PC stream** repeats preparation. **Stream direct anyway** still checks byte ranges and package magic, but cannot verify the release. A successful check on the PC cannot guarantee that the PS5 can reach the server.

Relay retries preparation only. It asks before submitting an install and never automatically resubmits it. See [engine diagnostics](ENGINE.md#streaming-diagnostics) for the managed engine's connection limits and an isolated reproduction test.

## Stalled PC streams

After 90 seconds without new bytes, or earlier if PS5Upload reports that an initial read went quiet, Downloads and the bottom bar offer **Switch to direct**. The PS5 could be waiting on another download, out of space or waiting for the package server. Waiting keeps the stream alive. New progress clears the warning. Queued, paused and verifying jobs do not count toward the timer.

Relay checks the replacement link and checks progress again before stopping the PC stream. If the link fails or progress resumes, Relay leaves the stream running. Check PS5 Downloads and clear only the unfinished task for that game before confirming the direct restart. The PS5 fetches the package from the beginning. Relay leaves installed games, saves and the TorBox copy alone.

If a PC stream is marked stalled, **Retry PC stream** asks you to clear that unfinished PS5 task, requests a fresh TorBox link, and prefers a different CDN host from the stalled attempt. Relay checks the package identity and size against the original before submitting a new PC stream from byte zero. If TorBox only returns the same host or a different package, Relay submits nothing and explains why.

## Live PS5 transfers · 1.14.13

Downloads separates active PS5 transfers from history and labels each TorBox route. A PC stream shows the time since data last moved after 15 seconds of inactivity. Speed and time remaining use recent measurements and disappear when progress stops. If progress resumes while the stop prompt is open, Relay keeps the stream running.

For direct installs, a link handoff starts console monitoring. Relay shows a percentage when the PS5 reports both counters. If the task disappears, the last reading is labeled and the estimate clears. A detected title or completed download alone does not confirm installation. The bottom bar follows active console tasks beyond two minutes. Relay can continue following a visible task beyond two hours.

Run `npm test` for deterministic transfer tests. With Electron available, run `node_modules/.bin/electron tests/stream-test.js` for a timed stall and recovery check. It uses temporary app data and simulated responses, takes about two minutes and needs no console or TorBox account.

## TorBox referrals

Set `torboxReferralUrl` in `desktop/project-config.json` to the public referral URL
copied from the project owner's TorBox subscription page before packaging.
The Connections dialog displays an optional referral link when configured.
Relay opens it in the browser only when clicked. The URL is public in builds
and source, so never put an API key there.

## Desktop tools · 1.15.0

Transfer Doctor explains common failures and produces a copyable report with
no raw URLs, file paths or error messages. It performs no console actions.
Move waiting PC downloads up or down in Downloads. PS5Upload transfers retain
the engine's order. Library → PC storage can filter incomplete and unmatched
sets. A missing live match does not establish that a game is absent.

Connections stores named console profiles on this device. Desktop notifications
can be enabled or disabled there. A stalled stream can notify once when the
stall is detected.
