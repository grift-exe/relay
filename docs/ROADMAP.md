# Relay roadmap

What may come next. Nothing here is promised.

## Next

- Hear how Relay does on other firmware, and on Windows and Mac.
- Start a game from Relay on the PS5.
- A wishlist that says when a game is listed.

## On hold

Recomps is off the active roadmap, including the Wave Race 64 pilot. There is no planned release for the feature.

## Desktop ideas after release

### Delivered in 1.15.0

- Transfer Doctor with redacted reports.
- Reordering of waiting PC downloads.
- Library storage filters for incomplete and unmatched sets.
- Named console profiles and notification preferences.

### Further priorities

- **Transfer history and diagnostics** — Record route, timing, stalls and outcomes. Offer a user-triggered, redacted diagnostic export that removes API keys and signed URLs.
- **Install readiness** — Show console connectivity, free space, package identity and firmware information before queueing. Mark unknown information explicitly.
- **Queue controls** — Show the order of pending installs, allow reordering before start, and offer safe cancellation with clear console cleanup guidance.
- **Completion notifications** — Notify when the console confirms installation or when attention is needed. Distinguish a link handoff from a verified install.

### Later

- **Library health** — Surface missing local files, incomplete archive sets and stale console matches.
- **Profiles** — Save named consoles and preferred destinations with an explicit target in each install confirmation.
- **Transfer presets** — Remember route preferences per console and explain when a route is unavailable.
- **Release updates** — Configure signed distribution and update metadata for each supported platform.

## Android companion

The phone acts as a controller. The desktop streams packages to the PS5 and the phone stores only metadata and preferences.

### First version

1. Pair Android with Relay desktop using a short-lived QR code.
2. Browse the library and select a release.
3. Send an install request to the paired PC with an explicit console and confirmation.
4. Display live progress, speed, estimated time and stall warnings.
5. Send a notification when installation is verified or needs attention.

### Next

- Share a game link from the phone browser into Relay.
- Show console status, free space and installed titles.
- Reorder pending jobs and request cancellation.
- Add Remote Play and controls only after investigating supported protocols and device compatibility.

### Architecture and security

Use Kotlin and Jetpack Compose for Android. Keep transfer execution in the existing desktop process. Pair devices with revocable credentials and an encrypted channel. Keep the PS5Upload loopback API private. Remote access outside the home requires an authenticated transport or VPN and an online PC. Do not expose the engine directly to the internet.

The desktop remains the source of truth for job state. Reconnect after network changes and reconcile by job ID. Android background work has limits, so long-running transfers should continue on the PC. Avoid storing TorBox keys on the phone where possible.

See [Android background transfer guidance](https://developer.android.com/develop/background-work/background-tasks/uidt).

## Architecture plan: making Relay solid

One rule: Relay never claims more than it knows. A job is saved before work starts, every
outcome is read back from whatever did the work, and an unclear answer stays unclear until checked.

1. **Relay PS5 installs are real jobs.** Done. `desktop/console-install.js` holds the states. The job is saved
   before the request, matched to the console's own record, followed through timeouts, sleep and
   restarts, then checked against the installed titles.
2. **Saved state survives a crash.** Done. `desktop/store.js` flushes, swaps and keeps the previous copy.
   A damaged file is set aside, and the previous one is used.
3. **Relay PS5 has its own interface.** Done. New page, art and tile in `relay-ps5/web`; tested by
   `relay-ps5/tests/test_page.js`. Attribution and the GPL stay.
4. **One set of install states for every route.** Next. The Relay PS5 install queue is done
   (`desktop/install-line.js`, tested by `tests/install-line-test.js` and `tests/install-line-ui-test.js`); the other routes do not use it yet. Move PS5Upload, direct and local installs out of
   `desktop/index.js` behind the same shape as `desktop/console-install.js`, one route at a time.
5. **A durable install ID in the payload.** Relay sends an ID with each install and Relay PS5 keeps it,
   replacing the match by file name and number. Pause and stop can then name the install they mean.
6. **A green suite in CI.** Update the desktop tests that expect older screens, then run them all on each
   build, not only `tests/tests.js`.
