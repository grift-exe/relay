# Relay PS5

The part of [Relay](../README.md) that runs on the PS5. It downloads packages from TorBox and
installs them straight to the console, without passing through a PC.

Use it only with files you have the right to install. It needs a jailbroken PS5 with an ELF
loader, and has been run on firmware 14.42.

## Start it

- **From Relay:** open Connections, then Relay PS5, and choose **Start on PS5**.
- **When the console starts:** choose **Always start with my PS5** in the same window, or put
  `Relay-PS5.elf` last in your autoloader's list.
- **From its tile:** the tile starts Relay PS5 when it is not running, from the copy that Relay
  keeps in Payload Manager. The loader on port 9021 has to accept links, as current elfldr does.

Relay PS5 has a tile in the Media tab. The same page opens at `http://<PS5 address>:8135` on a
phone or PC. It has no sign-in, so use it on a network you trust. On an iPhone, **Add to Home Screen**
in the share menu makes it open like an app; Android may only add a shortcut to the browser.

## Discover

**Discover** shows the games in the same catalogs as Relay on the PC: new releases, the top rated and
what was just added, by genre, with a search in the bar. The catalogs are fetched a few times a day and
kept in `/data/relay-ps5/catalog`. A game's page lists its releases, with the hosts
your account can fetch from first. Downloads there go through TorBox, Real-Debrid or AllDebrid,
connected in Settings. On 31 December 2026 TorBox covered 7,525 of 7,549 listed releases, and the
other two about 2,990 each. Real-Debrid and AllDebrid have not been tried with a real account yet.

## Library

**Library** shows the games on the PS5. **Check for updates** asks PlayStation's update servers whether a
newer version of each PS5 game is out. Relay does this only when you press it, and never installs an
update by itself.

- A game from the PlayStation Store or a disc can be updated with **Update**, if its update works on your
  firmware and was made for the installed edition. The PS5 installs it like any update, straight from
  Sony, while Relay passes the data through. Close the game first.
- Sony's updates don't fit games installed another way. Those are marked **Newer** when a newer version
  is among the listed downloads.
- PS4 games are not checked.

Relay looks up two of Sony's servers by itself (`sgst` and `gst.prod.dl.playstation.net`), at 1.1.1.1,
8.8.8.8 or 9.9.9.9, so this also works when your own DNS blocks Sony. It never signs in to PSN, and it
doesn't touch system software updates. Sony can see that this console's address asked about these games.

Games that Relay or a file manager installed can be deleted here. Games from the PlayStation Store are
deleted from the PS5's home screen.

## Installing

- It installs one game at a time. Relay on the PC keeps the queue.
- It opens 6 to 12 connections to TorBox, as many as make it faster, waits when TorBox limits them, and moves to another
  server when one stops answering.
- **Pause** keeps what is installed so far. Restarting the PS5 loses
  that progress.

When a download finishes as an archive, it is unpacked beside it (**Unpack archives** in Settings).
Passwords come from the game's listing, then the ones the catalogs usually use, and otherwise the page
asks. Packages inside are installed. An unpacked game folder or disk image is moved next to the others
in `/data/homebrew`, where ShadowMountPlus finds it. Nothing that is already there is replaced.

**Homebrew**, in the PS5 app and on the page, is the open catalog at prosperostore.net. Its list is signed, and Relay PS5 uses nothing
the signature doesn't cover. An app is downloaded from its author's GitHub page and only unpacked when it is exactly
the file the catalog lists. An update goes over the older copy and leaves the app's own files. Being listed there is
not a security review: each app's page says whether it can reach more than its own files.

**Rest mode when done**, on Downloads, puts the PS5 in rest mode once nothing is downloading, unpacking or installing.
It is for that one time and is never saved. The PS5 announces it two minutes before, and **Keep it on** stops it. If a
game or an app from the store is open by then, it is called off.

**Speed limit**, in Settings, is for all downloads together.

Settings, history and the log are in `/data/relay-ps5`.

## Build

```sh
tools/get-deps.sh   # once
tools/get-sdk.sh    # once
make                # dist/Relay-PS5.elf
make test           # tests that run on a PC
```

## Copyright and sources

The Relay project doesn't host, store or distribute any game files. Relay is a download manager: it shows game lists published by others, and its links lead to outside sites that are responsible for what they offer. Game names, covers and trademarks belong to their owners. Relay isn't connected to Sony or any game publisher. Only download what you have the right to use.

## Licence and credit

GPL-3.0-or-later, see [LICENSE](LICENSE). Relay PS5 is a modified fork of ProsperoDrop PS5 by
G8Faelz, itself a fork of PS5 Download Manager by jpemendonca. [FORK.md](FORK.md) says what it
was forked from. Game updates build on PatchDL, Copyright (C) 2026 Knutwurst
(https://github.com/knutwurst/ps5-patchdl), and [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md) lists the other parts.
