---
name: xz-mods-hil
description: Run the XZ Mods end-to-end test on a real XDJ-XZ over the developer bridge, read its result, and leave the unit clean. Use before a release, after a change to decks, stems, BROWSE, MASTER REC or the loader, or when somebody asks whether a build works on the unit.
---

# XZ Mods hardware-in-the-loop test

One command drives a real XDJ-XZ through every major feature and prints PASS, FAIL or SKIP for each. Commands of the
bridge itself: [DEV-BRIDGE.md](DEV-BRIDGE.md).

## Before you start

1. **One user at a time.** There is one unit. Ask whoever coordinates it for the unit, and wait for a yes. Give it back
   with a message when you are done. The suite refuses to start while a deck plays or MASTER REC records.
2. **It makes sound.** Four decks play for seconds at a time. Ask about the volume, and about the hour.
3. **Never touch the lights at night.** Do not start, message or restart anything that drives lights. Check that no
   program which follows the decks and drives lights is running: it would react to every PLAY. The suite itself sends
   nothing to lights.
4. **The token is a secret.** Pass its path with `--token-file`. Never print it, paste it or commit it.
5. **Go easy on the track database.** Do not query it over Pro DJ Link while the suite runs, and do not loop over menu
   queries. It has crashed under that. The suite browses through the mods' own library reader.

## What the unit needs

| Need | For | Without it |
|---|---|---|
| Player started from a stick with `VJTOOLS/dev-bridge.token`, same network | everything | exit code 3 |
| Interface in English | `browse-playlists` | FAIL that says so |
| Loopback cable for DECK 3/4 | `usb-hub`, `qa-format-matrix`, `classic-align` | SKIP; `master-rec-dsp` records two decks |
| Playlist `QA-FORMAT-MATRIX` on the start stick, first in PLAYLIST (`--matrix-row`) | `qa-format-matrix`, `sfs-load-lock`, `master-rec-dsp` | FAIL or SKIP |
| A stick with more than 71 playlists | `browse-playlists` | SKIP |
| A USB hub with two or more sticks | `usb-hub` | SKIP |
| Channel faders up | `master-rec-dsp` | FAIL, silent recording |

`QA-FORMAT-MATRIX` holds ten tracks, at least a minute long: FLAC, AAC-LC (`.m4a`), MP3, WAV and AIFF, one of each with
prepared stems and one without. With `NOSTEM` or `QAnn…STEMS` in the file name the suite also checks that the stems it finds
are the ones it should find.

## Run it

```
export XZ_HOST=192.168.1.40
python3 tools/xz_hil_suite.py --token-file PATH --out-dir OUT --leave-locked --strict --ota-file libxz-mods-development.so
```

- `--ota-file` reloads that build live and tests it. A library lives in RAM and is gone after a power cycle; an
  `autoexec.bin` replaces the one on the stick. Leave it out to test what runs now: `ota-reload` then only looks at the
  last reload, and `browse-sidebar` is not the first tap after a start.
- `--strict` makes a skipped check count as failed. Use it on a unit that has everything in the table.
- `--only NAME,NAME` runs some checks, `--quick` half of the format matrix. `leave-clean` runs after any of them.
- Start it in the background and wait for it to end. Do not use the bridge meanwhile: it takes one client.

## What PASS means

