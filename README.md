<p align="center">
  <img src="docs/images/relay.jpg" alt="Five runners over dark water. Their reflections spell Relay." width="100%">
</p>

<h1 align="center">Relay</h1>

<p align="center">
  <strong>Find, download and install games on a jailbroken PS5.</strong><br>
  On the PS5 itself, from your phone, or on Linux, Windows and Mac.
</p>

<p align="center">
  <a href="../../releases/latest"><img src="docs/images/button-download.png" alt="Download" height="52"></a>&nbsp;
  <a href="docs/GUIDE.md"><img src="docs/images/button-guide.png" alt="Setup guide" height="52"></a>&nbsp;
  <a href="#support"><img src="docs/images/button-support.png" alt="Support Relay" height="52"></a>
</p>

<p align="center">
  <a href="#features">Features</a> ·
  <a href="#install-in-four-steps">Install</a> ·
  <a href="#updates">Updates</a> ·
  <a href="#questions">Questions</a> ·
  <a href="#troubleshooting">Troubleshooting</a> ·
  <a href="#build-it-yourself">Build it yourself</a>
</p>

> [!NOTE]
> Relay hosts no game files. It shows lists published by others, and their links lead to outside sites. [More about copyright and sources](#copyright-and-sources)

<p align="center">
  <img src="docs/images/ps5.jpg" alt="Discover on the PS5: a featured game above a row of new releases, with an install running along the bottom" width="100%">
</p>
<p align="center">
  <img src="docs/images/ps5-game.jpg" alt="A game's page on the PS5: what it is, an Install button, and why this download fits the console" width="49.5%">
  <img src="docs/images/ps5-library.jpg" alt="Library on the PS5: twelve games, two with an update ready" width="49.5%">
</p>

## Features

- **Installs straight to the PS5.** The console downloads the package itself. Nothing has to pass through a PC.
- **Picks the right download.** Relay compares a game's releases with your firmware and what is running on your PS5, then suggests one and says why.
- **Handles archives.** It fetches every part, tries the passwords the listing gives, unpacks, and installs what is inside.
- **Updates your games.** It finds newer versions of the PS5 games you have, and installs them from Sony's own servers when the update fits your copy and firmware.
- **Keeps going.** Leave the app or start a game and downloads carry on. Pause, resume, reorder, and pick up again after a dropped connection.
- **Turns in for the night.** Ask for rest mode when everything is done. It gives two minutes' notice and never happens while a game is open.
- **Browses like a store.** New releases, top rated, genres, search and a page for every game. Bring your own lists too.
- **Has homebrew too.** Over 300 emulators, ports, players and tools from the open [PS5 homebrew catalog](https://prosperostore.net), checked before they install and updated from the same page.
- **Made for the controller.** <kbd>L1</kbd> <kbd>R1</kbd> change pages, <kbd>✕</kbd> selects, <kbd>○</kbd> goes back, <kbd>△</kbd> searches.

<p align="center">
  <img src="docs/images/ps5-downloads.jpg" alt="Downloads on the PS5: one game installing at 85 MB/s, one downloading and one being fetched by TorBox" width="49.5%">
  <img src="docs/images/ps5-homebrew.jpg" alt="Homebrew on the PS5: RetroArch with an update ready, above the most downloaded and the newest apps" width="49.5%">
</p>

### On your phone

Open the PS5's address in a browser. Start a game or a homebrew app from the sofa and watch it arrive.

<p align="center">
  <img src="docs/images/phone.jpg" alt="The phone dashboard: Discover, Downloads and Library" width="86%">
</p>

### On your computer

Everything above, plus downloads to the PC, a built-in browser for sites that need one, homebrew from GitHub, and a library of what you own.

<p align="center">
  <img src="docs/images/desktop.jpg" alt="Discover on a computer: a featured game with four more picks below it" width="100%">
</p>
<p align="center">
  <img src="docs/images/desktop-game.jpg" alt="A game's page on a computer, with the package Relay recommends and Install on PS5" width="49.5%">
  <img src="docs/images/desktop-library.jpg" alt="Library on a computer: the games on the PS5 and the space left" width="49.5%">
</p>

<sub>Taken from the apps, with example downloads. Game names and covers belong to their owners.</sub>

## TorBox

**[TorBox](https://torbox.app/subscription?referral=b1e9e78f-2b16-4c29-9391-780259a7c051) turns links from file hosts into ones the PS5 can download by itself.** Connect your account once, then press Install on a game: Relay sends the link to TorBox and the PS5 fetches the game from there.

- **On the PS5 and phone** you need it.
- **On a computer** it's optional. Direct links and the built-in browser work without it.
- **Games it already has** say *Ready on TorBox* and start right away.

*The link above is a referral link: Relay may earn subscription time from it.*

<p align="center">
  <img src="docs/images/torbox.jpg" alt="The TorBox page on a computer: two games ready to install and one on its way" width="86%">
</p>

## Install in four steps

<p align="center">
  <img src="docs/images/steps.jpg" alt="1 Get Relay. 2 Find your PS5. 3 Start Relay PS5. 4 Pick a game." width="100%">
</p>

You need a PS5 that is already jailbroken, with a payload loader running. Keep it on the same network as your computer.

1. **Get Relay** for your computer from [the latest release](../../releases/latest) and open it.
2. **Find your PS5.** Its IP address is under **Settings → Network → Connection Status**. In Relay, open **Connections**, enter it under **PS5 engine** and choose **Save console**.
3. **Start Relay PS5.** In **Connections → Relay PS5**, choose **Set up**, then **Start on PS5**.
4. **Pick a game** and press **Install on PS5**. Connect [TorBox](#torbox) first if you want the PS5 to download by itself.

**No computer?** Send `Relay-PS5.elf` from anything that loads payloads, and do the rest on the console. The [setup guide](docs/GUIDE.md) covers both, and how to [add the app to your Games row](docs/GUIDE.md#add-relay-to-the-games-row).

### Which file?

| File | For |
|---|---|
| `Relay-…-linux-x86_64.AppImage` | Linux, as new as Debian 12 or Ubuntu 22.04 |
| `Relay-…-windows-x64.exe` | Windows 10 and 11 |
| `Relay-…-mac-arm64.dmg` | Mac with an Apple chip |
| `Relay-…-mac-x64.dmg` | Mac with an Intel chip |
| `Relay.exfat` | The app for the PS5's Games row, in one file |
| `Relay-PS5-app.zip` | The same app as a folder, in case the one file doesn't show up |
| `Relay-PS5.elf` | The PS5 part. Already inside the apps above |

The installers aren't signed, so Windows and Mac warn you the first time. The guide says [what to click](docs/GUIDE.md#1-open-relay). `SHA256SUMS` lets you check what you downloaded.

## Updates

Relay doesn't update itself yet. Get the new version from the releases page and install it over the old one: your settings stay. [How to update each part](docs/GUIDE.md#update-relay)

## Questions

<details>
<summary><b>Which firmware works?</b></summary>
<br>

Relay has been used on a PS5 with firmware 14.42. Older jailbroken firmware should work but hasn't been tried.

</details>

<details>
<summary><b>Does it keep going if I leave the app?</b></summary>
<br>

Yes. Downloads run in the background, also during a game, but not in rest mode.

</details>

<details>
<summary><b>Will it update games I didn't get from the store?</b></summary>
<br>

No. Sony's updates only fit games from the PlayStation Store or a disc. For the rest, Relay tells you when a newer release is listed.

</details>

<details>
<summary><b>Does it contact Sony?</b></summary>
<br>

Only when you check for updates or install one. It never signs in to PSN and doesn't touch system updates.

</details>

<details>
<summary><b>Is the dashboard private?</b></summary>
<br>

Anyone on your home network can open it, and it has no password. Don't forward its port to the internet.

</details>

## Troubleshooting

<details>
<summary><b>Relay can't find the PS5</b></summary>
<br>

Check the address, and that the PS5 is awake and jailbroken. After a restart it needs the jailbreak again. A VPN on the computer or phone can also get in the way.

</details>

<details>
<summary><b>It says Relay PS5 isn't running</b></summary>
<br>

Start it from the computer again, or open the full-screen app, which starts it. The loader has to accept payloads on port 9021.

</details>

<details>
<summary><b>An archive asks for a password</b></summary>
<br>

Relay tries the ones it knows first. Look on the page the game came from, and enter it under **Downloads**.

</details>

<details>
<summary><b>An update is refused</b></summary>
<br>

Close the game first, and check that there is enough free space. Updates fit only games from the PlayStation Store or a disc, in the edition they were made for.

</details>

<details>
<summary><b>An install stopped halfway</b></summary>
<br>

Press **Try again** or **Resume**. If the PS5 was restarted, a straight install starts over.

</details>

Still stuck? [Open an issue](../../issues) and say which firmware, which part of Relay, and what it said. Please don't post screenshots that show API keys.

## Support

Relay is free. If you'd like to chip in anyway:

- **Bitcoin:** `bc1q0aewdxzq4qxxvu95dq52mfpd6tnf4jktjg95ra`
- **Ethereum:** `0xB903b9Be73a90fc4f582010969004d12487C9D59`
- **Solana:** `GQhWnz4Tg7CvjacngiYid1ohMJNqT6J7mhJ4UXFT7mR2`

## Build it yourself

With Node 22, the desktop app starts with `npm ci` and `npm start`. [Building Relay](docs/BUILDING.md) covers the PS5 parts and the installers, and [Relay in detail](docs/DETAILS.md) explains how each part works.

## Copyright and sources

The Relay project doesn't host, store or distribute any game files. Relay is a download manager: it shows game lists published by others, and its links lead to outside sites that are responsible for what they offer. Game names, covers and trademarks belong to their owners. Relay isn't connected to Sony or any game publisher. Only download what you have the right to use.

## Credits

Relay stands on other people's work, above all [PS5Upload](https://github.com/phantomptr/ps5upload) by phantomptr, [ProsperoDrop](https://github.com/G8Faelz/ProsperoDrop) by G8Faelz, [PS5 Download Manager](https://github.com/jpemendonca/PS5-Download-Manager) by jpemendonca, [PatchDL](https://github.com/knutwurst/ps5-patchdl) by Knutwurst, and the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk).

PS5 React — created by half144 and PS5 React contributors. https://github.com/half144/ps5-react

[All credits and licences](docs/CREDITS.md)

## Licence

Relay is free software under the [GNU General Public License, version 3 or later](LICENSE). It comes without any warranty. You use it on your console at your own risk.
