# XZ Mods: community builds

**XZ Mods is made by [OpticMystic](https://github.com/OpticMystic/XZ-Mods).** All of it stands on that work: the loader, the
MODS menu, MODERN, stems, decks 3 and 4, and the desktop app. If you like XZ Mods, [star and support the original](https://github.com/OpticMystic/XZ-Mods).

This fork carries features and fixes that are offered to the original as pull requests. The first were opened on 24 December
2026, more than a week ago, and they are waiting for review there. That is normal for a project someone runs in their free time.
DJs have been asking to try the new features, so tested builds are published here in the meantime. What the original
takes over will come from there, and we will follow it.

**[Downloads](https://github.com/araa47/XZ-Mods/releases)** for Mac and Windows · [What changed](CHANGELOG.md) · [User guide](docs/USER-GUIDE.md)

## What these builds add to XZ Mods 0.8.0

| | What you get | Offered to the original in |
|---|---|---|
| **Four stems on all four decks** | VOCALS, HARMONICS, BASS and DRUMS, each with its own level, lossless, in about half the space of a three-stem set. A command in the source code prepares them for now | [#68](https://github.com/OpticMystic/XZ-Mods/pull/68) |
| **Long mixes that hold** | Fixes for loads that hang, dropouts, short repeats and lost recordings with four decks, stems and MASTER REC | [#63](https://github.com/OpticMystic/XZ-Mods/pull/63), [#68](https://github.com/OpticMystic/XZ-Mods/pull/68) |
| **More of a CDJ-3000 in MODERN** | Phase meter, rekordbox phrases, hot cue names, bars to the next cue, track comments | [#69](https://github.com/OpticMystic/XZ-Mods/pull/69) |
| **Stems sooner, and for M4A** | Stems load 4 to 6 times faster, AAC (M4A) tracks play on decks 3 and 4 and can have stems, and Instant Doubles works between decks 1/2 and 3/4 | [#64](https://github.com/OpticMystic/XZ-Mods/pull/64) |
| **Browsing** | Tracks in a matching key in green, TRACK FILTER as on the player, fast track search with LOAD LOCK on, large libraries | [#65](https://github.com/OpticMystic/XZ-Mods/pull/65) |
| **USB hubs** | The four-deck cable and guest USB sticks on one powered hub, with its own EJECT for each stick, and a faster start | [#63](https://github.com/OpticMystic/XZ-Mods/pull/63) |
| **Emergency loop** | Decks 3 and 4 hold a 4-beat loop when their USB stick is pulled by accident | [#58](https://github.com/OpticMystic/XZ-Mods/pull/58) |
| **Faster stems on a Mac** | About 12 times faster on Apple silicon | [#66](https://github.com/OpticMystic/XZ-Mods/pull/66) |
| **Simulated four-hour gig** | The test that found six USB, loop and library faults, and their fixes | [#62](https://github.com/OpticMystic/XZ-Mods/pull/62) |
| **For developers only** | Screen, controls and logs of the XZ over its network port. Off, unless you put a key file you made yourself on the USB. [How it works](docs/DEV-BRIDGE.md) | [#67](https://github.com/OpticMystic/XZ-Mods/pull/67) |

[#69](https://github.com/OpticMystic/XZ-Mods/pull/69) holds everything together, with the test results and the open issues. [#49](https://github.com/OpticMystic/XZ-Mods/pull/49) lists the older parts.

## Before you play with one

- **Pre-releases.** They ran for many hours in test mixes, on one XDJ-XZ with firmware 1.26. Your USB drives and library are different. Play
  a few hours at home first, and take a USB that works for you as a spare.
- **Nothing is installed on the player.** Start it without the USB and it is as it was.
- **Known issues** are in the [changelog](CHANGELOG.md). Read them before a set.
- **The apps are not signed.** macOS and Windows warn you the first time you open them. Each release has `SHA256SUMS.txt` to check a download.
- **The app does not update itself.** New versions are on the [release page](https://github.com/araa47/XZ-Mods/releases).
- **Something is wrong?** [Tell us here](https://github.com/araa47/XZ-Mods/issues), with the version number. Please do not report
  problems of these builds to OpticMystic: first check if the original has them too.

## Branches

`main` is what the releases are built from. [`upstream-main`](https://github.com/araa47/XZ-Mods/tree/upstream-main) follows the original's `main`
without changes, and the pull requests keep their own branches. [BUILDING.md](BUILDING.md#community-releases) says how a release is made.

---

*The original README follows.*

# XZ Mods

XZ Mods is a desktop app for preparing XDJ-XZ USB loaders, saved settings,
and stems. It targets firmware 1.26.

The current release is version 0.2.1, with a Windows installer and utilities for
Apple Silicon and Intel Macs running macOS 14 or later.

[Windows installer](https://github.com/OpticMystic/XZ-Mods/releases/download/v0.2.1/XZ.Mods_0.2.1_x64-setup.exe) | [Portable ZIP](https://github.com/OpticMystic/XZ-Mods/releases/download/v0.2.1/XZ-Mods-Builder-preview-win64.zip) | [Mac downloads](https://github.com/OpticMystic/XZ-Mods/releases/tag/v0.2.1) | [Matching source](https://github.com/OpticMystic/XZ-Mods/releases/download/v0.2.1/XZ-Mods-Builder-preview-source.zip)

- Prepare a new USB, update an existing loader with a backup, restore a loader,
  and edit saved controller settings.
- Choose 24 controller themes, eight-pad stem shortcuts and two Beat Jump pages.
- Browse the tracks your DJ software exported to the USB, generate stems with Open-Unmix HQ or Vocal
  focus, import grouped instrument stems, or prepare selected tracks as a batch.
- Read new OverCue FLAC pages and existing zlib pages. Generate and Import write
  FLAC and verify all seven playback mixes while preserving the original track.
- Display layered stem waveforms and prepare backed-up 3-band waveform colours.
- Open Beat Arcade and the real-waveform Wave Rider game from MODS > Extras >
  Games. The XZ still starts on the DJ screen.
- Download and prepare Doom shareware, Chex Quest and Freedoom data from their own
  distributions. Installing
  XZ Mods on a USB includes them; leave any out with Change games before you write.
  Commercial IWADs must come from the user.
- On Windows, install signed app updates from Updates > App updates. Mac versions
  are downloaded from the release page.

Apple Silicon supports generation with the current models. Intel Macs support
stem imports and the USB, settings, waveform and game tools. The Mac packages
are ad-hoc signed and are not notarized. See [the Mac instructions](docs/USER-GUIDE.md#install-the-mac-utility).

XZ Mods is experimental. Test it with your own tracks before a set, and keep a
known working USB. Long two-deck sessions and phase alignment on real songs are
still being tested. See [the changelog](CHANGELOG.md).

## Repositories

- This app: https://github.com/OpticMystic/XZ-Mods
- Toolkit (the loader builder and the XZ Mods code that runs on the player):
  https://github.com/OpticMystic/xdj-xz-toolkit

Clone both side by side so the app finds the toolkit automatically:

```powershell
git clone https://github.com/OpticMystic/XZ-Mods
git clone https://github.com/OpticMystic/xdj-xz-toolkit
```

or point the resource builder at any toolkit checkout:

```powershell
$env:XZ_TOOLKIT_DIR = "C:\path\to\xdj-xz-toolkit"
```

## Earlier release: 0.1.5

The [Windows release](https://github.com/OpticMystic/XZ-Mods/releases/tag/v0.1.5)
is available for download. Extract the ZIP and run `XZ Mods.exe` with its `resources` folder
beside it. Windows requires WebView2. VJ.Tools and a developer Python
installation are not required.

Plug in a USB stick and choose **Prepare USB → Choose USB and prepare loader**.
The app gets and checks the files it needs, then writes and checks `autoexec.bin`
in the USB root. It never formats the drive or replaces an existing loader.
Checked files are kept for later builds. A local-file option and a staging folder
remain available under Advanced options.

This update includes two taller stem rows, horizontal volume gestures,
independent deck pads, A-D/E-H banks, corrected pad brightness and colors,
twelve display styles and XZ Mods loading artwork. It keeps OverCue stem
playback. See [the changelog](CHANGELOG.md) for what was tested.

## Use prepared OverCue tracks

Keep the matching exported `Contents` and OverCue `CDJMODS` folders on the same
USB. In **Stems**, choose **Check OverCue track**, then select the original
track inside `Contents`. The builder checks source identity and every compressed
audio page using the same decoder as the player. It does not change the USB.

Supported prepared format: the open OverCue format (`overcue-index/1` with
`overcue-stems/4` 96 kHz stems or `overcue-stems/5` 44.1 kHz stems). Both the four-file
stems from OverCue Desktop 2.2.26 and later and older seven-file stems play: the player
mixes every pair from the vocal, drums and harmonics files, as OverCue firmware 0.13.1
does. The source track must match the one the stems were made from. Other formats are
refused.

**Prepare 44.1 kHz stems in OverCue for the XZ.** In OverCue Desktop's Settings, choose
the 44.1 kHz FLAC stems (labelled **CDJ-2000NXS2** since OverCue Desktop 2.2.34). The XZ
plays at 44.1 kHz, so they need no conversion on the player, are ready in memory sooner
and take less space. OverCue's default 96 kHz stems still play, more slowly to prepare
on the player. The XZ does not read OverCue's 44.1 kHz WAV stems. Keep 96 kHz for a USB
you also play on players running OverCue: they play 44.1 kHz stem tracks without stems.

[OverCue](https://overcue.gg/) is the recommended way to prepare stems.
XZ Mods also includes a beta stem builder. Its separation and aligned-stem import
workflows write the [open OverCue format](https://github.com/OverCue-gg/overcue-stems-format)
under `CDJMODS` and never replace stems OverCue made. They write 44.1 kHz stems, the
XDJ-XZ's own rate; choose **XDJ-XZ and OverCue players** for a USB you also play on
players running OverCue, and they write 96 kHz stems instead. The source must be a
WAV, AIFF, FLAC, MP3 or AAC (M4A) track that your DJ software already exported to the
USB's `Contents` folder. Separation runs on the CPU. The beta is not hardware-qualified,
so check playback alignment on the player.

## Stem controls

XZ Mods shows two taller rows, one below each deck's waveform, with Vocals,
Harmonics, Drums and Bypass. Tap to mute and drag horizontally to adjust volume.
Split rows, clean audio and bright pads were checked on the player. After
release, the owner prepared a USB with 0.1.5 and started the XDJ-XZ with MODS
running. Long two-deck sessions, pads, loops and focus are still being tested. To update
an older USB, back up and remove its existing `autoexec.bin` before preparing it
with 0.1.5; updating source alone does not update a USB stick.

Read the [user guide with actual hardware screenshots](docs/USER-GUIDE.md) for
USB preparation, pad assignments, the controller display themes,
recovery and [related community projects](docs/USER-GUIDE.md#related-projects).
The public website is [vj.tools/xz-mods](https://www.vj.tools/xz-mods).

In MODS > Controls, choose whether stems use hot cues A-D or E-H. The selected
bank maps its first three pads to Vocals, Harmonics and Drums, followed by
bypass. The other bank keeps its normal hot cues.

The top-left VJ.Tools button appears only while the MODS VJ.TOOLS CONNECTION setting
is enabled and the VJ.Tools network connection is live. Exit VJ returns to
the play screen. The VJ.Tools settings remain in MODS when offline, and view
choice is retained when the settings USB is writable.

## Release status

The app, the backend and the portable package are complete. The owner confirmed
USB preparation and starting the XDJ-XZ with 0.1.5. Selectable pad banks, long
two-deck sessions, loops, focus and the stem model matrix still need testing. A
file check does not prove playback alignment.

Nothing from the player's maker is part of the XZ Mods download. The app gets and
checks the files it needs while it prepares the loader, or uses a firmware 1.26
file you choose under Advanced options (see `BUILDING.md`). Other firmware
versions are refused, and the app does not claim to support them.

Feature controls follow one rule: unused-input additions are available without
an enable switch; changes to normal controls retain their MODS setting.
SHIFT shortcuts use otherwise unused standalone combinations and need no enable,
even when their action changes audio. SHIFT + BEAT JUMP page 2 works with page-1
custom jumps off. Old disabled shortcut and information settings are ignored. See the
[feature-toggle audit](docs/feature-toggle-audit.md) for the complete inventory.