| Check | PASS |
|---|---|
| `self-test` | A wrong token is refused. The interface thread answers, the stock key path is firmware 1.26's, screen and session log can be read |
| `ota-reload` | The new player runs, the sticks are back, and DECK 3/4 come back without unplugging or a power cycle |
| `browse-sidebar` | Three touches in MODERN's side bar, the first right after BROWSE, each open the entry that was touched |
| `browse-playlists` | All playlists scroll into view with text in every row, the last one opens, BACK returns to it, and ADD TO PLAYLIST scrolls past number 71 to the end |
| `usb-hub` | Each stick, also each one on a hub, shows its own list, and a track from it plays on DECK 3 or 4 |
| `qa-format-matrix` | 40 loads: ten kinds of file on four decks. Each load finishes, the clock runs at the right speed, stems mix with no late block, and NO STEMS shows only where there are none |
| `browse-key-filter` | The rows lit green are exactly the ones TRACK FILTER keeps for MATCH MASTER KEY, and the filter clears |
| `sfs-load-lock` | LOAD LOCK on, DECK 1 playing: two TRACK SEARCH taps and four fast turns each load a track in the right direction and play on. A plain LOAD is refused |
| `classic-align` | Four synced decks: DECK 3/4 within 3 ms of the master, bar marks of CLASSIC's four lanes equally spaced and within 1.5 px of the beat |
| `master-rec-dsp` | Four decks into MASTER REC: 0 repeats, 0 holes, 0 clicks, no late stem block |
| `screenshot` | The PLAY screen as an 800 x 480 PNG |
| `leave-clean` | `busy=false`, recorder off, LOAD LOCK, interface, DECK VIEW and waveform look as found |

The gate is passed when the last line says `RESULT: PASS`, the exit code is 0 and nothing was skipped. One green run is
enough for a change; before a release run it three times, because the faults it looks for can be rare.

Exit codes: 0 passed, 1 a check failed, 2 wrong use or the unit is in use, 3 no connection.

## When a check fails

Each run makes a folder with its date and time in `OUT`; its path is the last line printed. It holds `report.txt`,
`report.json`, the screenshots and the recording. For a failed check it also has `fail-<check>.png`,
`fail-<check>-mods-log.txt` and `fail-<check>-session.txt`, taken at that moment.

- Read the detail and look at the picture before you run it again. Keep the folder: a rare fault may not come back.
- **"is stuck in load state 7/14"**: see [Known fault](#known-fault). PLAY, CUE or another LOAD do not free the deck. Restart
  the player: run `ota-reload` with the library that runs now. It takes about a minute. Say in your report that you did.
- **"interface thread" or no connection for more than two minutes**: the unit needs a person and a power cycle. Say so. Do not
  keep trying.
- A failure of the suite itself is a bug too. Fix it here, with a test in `tools/test_xz_hil_suite.py`.

## Known fault

Seen on a unit on 2026-12-28, five times in roughly 450 loads: DECK 1 or DECK 2 stays in stock's load state 7/14 after
a LOAD, with `---.-` and no waveform, until the player restarts. LOAD LOCK is not the reason: a LOAD with it off hung
as well. Each time it was the same MP3 with stems, on a paused deck, right after another load, with all four decks
filled. The same MP3 loaded well about a hundred times, so it is a race. It stopped two of the first three full runs
of this suite, both in `master-rec-dsp`.

What is known: the deck's reader opened the MP3 (`PcmReader::load` returned success), the mods' audio side went on,
but stock never announced the track (`ui::Player::notifyLoadResult`, 0x27c770, then message 0x7d2 to
`Total_MainLoadMessageProc`, 0xbe400), and that state has no time limit. After one of them the reader did not take up
the next file either, so the load seems to hang between the two.

What is not known: where it hangs, and whether stock or the mods cause it. The sequence that failed (DECK 1 LOAD, a
jump, then this MP3 on DECK 2) hung in 1 of 22 rounds with the stem engine on and 0 of 21 with it off, which decides
nothing. The MP3-only step there, `common::FileReadMp3::analyze` (0x2e2f0) with its VBR table, is the first place to
look. The bridge cannot show thread stacks; a debug build that logs entry and exit of that step and of
`playengine::Player::eventLoadFile` would settle it.

## Leave it clean and hand it back

1. Check that `leave-clean` says PASS. It runs also after a failure.
2. Not undone: other tracks are loaded, and MASTER REC left one recording on the stick for each run.
3. Report: the table from `report.txt`, where the folder is, which build ran, each new fault with its cause or the words "cause not
   known", and any restart you had to do.
4. Tell the coordinator that the unit is free.
