# AU Bridge (beta)

Play **Audio Unit instruments hosted on a Mac** from an **Akai MPC** (Live III and XL tested). A small Mac app hosts the AU; an MPC plugin sends it MIDI and knob changes over the network and plays back the audio that returns. Version 0.5.3 beta (Mac app 0.5.4). **Needs the Mac app, which you download from the Releases page of this repository** (the MPC plugin alone does nothing). New since 0.5.0: Live III and XL, USB link, preset change by MIDI CC for instruments that do not publish presets, slower Q-Link scrolling, list that follows the instrument loaded from the Mac.

French version: [LISEZ-MOI.md](LISEZ-MOI.md)

![AU Bridge on the MPC: instrument list with search, stars and presets (drawn preview with invented instrument names)](docs/screenshot.png)

## What it does

Without going through Controller mode, the instruments of your Mac appear **inside the MPC** as a normal plugin on a track:

- **Parameters:** the Audio Unit's parameters are on the PARAMS pages (4 pages of 16 knobs, 4 Q-Links per column) and can be edited with the Q-Links or on the touch screen, as in Controller mode. Names and values come from the Audio Unit.
- **Search and favourites on both sides:** the instrument list (search with the on-screen keyboard, sort, stars, "favourites only") exists on the MPC screen and in the Mac app, and favourites are shared.
- **Presets:** you can **save your own presets** (the full state of the instrument) from the MPC or from the Mac app, and they appear first in the preset list on both sides, marked with "* ".
- **The Audio Unit's original presets** are shown in the PRESETS page **only if the manufacturer exposes them to the system**; many do not. In that case, choose the preset on the Mac, in the plugin's own window ("Show window" in the Mac app), and use "your own presets" to recall it from the MPC afterwards.
- Over a **USB-C cable** (with the add-in below) the latency is a few ms; over Wi-Fi it depends on the quality of your network: in our tests 64 ms were needed, which is clearly audible when playing (a better network may allow less; it was not measured).

> **BETA SOFTWARE. Use at your own risk.** Read "Risks" and "Limits" before installing anything. Back up your MPC first.
>
> **Disclaimer.** This project installs a plugin on your MPC, an add-in that modifies the MPC's USB configuration at run time and runs a script as root, and an unsigned, non-notarized app on your Mac. It is provided "as is", without warranty of any kind (see the GPL-3.0-or-later license, sections 15 and 16). **The author is not responsible for any damage, data loss, crash, corruption of a drive or project, loss of warranty or support, or any other consequence of using it.** You are responsible for your backups and for what you install. **By installing or using any part of this project you acknowledge that you do so knowingly, that you have read these warnings, and that you accept the risks; the author cannot be held responsible.** This is an independent hobby project, not affiliated with, endorsed or supported by Akai Professional, inMusic, Apple or any Audio Unit vendor; their names are used only to say what the software works with. Do not ask Akai or inMusic for support on it.

## Quick start: play a Mac Audio Unit on the MPC over USB

