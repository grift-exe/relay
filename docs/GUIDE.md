# Setting up Relay

You need a PS5 that is already jailbroken, with a payload loader running (port 9021). Relay doesn't jailbreak anything. Keep the PS5 and your computer or phone on the same network.

- [With a computer](#with-a-computer)
- [Without a computer](#without-a-computer)
- [Add Relay to the Games row](#add-relay-to-the-games-row)
- [Connect TorBox](#connect-torbox)
- [Start Relay with the PS5](#start-relay-with-the-ps5)
- [Update Relay](#update-relay)
- [When something goes wrong](#when-something-goes-wrong)

## With a computer

### 1. Open Relay

**Linux.** Make the AppImage executable and open it:

```sh
chmod +x Relay-*-linux-x86_64.AppImage
./Relay-*-linux-x86_64.AppImage
```

**Windows.** Run the installer. If Windows says it protected your PC, choose **More info**, then **Run anyway**. When the firewall asks, allow Relay on private networks: the PS5 fetches files from your computer.

**Mac.** Open the disk image and drag Relay to Applications. The first time, macOS refuses to open it. Go to **System Settings → Privacy & Security**, scroll down and choose **Open Anyway**.

### 2. Connect the PS5

Find the PS5's IP address under **Settings → Network → Connection Status**. In Relay, open **Connections**, enter it under **PS5 engine** and choose **Save console**.

### 3. Start the PS5 part

In **Connections → Relay PS5**, choose **Set up**, then **Start on PS5**. Relay sends it to the console and adds a Relay tile to the Media tab.

That's all you need to install games straight to the PS5. Two things also use [PS5Upload](https://github.com/phantomptr/ps5upload) on the console: sending files you keep on the computer, and the list of installed games in **Library**. For those, run PS5Upload's payload on the PS5 as well. If Relay asks to pair, enter the six digits the PS5 shows.

## Without a computer

1. Send `Relay-PS5.elf` with whatever you use to load payloads, such as a phone app or the loader's own page.
2. On the PS5, open **Relay** in the Media tab. On a phone, open `http://<your PS5's address>:8135`.
3. Connect TorBox under **Settings**.

On an iPhone, **Share → Add to Home Screen** makes the dashboard open like an app.

## Add Relay to the Games row

The full-screen app is a separate download. It needs ShadowMountPlus, which puts it on the home screen.

1. Copy `Relay.exfat` to `/data/homebrew` on the PS5, with PS5Upload or any FTP app.
2. Wait about a minute. Relay appears in Games.

**It doesn't appear?** The one file is new, so the same app also comes as a folder. Delete `Relay.exfat` from the PS5 and unzip `Relay-PS5-app.zip`. Copy the folder `PPSA98135` to `/data/homebrew`, so that you end up with `/data/homebrew/PPSA98135/eboot.bin`. Keep only one of the two on the PS5.

The app carries the PS5 part with it and starts it when needed.

## Connect TorBox

TorBox fetches files from sites the PS5 can't download from by itself. You need your own account.

- **On the PS5 or phone:** open **Settings**, choose **Connect** and enter the code shown on TorBox's page.
- **On the computer:** paste your API key under **Connections → TorBox API key**. Relay stores it encrypted when your system has a keyring.

## Start Relay with the PS5

In **Connections → Relay PS5 → Set up**, choose **Always start with my PS5**. This adds Relay to the end of Payload Manager's startup list and leaves the rest alone. With another autoloader, choose **Save the file** and put `Relay-PS5.elf` last in its list.

After a full shutdown, the PS5 has to be jailbroken again before anything in the list can start.

## Update Relay

Relay doesn't update itself. Get the new version from the releases page, then:

- **Computer:** install it over the old one. Your settings stay. Afterwards, **Set up** offers to update the copy on the PS5.
- **PS5 app:** close it, then copy the new `Relay.exfat` over the old one, or the new `PPSA98135` folder if you use that. It brings the PS5 part up to date when you open it.

## When something goes wrong

**Relay can't find the PS5.** Check the address, and that the PS5 is awake and jailbroken. After a restart it needs the jailbreak again. A VPN on the computer or phone can also get in the way.

**The tile or app says Relay PS5 isn't running.** Start it from the computer again, or open the full-screen app, which starts it. The loader has to accept payloads on port 9021.

**A game says it needs something else.** The game's page shows what the release was made for: the firmware, and whether it needs kstuff or ShadowMountPlus.

**An archive asks for a password.** Relay tries the ones it knows first. Look on the page the game came from, and enter it under **Downloads**.

**An update is refused.** Close the game first, and check that there is enough free space. Updates fit only games from the PlayStation Store or a disc, in the edition they were made for.

**An install stopped halfway.** Press **Try again** or **Resume**. If the PS5 was restarted, a straight install starts over.

Still stuck? [Open an issue](../../../issues) and say which firmware, which part of Relay, and what it said. On the computer, **Transfer Doctor** makes a report without your keys or links. Please don't post screenshots that show API keys.

More about how each part works: [Relay in detail](DETAILS.md) and [Relay PS5](../relay-ps5/README.md).
