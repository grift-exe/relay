<p align="center">
  <img src="docs/images/relay.jpg" alt="Five runners over dark water. Their reflections spell Relay." width="100%">
</p>

<h1 align="center">Relay</h1>

<p align="center">
  <strong>One place to find, download and install games on a jailbroken PS5.</strong><br>
  Use it on the PS5 itself, from your phone, or on Linux, Windows and Mac.
</p>

<p align="center">
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0-f4875b?style=flat-square&labelColor=0c0a09" alt="Licence: GPL-3.0"></a>
  <img src="https://img.shields.io/badge/PS5-jailbroken-f4875b?style=flat-square&labelColor=0c0a09" alt="For a jailbroken PS5">
  <img src="https://img.shields.io/badge/desktop-Linux%20%7C%20Windows%20%7C%20Mac-f4875b?style=flat-square&labelColor=0c0a09" alt="Desktop: Linux, Windows and Mac">
</p>

<p align="center">
  <a href="../../releases/latest"><strong>Download</strong></a> ·
  <a href="docs/GUIDE.md">Setup guide</a> ·
  <a href="#questions">Questions</a> ·
  <a href="docs/BUILDING.md">Build it yourself</a> ·
  <a href="../../issues">Report a problem</a>
</p>

<p align="center">
  <img src="docs/images/ps5.jpg" alt="Relay on the PS5: a featured game above a row of new releases" width="100%">
</p>

## What it does

- **Installs straight to the PS5.** The console downloads the package itself. Nothing has to pass through a PC, and you can leave the app while it works.
- **Picks the right download.** Relay compares a game's releases with your firmware and what is running on your PS5, then suggests one and says why.
- **Handles archives.** It fetches every part, tries the passwords the listing gives, unpacks, and installs what is inside.
- **Updates your games.** It finds newer versions of the PS5 games you have, and installs them from Sony's own servers when the update fits your copy and firmware.
- **Queues.** Pause, resume, reorder, and pick up again after a dropped connection.
- **Browses like a store.** New releases, top rated, genres, search and a page for every game. Bring your own lists too.

## Three ways in

### On the PS5

A full-screen app in your Games row, made for the controller.

<table>
  <tr>
    <td width="50%"><img src="docs/images/ps5-game.jpg" alt="A game's page on the PS5, with Install and the details of the download Relay picked"></td>
    <td width="50%"><img src="docs/images/ps5-downloads.jpg" alt="Downloads on the PS5, one installing and two waiting"></td>
  </tr>
</table>

### On your phone

Open the PS5's address in a browser. Start something from the sofa and watch it arrive.

<p align="center">
  <img src="docs/images/phone.jpg" alt="The phone dashboard: Discover, Downloads and Library" width="86%">
</p>

### On your computer

Everything above, plus downloads to the PC, a built-in browser for sites that need one, homebrew from GitHub, and a library of what you own.

<p align="center">
  <img src="docs/images/desktop.jpg" alt="Relay on a computer: a featured game and games ready to install" width="100%">
</p>

<table>
  <tr>
    <td width="50%"><img src="docs/images/desktop-game.jpg" alt="A game's page on a computer, with the package Relay recommends"></td>
    <td width="50%"><img src="docs/images/desktop-library.jpg" alt="The library on a computer: the games on the PS5 and the space left"></td>
  </tr>
</table>

<sub>The games in these pictures are made up.</sub>

## Get started

1. Download Relay for your computer from [the latest release](../../releases/latest).
2. Jailbreak your PS5 and add its IP address under **Connections**.
3. Choose **Relay PS5 → Set up → Start on PS5**.
4. Connect [TorBox](https://torbox.app/subscription?referral=b1e9e78f-2b16-4c29-9391-780259a7c051) if you want the PS5 to download by itself. *(This is a referral link: Relay may earn subscription time from it.)*

No computer? You can send `Relay-PS5.elf` from anything that loads payloads, and do the rest on the console. The [setup guide](docs/GUIDE.md) covers both, and how to add the app to your Games row.

| File | For |
|---|---|
| `Relay-…-linux-x86_64.AppImage` | Linux, as new as Debian 12 or Ubuntu 22.04 |
| `Relay-…-windows-x64.exe` | Windows 10 and 11 |
| `Relay-…-mac-arm64.dmg` | Mac with an Apple chip |
| `Relay-…-mac-x64.dmg` | Mac with an Intel chip |
| `Relay-PS5.elf` | The PS5 part. Already inside the desktop app |
| `Relay-PS5-app.zip` | The app for the PS5's Games row |

The installers aren't signed, so Windows and Mac warn you the first time. The guide says what to click. `SHA256SUMS` lets you check what you downloaded.

## Questions

**Which firmware works?**
Relay has been used on a PS5 with firmware 14.42. Older jailbroken firmware should work but hasn't been tried.

**Do I need TorBox?**
On the PS5 and phone, yes: it turns links from file hosts into ones the console can fetch. On a computer it's optional. Direct links and the built-in browser work without it.

**Does it keep going if I leave the app?**
Yes. Downloads run in the background, also during a game, but not in rest mode.

**Will it update games I didn't get from the store?**
No. Sony's updates only fit games from the PlayStation Store or a disc. For the rest, Relay tells you when a newer release is listed.

**Does it contact Sony?**
Only when you check for updates or install one. It never signs in to PSN and doesn't touch system updates.

**Is the dashboard private?**
Anyone on your home network can open it, and it has no password. Don't forward its port to the internet.

## Copyright and sources

The Relay project doesn't host, store or distribute any game files. Relay is a download manager: it shows game lists published by others, and its links lead to outside sites that are responsible for what they offer. Game names, covers and trademarks belong to their owners. Relay isn't connected to Sony or any game publisher. Only download what you have the right to use.

## Credits

Relay stands on other people's work, above all [PS5Upload](https://github.com/phantomptr/ps5upload) by phantomptr, [ProsperoDrop](https://github.com/G8Faelz/ProsperoDrop) by G8Faelz, [PS5 Download Manager](https://github.com/jpemendonca/PS5-Download-Manager) by jpemendonca, [PatchDL](https://github.com/knutwurst/ps5-patchdl) by Knutwurst, and the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk).

PS5 React — created by half144 and PS5 React contributors. https://github.com/half144/ps5-react

[All credits and licences](docs/CREDITS.md)

## Support

Relay is free. If you'd like to chip in anyway:

- **Bitcoin:** `bc1q0aewdxzq4qxxvu95dq52mfpd6tnf4jktjg95ra`
- **Ethereum:** `0xB903b9Be73a90fc4f582010969004d12487C9D59`
- **Solana:** `GQhWnz4Tg7CvjacngiYid1ohMJNqT6J7mhJ4UXFT7mR2`

## Licence

Relay is free software under the [GNU General Public License, version 3 or later](LICENSE). It comes without any warranty. You use it on your console at your own risk.