1. **Mac:** download the AU Bridge app from the [Releases page](https://github.com/violon76/MPC-AU-Bridge/releases) and open it (see "Install the Mac app"; no build needed). Leave it running while you play.
2. **MPC:** copy the plugin folder `Rafi - VST - AU Bridge` into `VST2 Plugins` (see "Install the plugin on the MPC"), and install the USB add-in `usbnet` (see "USB network add-in"; it needs an add-in loader). Restart the MPC and wait about two minutes for the USB network to come up.
3. **Cable:** connect the MPC's USB-C port to the Mac. The Mac shows a new network interface by itself; no setting is needed.
4. **MPC:** add "AU Bridge" on an instrument track. The SOUND page shows "USB LINK" when the Mac app is found (otherwise it falls back to Wi-Fi).
5. **Choose the instrument:** pick one in the list (loupe = search, star = favourite), press **LOAD** (Q-Link 9). The Audio Unit is loaded on the Mac, its presets appear on the PRESETS page, its parameters on the PARAMS pages.
6. **Play** from the MPC pads or keyboard. On the LINK page, set **Buffer**: 6 to 32 ms is enough over USB (no audible latency in our tests); over Wi-Fi use 64 ms or more (in our tests; a delay clearly audible when playing; a quieter, closer or wired-backed network may allow a lower buffer).
7. Save your MPC project as usual: the plugin remembers the instrument and its state; the Mac app reloads it when the project opens.

Without the USB cable it works over Wi-Fi (steps 1, 2 without the add-in, 4 to 7), with higher latency.

## How it works

- The plugin is the clock. Each audio block is cut into chunks of at most 128 frames; each chunk is one UDP request (MIDI, knob changes, tempo). The Mac renders and answers with stereo float audio.
- The plugin plays back what came back "Buffer" ms earlier (6 to 192 ms). The buffer is the latency you accept: the lower, the more sensitive to network jitter.
- The Mac app announces itself with a UDP beacon (port 47601); control and audio use port 47600. If discovery fails, put the Mac's IP address in `Content/bridge-host.txt` inside the plugin folder.
- Presets, favourites (stars), search and sort are available on the MPC screen (the loupe button opens an on-screen keyboard over the list, DONE closes it); the Mac app has the same list and can also load an instrument on the MPC.
- **Your own presets:** save the current sound of any instrument under a name, from the Mac app ("Save preset...") or from the MPC (type the name with the on-screen keyboard, then SAVE PRESET). They are full instrument states stored on the Mac in `~/Library/Application Support/AU Bridge/Presets/`, and they appear in the instrument's preset list on both sides marked with "* ". Useful for Audio Units whose own presets are not exposed. Not stored in the MPC project: they stay on that Mac.

## Requirements

- MPC with **External Plugin Support** enabled (MPC OS 3.10.1 or later; see the [Akai MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk)). Tested on an **MPC Live III** (0.5.0) and an **MPC XL** (0.5.1), both on MPC OS 3.11. Not tested on any other MPC (One, Gen1 ...). The zip contains a 32-bit build for the Gen1 models (MPC X, Live, Live II, One, Key, Force); it compiles but has **never been run on a real Gen1 MPC**, and the USB add-in below is not ported to them (use Wi-Fi with a buffer of 64 ms or more). Reports from Gen1 owners are welcome.
- A Mac with Apple silicon. Tested only on an arm64 Mac. Audio Unit **instruments** only (no effects, no VST3).
- A network between both. **Wi-Fi works but needs a large buffer (64 ms or more in our tests, crackles at 32 to 48 ms).** A **USB-C cable** gives a network link with a few ms latency (buffer 6 ms worked in our tests), but it needs the add-in below.

**MPC XL:** works as on the Live III, including the USB add-in below (the XL's 16 Q-Links are in one row; the first four knobs are the first Q-Link column, so SELECT is knob 1 and LOAD is knob 2). Over USB the XL's USB network uses addresses 192.168.155.x (the Mac app and the plugin recognise them as a wired link). Tested by one user on one XL.

## USB network add-in (needed for low latency)

The MPC does not expose a network interface on its USB-C port by default. `usbnet/` contains a small add-in that creates one (NCM function on the MPC's USB gadget, address 169.254.7.100/16 on `usb0`).

- It is an `LD_PRELOAD` library (`usbnet.so`) loaded by the MPC application; it only acts inside `/usr/bin/MPC` and starts `usbnet.sh` 25 s after boot.
- It needs an **add-in loader that preloads `*.so` files from `/data/mpc-addins/<name>/`** (we used the "Addin Restore" tool, which does this at each boot and restarts the MPC once). Without such a loader the add-in does nothing.
- Install (by SSH, root, no password on the MPC in our setup): copy `usbnet.so` and `usbnet.sh` to `/data/mpc-addins/usbnet/`. Disable: create the file `/data/mpc-addins/usbnet/DISABLE`. Remove: delete the folder. Log: `/tmp/usbnet.log`.
- Build from source (no libc): `clang --target=aarch64-linux-gnu -ffreestanding -nostdlib -fuse-ld=lld -shared -fPIC -o usbnet.so usbnet.c`.
- The Mac then shows a "MPC" network interface with a 169.254.x.x address: no setting needed. The plugin switches from Wi-Fi to USB by itself when it sees the wired Mac.
- Tested on a Live III and an XL (same names on both). The USB controller name (`fc000000.usb`) and the gadget name (`standalone`) are hardware-specific; on other models the script may fail.

## Install the plugin on the MPC

1. Unzip `releases/0.5.0-beta/AU-Bridge-0.5.0-beta-mpc.zip`.
2. Copy the folder `Rafi - VST - AU Bridge` into `VST2 Plugins` on the MPC's storage, **with the plugin unloaded** (never replace the files of a loaded plugin).
3. Restart the MPC or refresh the plugin list, add "AU Bridge" on an instrument track.
4. To rebuild instead, see "Build".

## Install the Mac app

**Download `AU-Bridge-Mac-<version>.zip` from the [Releases page](https://github.com/violon76/MPC-AU-Bridge/releases)**, unzip it, and open `AU Bridge.app` (Apple silicon Mac; Intel is not built). It must be running on the Mac for the MPC plugin to work.

The app is **not notarized and only ad-hoc signed**: macOS Gatekeeper blocks a downloaded copy.

- A locally built app (below) opens normally.
- For the downloaded copy: `xattr -dr com.apple.quarantine "AU Bridge.app"`, then right-click, Open. Allow incoming connections and Local Network access when asked.
- It scans the Audio Units of the Mac at launch. It keeps state in `~/Library/Application Support/AU Bridge/`.

Build (Xcode command line tools needed): `cd mac && ./build.sh` then `open "AU Bridge.app"`.

## Build the plugin

You need the [MPC Plugin SDK](https://github.com/inmusic-software/mpc-plugin-builder-sdk) and Python 3.

1. Create a plugin project named "AU Bridge" in the SDK's `plugins/` folder; copy `plugin/src/*`, `plugin/plugin.json`, `plugin/Content/` into it.
2. Apply `patches/sdk-dynamic-param-names.patch` to the SDK (`git apply`): it adds an optional virtual `dynamicName()` to the framework. **The plugin does not build without it.**
3. Build once with the environment variable `AUBRIDGE_STATIC_NAMES=1`, target `native`, to produce `params.json`; then run `plugin/tools/make_skin.py <skins folder> <params.json>`; then build with `--target all` **without** that variable and package with the SDK tools. Never set `AUBRIDGE_STATIC_NAMES` on the MPC.
4. `tests/bench.py` runs the plugin on a PC against `aubridge-cli` (built from `mac/main_cli.cpp` with a built-in test synth).

## Risks

- **Beta, short test history.** Tested on one Live III, one XL and two Macs, a few hours in total. Expect bugs.
- **The add-in changes the MPC's USB configuration at runtime** and runs a script as root. Do not install it if you are not comfortable with SSH and with removing it by hand. Keep the `DISABLE` file option in mind if the MPC behaves strangely at boot.
- A plugin running inside the MPC application can crash it and lose unsaved work. Save your project.
- Replacing files of a plugin that is loaded can crash the MPC. Unload first. Back up the MPC before any manual change (an unrelated exFAT corruption happened on our test unit; its cause was not established).
- Some Audio Units crashed the Mac app during development (Kontakt, GForce Matrix12, JUCE-based units when changing instrument); mitigations are in place and no crash has been reported since, but this is not a guarantee.
- The Mac app takes input from the local network on ports 47600 and 47601 (TCP and UDP) without authentication. **Use it only on a network you trust.**
- Each Audio Unit has its own license; some need their own authorization on the Mac.

## Limits and known issues

- **The data wheel only edits the lists after you touch the SELECT box.** Our attempts to give the wheel focus automatically (as other plugins do) failed; the cause is unknown.
- Latency is the Buffer setting (6 to 192 ms) plus the network: this is not a replacement for a local instrument when playing live.
- The plugin does not declare its latency to the MPC: recordings made from it are not delay-compensated.
- No effects, no VST3, one instrument per plugin instance.
- Audio is stereo, 44.1 or 48 kHz as set by the MPC.
- On-screen text is in English.

## License

GPL-3.0-or-later (see `LICENSE`). Provided without warranty.
