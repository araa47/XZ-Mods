# Touch preview in Browse: can a track play in the headphones only?

Question: hold a row's preview in MODERN Browse, hear that track in the headphones but not on the master, let go, and it
stops, as on a CDJ-3000. Decks 1 to 4 must keep playing.

**No. The XDJ-XZ's mixer has no input that goes to the headphones only.** Everything the main CPU or a USB host can
send ends up in one of the four mixer channels, or on the master. Nothing was implemented.

Read from code and firmware 1.26 on 2026-12-27. Nobody checked it on a player; see "Check on a player".

## What exists today

| Name | What it is |
|---|---|
| `XZ_UI_PREVIEW` (`mods/ui/ui.h:44`) | A capability bit for a hot-cue preview on a MODS page. Nothing provides it: `XZ_DECK_ENGINES_RUN` is 0 (`mods/ui/deck_caps.c:23`), so `docs/feature-toggle-audit.md:50` is still right. |
| `browse_preview` (`mods/settings.h:67`), the PREVIEW tile in Browse | A saved display choice: shows a waveform column (`mods/shell/shell_browse.c:574`). No audio. |
| `XZ_UI_PREVIEW_LOADING` and so on (`mods/ui/ui.h:159`) | The state of a DJ logo picture. No audio. |

(`mods/` is `source/xdj-xz-toolkit/mods/`.)

## Ways into the mixer

The player's CPU does not mix. A separate board does: an SH-2A controller with a TI D810 DSP. Its program is
`images/MIXER.bin` in the stock update (SHA-256 `b748b926eeab2464a92a61f15a5d399c106f2c551d332596bca1eba47080ce94`).

### 1. The internal sound card: decks 1 and 2 only

Pioneer's kernel source, `sound/soc/imx/imx-ssi-d810.c:168-190`, has two links, "Deck1Out & DummyInput" and "Deck2Out &
RecInput". Each is stereo (`sound/soc/codecs/d810.c:97-108`, `channels_max = 2`). There is no third output to open, and
audio added to one of these is audio on that deck's channel.

### 2. The USB loopback cable: 12 channels, none for the headphones

The mods already send 12 channels of 24 bits in each frame (`mods/audio/usb_transport/usb_transport.c:42`, 36 bytes). They
fill 5 to 8 (`:317`, decks 3 and 4) and leave the rest silent (`:357`). Channels 9 to 12 are free, so 11/12 looked like the
way in. Public statements about that pair disagree:

| USB pair | Pioneer DJ staff | One user's listening test (2026-12-20) |
|---|---|---|
| 1/2, 3/4, 5/6, 7/8 | CH1, CH2, CH3, CH4 | the same |
| 9/10 | master | master |
| 11/12 | "non-usable FX return" | headphones |

Staff also say of a rekordbox preview: "There are no outputs dedicated to the preview function, and this is not something
that can be addressed through any fix, patch, or update."

The DSP program agrees with Pioneer. `MIXER.bin` holds it at 0x180000 as a TI boot script that gives each section its
address, so it can be unpacked and disassembled. Addresses below are the DSP's.

- **Reception.** USB audio arrives on two lines of 8 slots. The DMA setup at `0x118192d0` puts them at `0x11801B40`
  (line A) and 0x2C0 bytes later (line B), 22 frames at a time, with a second copy at `0x118020C0`.
- **Line A** is read by the channel input stage at `0x11812ed0`. It runs for four channels only (`0x118136cc`) and takes
  slots 2n and 2n+1 for channel n: USB 1 to 8.
- **Line B** has one reader in the program, `0x1181c154`, and it takes only the second pair (`0x11801E08`): USB 11/12. It
  fades the pair in or out and stores it at `0x11802F30` and `0x11802F88`.
- **Those two buffers have one user**, `0x1181c46c`. It works only for a channel number below 4 (`0x1181c474`) and
  cross-fades the pair into that channel's own buffer (`0x11832110`, `0x118323D0`) until it has replaced the channel's
  sound (`0x1181c5a4`, `0x1181c690`). This is an effect return. The switch and the channel number (`0x11800AE0`,
  `0x11800AE2`) come from the controller.

So a preview on 11/12 would be silent while the return is off. With it on, it would **cut the track on that channel and go
to the master** with the fader up. That is worse than no preview.

This also explains the listening test: a return into a channel whose CUE is lit and whose fader is down is heard in the
headphones only. That is a likely explanation, not a proven one.

### 3. Asking the mixer to do it

The main CPU's message to the controller (`ui::MixerCpuCom::assemble`, 0x25c98c in the player) fills nine bytes (offsets 221
to 229) from the player's state. The class has setters for beat and tempo information, the Serato mixer input, port state
and a test pattern, and none for a headphone or cue route. A new route needs a changed `MIXER.bin` flashed to the mixer
board. That is outside what the mods do: they live in RAM, and a bad flash leaves the unit without a mixer.

### How sure

- The internal links and the DSP's buffers and their users: read directly. A search for every constant and stored pointer into the USB
  buffers found no other reader. An address worked out in an unusual way could still escape it.
- That line B's second pair is USB 11/12 and not 9/10: inferred. The controller code that fills the slots was not traced,
  and the path of 9/10 to the master was not found. Either way the pair ends in a mixer channel.

## What can be done instead

Use a free mixer channel. This is also Pioneer's advice for rekordbox. The preview plays through deck 3 or 4 while that
deck is empty, and the DJ hears it by lighting CUE on CH3 or CH4 with the fader down.

- **It is not headphones only.** The fader and CUE are the DJ's. The mods cannot press either.
- **A guard is possible.** Stock knows which channels are on air (`UiGetMixerOnAir4ch`, 0xc87bc, four channels). The mods
  could refuse a preview on a channel that is on air and stop one the moment its fader opens. That leaves a short moment on
  the master, about the 33 ms of audio already in the USB queue plus the time the report takes. Whether the report follows
  the CH3/CH4 faders has not been checked.
- **It needs** the loopback cable, the channel's input switch on USB, and an empty deck 3 or 4. With four decks in use
  there is no preview.
- **It saves little** over loading the track to deck 3 and lighting its CUE, which works today.

It was not built, because it breaks the one rule that matters here: never on the master. If it is wanted with that limit,
it needs its own decision and a clear name, such as PREVIEW ON CH3, rather than touch preview.

## Check on a player

Two minutes, a computer, no mod needed. It can prove this page wrong.

1. Connect a computer to the rear USB-B socket and install Pioneer's XDJ-XZ driver. Unplug the loopback cable.
2. All channel faders down, every CUE button off, BEAT FX off, HEADPHONES MIX in the middle, speakers low.
3. Play a tone to outputs 11/12 only.
   - Silence in the headphones: this page is right.
   - A tone in the headphones: go on, there may be a route after all.
4. Raise each channel fader in turn, then select each channel in BEAT FX and switch it on. If the tone ever reaches the
   master level meter, the pair is an effect return and must not carry a preview.

Only a tone in the headphones at step 3 and never on the master at step 4 reopens this. The work is then small: a third
queue in `usb_transport.c` at channels 11/12, a decoding worker of its own, and a hold gesture on the PREVIEW column.

## Sources

- Pioneer DJ staff: [XDJ-XZ as audio interface](https://forums.pioneerdj.com/hc/en-us/community/posts/900001381983-XDJ-XZ-as-audio-interface-for-Ableton-Live-Any-chance-of-some-help) (2020-08-13),
  [XDJ-XZ soundcard audio](https://forums.pioneerdj.com/hc/en-us/community/posts/900002095326-XDJ-XZ-Soundcard-Audio) (2021-02-26),
  [preview not coming through headphones](https://forums.pioneerdj.com/hc/en-us/community/posts/360061632231-XDJ-XZ-preview-not-coming-through-headphones) (2020-04-29 to 2020-05-05).
- The listening test: [DJ-MIDI-Studio pull request 709](https://github.com/guillain/DJ-MIDI-Studio/pull/709).
- Kernel: Pioneer DJ's published GPL source for the XDJ-XZ, linux-3.0.101.
