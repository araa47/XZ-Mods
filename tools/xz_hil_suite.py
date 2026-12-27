#!/usr/bin/env python3
"""One-command hardware-in-the-loop (HIL) gate for an XDJ-XZ, over the opt-in developer bridge (docs/DEV-BRIDGE.md).

    export XZ_HOST=192.168.1.40
    python3 tools/xz_hil_suite.py --out-dir /tmp/xz-hil                     # everything but the live reload
    python3 tools/xz_hil_suite.py --ota-file libxz-mods-development.so      # everything, live reload included
    python3 tools/xz_hil_suite.py --only sfs-load-lock,leave-clean
    python3 tools/xz_hil_suite.py --list

What it checks, in this order (docs/HIL-SKILL.md says what each PASS means and what the sticks must hold):
  self-test          wrong token refused, interface thread, key guards, screen, logs, recordings
  ota-reload         live reload of --ota-file and DECK 3/4 coming back; without a file, the last reload's result
  browse-sidebar     MODERN: the first and later taps in the side bar open the row that was touched
  browse-playlists   MODERN: a stick with more than 71 playlists shows all of them, also in ADD TO PLAYLIST
  usb-hub            MODERN: every stick on a USB hub can be browsed and played on DECK 3/4
  qa-format-matrix   FLAC / AAC / MP3 / WAV / AIFF, with and without stems, each on all four decks
  browse-key-filter  MODERN: green rows are exactly the ones TRACK FILTER keeps for MATCH MASTER KEY
  sfs-load-lock      TRACK SEARCH and Super Fast Search on a playing deck with LOAD LOCK on
  classic-align      four synced decks: beat phase, and the bar marks of CLASSIC's four lanes
  master-rec-dsp     MASTER REC of four playing decks: no repeat, hole or click
  screenshot         800 x 480 screen as PNG
  leave-clean        always runs: decks paused, recorder off, settings as they were found

Standard library only. It drives a real player: nobody else may use the unit meanwhile, and the decks make sound.
It never writes to a playlist, a tag or a cue, and never switches LOAD LOCK off. MASTER REC leaves one recording.

Exit codes: 0 all passed, 1 a check failed, 2 wrong use or the unit is in use, 3 no connection.
"""
from __future__ import annotations

import argparse
import array
import contextlib
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import re
import struct
import sys
import time

HERE = Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location('xz_hw_test', HERE / 'xz_hw_test.py')
hw = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(hw)

REC_MAGIC = 0x52454321
UTIL_LOAD_LOCK = 0
LOADED = 18                       # stock's load state of a deck that holds a track (0x222b11c records, op 29)
PLAYING, NOT_ALLOWED = 2, -13
PLAY, BROWSE, SOURCE = 0, 1, 8                                      # enum xz_shell_screen
CAT_TRACK, CAT_PLAYLIST = 2, 8                                                 # enum xz_shell_browse_category
KEY_BROWSE, KEY_BACK, KEY_PUSH, KEY_TURN = 1, 2, 3, 4                          # bench op 21
KEY_MENU = 0x20b
WAVE_STEMS = 3
LAYOUT_3124 = 2
MATRIX = 'QA-FORMAT-MATRIX'
FORMATS = {'.flac': 'FLAC', '.m4a': 'AAC', '.aac': 'AAC', '.mp3': 'MP3', '.wav': 'WAV', '.aif': 'AIFF', '.aiff': 'AIFF'}
OLD_PLAYLIST_LIMIT = 71

# MODERN's geometry (mods/shell/shell_browse.c, shell_source.c) and colours (ui/theme_flagship.h, shell_internal.h).
RAIL_W, RAIL_Y, RAIL_ITEM, RAIL_SLOTS = 64, 44, 47, 8
LIST_Y, ROW_H, ROWS = 80, 38, 9
PANEL_X, PANEL_Y, PANEL_ROW, PANEL_ROWS = 536, 80, 34, 10
FILTER_TILE = (491, 18)
FILTER_BPM, FILTER_KEY = ((PANEL_X + 60, PANEL_Y + row * PANEL_ROW + 17) for row in (1, 3))    # heads are rows 0 and 2
HUB_X, HUB_Y, HUB_ROW, HUB_ROWS = 103, 92, 48, 6
STEM_ROW_Y = {2: 90, 0: 168, 1: 246, 3: 324}                                   # DECK VIEW 3-1-2-4
LANE_Y = {2: 26, 0: 104, 1: 182, 3: 260}
LANE_H, VOCAL_X = 78, 195


def rgb(value: int) -> int:
    """0xRRGGBB as the screen's RGB565 word."""
    return (value >> 19 & 31) << 11 | (value >> 10 & 63) << 5 | (value >> 3 & 31)


BLUE, RAIL_SELECTED = rgb(0x095694), rgb(0x646465)
KEY_GREEN = 0x52d794
KEY_ROW = rgb(sum((KEY_GREEN >> s & 255) * 70 // 256 << s for s in (0, 8, 16)))    # xz_blend(black, green, 70)


class Failed(AssertionError):
    """The unit did something wrong."""


class Skipped(Exception):
    """The unit or its sticks lack what this check needs."""


def need(condition, message: str):
    if not condition:
        raise Failed(message)
    return condition


# ---------------------------------------------------------------- reading the screen

class Picture:
    def __init__(self, pixels: bytes):
        self.raw = pixels
        self.words = array.array('H')
        self.words.frombytes(pixels)
        if sys.byteorder == 'big':
            self.words.byteswap()

    def at(self, x: int, y: int) -> int:
        return self.words[y * hw.WIDTH + x]

    def row(self, x: int, y: int, w: int):
        return self.words[y * hw.WIDTH + x:y * hw.WIDTH + x + w]

    def box(self, x: int, y: int, w: int, h: int) -> list:
        return [v for j in range(y, y + h) for v in self.row(x, j, w)]

    def colours(self) -> int:
        return len(set(self.words))

    def ink(self, x: int, y: int, w: int, h: int, least: int = 40) -> frozenset:
        """The bright pixels of a box (green of 0..63 at least `least`): its text and icons, whatever lies behind."""
        return frozenset((i, j) for j in range(h) for i, v in enumerate(self.row(x, y + j, w)) if (v >> 5 & 63) >= least)

    def find(self, name: str, x: int, y: int, w: int, h: int) -> float:
        """How well the best place in a box matches a known caption, 0..1."""
        tw, rows, least = CAPTIONS[name]
        want = [(i, j) for j, bits in enumerate(rows) for i in range(tw) if bits >> i & 1]
        ink = self.ink(x, y, w, h, least)
        best = 0.0
        for oy in range(h - len(rows) + 1):
            for ox in range(w - tw + 1):
                if sum((i + ox, j + oy) in ink for i, j in want[::7]) * 7 < len(want) * .6:
                    continue
                hit = sum((i + ox, j + oy) in ink for i, j in want)
                extra = sum((i + ox, j + oy) in ink for j in range(len(rows)) for i in range(tw)) - hit
                best = max(best, hit / (len(want) + extra))
        return best


def same_ink(a: frozenset, b: frozenset) -> float:
    return len(a & b) / len(a | b) if a or b else 1.0


# Captions as MODERN draws them in English: width, one bit mask a row (bit 0 left), green level that counts as ink.
CAPTIONS: dict = {
    'NO STEMS': (45, (
        0xc45f7c60711, 0x124c11890493, 0x26c10010893, 0x23410010895, 0xc1470060895, 0x108410080895, 0x100410080899,
        0x128410090499, 0xc05f0060711,), 26),
    'ADD TO PLAYLIST': (137, (
        0x1fe1e0c0370c1c0063f807c3fc03f87f070, 0x1fe3f8c0330c1c0067f80fe3fc07f8ff070,
        0x30618c033181e006e180c70600e19c3078, 0x30618c031981e006c181830600c1983078,
        0x30018c031b036006c181830600c19830d8, 0x30030c030f036006e181830600c19830d8,
        0x300e0c030f0330067f81830600c19830cc, 0x303c0c03060630063f81830600c198318c,
        0x30700c03060630060181830600c198318c, 0x30600c03060630060181830600c198318c,
        0x30618c030607f8060181830600c19831fe, 0x30618c03060ff8060180c70600e19c33fe,
        0x307f0cff060c19fe0180fe06007f8ff306, 0x301e0cff060c1dfe01807c06003f87f307,), 40),
}


def bar_marks(picture: Picture, y0: int, y1: int, x0: int = 190, x1: int = 664) -> list:
    """The red bar marks along the edge of one CLASSIC lane, as x positions. The playhead in the middle is left out."""
    best = []
    for y in range(y0, y1):
        row = picture.row(0, y, hw.WIDTH)
        xs = [i for i in range(x0, x1) if row[i] >> 11 >= 24 and (row[i] >> 5 & 63) <= 16 and row[i] & 31 <= 8]
        xs = [i for i in xs if i - 1 not in xs and not 396 <= i <= 404]
        if len(best) < len(xs) <= 9:
            best = xs
    return best


# CLASSIC's four lanes, top to bottom DECK 3, 1, 2, 4: rows above and below the waveform that hold the bar marks.
CLASSIC_LANES = {2: ((20, 30), (69, 79)), 0: ((88, 98), (138, 148)), 1: ((156, 166), (206, 216)), 3: ((224, 234), (274, 284))}


def lane_grid(marks: list):
    """(spacing, phase) of evenly spaced marks, or None when they are not evenly spaced."""
    if len(marks) < 4:
        return None
    gaps = sorted(b - a for a, b in zip(marks, marks[1:]))
    guess = gaps[len(gaps) // 2]
    if guess < 20:
        return None
    steps = [round((m - marks[0]) / guess) for m in marks]
    n, sx, sy = len(marks), sum(steps), sum(marks)
    sxx, sxy = sum(s * s for s in steps), sum(s * m for s, m in zip(steps, marks))
    if n * sxx == sx * sx:
        return None
    spacing = (n * sxy - sx * sy) / (n * sxx - sx * sx)
    start = (sy - spacing * sx) / n
    if max(abs(start + spacing * s - m) for s, m in zip(steps, marks)) > 3:
        return None
    return spacing, (start - 400) % spacing


def lane_errors(offsets: list) -> tuple:
    """(drift, errors) of the four lanes' beat offsets, top to bottom, in px.

    The capture reads the screen from the top while the waveforms run to the left, so each lane down is a little further
    left. That even drift is the camera's. What is left is how far a lane really is off."""
    n = len(offsets)
    mean_i, mean = (n - 1) / 2, sum(offsets) / n
    drift = sum((i - mean_i) * (o - mean) for i, o in enumerate(offsets)) / sum((i - mean_i) ** 2 for i in range(n))
    return drift, [o - mean - drift * (i - mean_i) for i, o in enumerate(offsets)]


# ---------------------------------------------------------------- driving the unit

class Unit:
    """The bridge plus what every check shares: retries, waits, MODERN's browser, loads, and what to put back."""

    def __init__(self, bridge, args):
        self.bridge, self.args = bridge, args
        self.out = Path(args.out_dir) / time.strftime('%Y%m%d-%H%M%S')
        self.found: dict = {}       # settings as they were
        self.matrix: list | None = None
        self.notes: list = []

    # -- requests

    def op(self, number: int, deck: int = 4, *a, tries: int = 60):
        """A bench operation. The player takes it with a try-lock, so "try again" and "busy" are waited out."""
        for left in range(tries, 0, -1):
            try:
                return self.bridge.op(number, deck, *a)
            except hw.Refused as err:
                if err.status not in (-11, -16) or left == 1:
                    raise
                time.sleep(.05)
        raise AssertionError('unreachable')

    def status(self) -> dict:
        """The status, with the runtime's part: that one is missing now and then while its lock is taken."""
        for _ in range(40):
            s = self.bridge.status()
            r = s.get('runtime')
            if r and 'tracks' in (r.get('browser') or {}):
                return s
            time.sleep(.1)
        raise Failed('the runtime status stayed away for 4 s')

    def runtime(self) -> dict:
        return self.status()['runtime']

    def sleep(self, seconds: float):
        """Waits without letting the bridge close an idle connection (15 s)."""
        end = time.monotonic() + seconds
        while (left := end - time.monotonic()) > 0:
            time.sleep(min(left, 5))
            if left > 5:
                self.bridge.status()

    def wait(self, what: str, get, timeout: float, step: float = .08):
        """get() until it is true; its value. A refusal counts as "not yet"."""
        end, last = time.monotonic() + timeout, None
        while True:
            try:
                last = get()
                if last:
                    return last
            except hw.Refused as err:
                last = err
            if time.monotonic() >= end:
                raise Failed(f'{what}: not within {timeout:g} s' + (f' ({last})' if last else ''))
            time.sleep(step)

    def picture(self) -> Picture:
        return Picture(self.bridge.screen())

    def save(self, name: str, picture: Picture | None = None) -> str:
        path = self.out / name
        path.write_bytes(hw.png((picture or self.picture()).raw))
        return str(path)

    def press(self, name: str, side: int = 0, shift: bool = False):
        code = hw.DECK_KEYS[name] if side else hw.GLOBAL_KEYS[name]
        if shift:
            self.bridge.key(hw.DECK_KEYS['SHIFT'], hw.PRESS, side)
        try:
            self.op(hw.OP_RAW_KEY, 4, code, hw.TAP_KEY, side, 0)
        finally:
            if shift:
                self.bridge.key(hw.DECK_KEYS['SHIFT'], hw.RELEASE, side)

    def tap(self, x: int, y: int):
        self.bridge.tap(x, y)

    # -- settings

    def modern(self) -> bool:
        return bool(self.op(22, 4, UTIL_LOAD_LOCK, -1)[3] & 1)

    def set_modern(self, on: bool):
        if self.modern() != on:
            self.op(13, 4, 4, int(on))
            self.wait(f'INTERFACE {"MODERN" if on else "CLASSIC"}', lambda: self.modern() == on, 5)
            time.sleep(1)

    def load_lock(self) -> int:
        """1 or 0. The -1 matters: without it op 22 writes."""
        state = self.wait('LOAD LOCK read', lambda: (lambda r: r if r[0] == 1 else None)(self.op(22, 4, UTIL_LOAD_LOCK, -1)), 5)
        return state[1]

    def set_load_lock(self, value: int):
        if self.load_lock() != value:
            self.op(22, 4, UTIL_LOAD_LOCK, value)
            self.wait(f'LOAD LOCK {"on" if value else "off"}', lambda: self.load_lock() == value, 4)

    def remember(self):
        look = self.op(9, 4)
        self.found = {'load_lock': self.load_lock(), 'modern': self.modern(), 'layout': look[2], 'wave': look[0],
                      'source': self.runtime()['browser']['source'], 'sides': self.op(34, 4, 0, 0)[:2]}

    # -- the browser (MODERN)

    def screen(self) -> int:
        return self.op(31, 4, 0)[3]

    def list(self) -> tuple:
        """(category, depth, rows) of the list BROWSE shows."""
        return tuple(self.runtime()['browser']['browse_list'][:3])

    def rows(self) -> list:
        """The track ids of the list on screen, in its order."""
        total = self.op(31, 4, 0)[0]
        return [self.op(31, 4, i)[1] for i in range(total)]

    def browse_key(self, key: int, value: int = 0):
        self.op(21, 4, key, value)

    def turn(self, steps: int):
        while steps:
            part = max(-32, min(32, steps))
            self.browse_key(KEY_TURN, part)
            steps -= part
            time.sleep(.06)

    def go(self, screen: int):
        """PLAY or BROWSE, from wherever the player is. BACK leaves panels, SEARCH and SOURCE."""
        for _ in range(12):
            now = self.screen()
            if now == screen:
                return
            self.browse_key(KEY_BROWSE if now in (PLAY, BROWSE) else KEY_BACK)
            time.sleep(.45)
        raise Failed(f'the player stayed on screen {self.screen()}, wanted {screen}')

    def rail_focused(self, picture: Picture | None = None) -> bool:
        """The side bar has the selector: its current entry is blue, not grey."""
        p = picture or self.picture()
        return any(sum(v == BLUE for v in p.row(2, RAIL_Y + s * RAIL_ITEM + 4, 50)) > 40 for s in range(RAIL_SLOTS))

    def open_category(self, category: int):
        """Opens a category's top list with BACK and the selector, and checks which one opened."""
        self.go(BROWSE)
        for _ in range(8):
            if self.rail_focused():
                break
            self.browse_key(KEY_BACK)
            time.sleep(.35)
            if self.screen() != BROWSE:
                self.go(BROWSE)
        for _ in range(4):
            now = self.list()[0]
            if now != category:
                self.turn(category - now)
                time.sleep(.2)
            self.browse_key(KEY_PUSH)
            try:
                self.wait(f'category {category}', lambda: self.list()[:2] == (category, 0), 4)
                time.sleep(.3)
                return
            except Failed:
                self.go(BROWSE)
                while not self.rail_focused():
                    self.browse_key(KEY_BACK)
                    time.sleep(.35)
        raise Failed(f'category {category} did not open (at {self.list()})')

    def choose_source(self, port: int, drive: int | None = None) -> bool:
        """Browses the stick in USB 1 or 2 (drive: which one of a hub, from 0). False when there is no such stick.
        Rows are touched on their left: their right end is EJECT."""
        self.go(BROWSE)
        self.tap(30, 20)
        self.wait('SOURCE screen', lambda: self.screen() == SOURCE, 4)
        time.sleep(.3)
        x = 103 + (port - 1) * 198
        for _ in range(2):
            self.tap(x, 120)
            time.sleep(.6)
            if self.screen() != SOURCE or self.hub_rows():
                break
        rows = self.hub_rows() if self.screen() == SOURCE else 0
        if rows:
            if (drive or 0) >= rows:
                return False
            for _ in range(2):
                self.tap(HUB_X + 110, HUB_Y + (drive or 0) * HUB_ROW + 22)
                time.sleep(.6)
                if self.screen() != SOURCE:
                    break
        elif drive:
            return False
        if self.screen() == SOURCE:
            return False
        self.wait('the stick\'s list', lambda: self.op(31, 4, 0)[0] > 0 or self.list()[2] > 0, 10)
        time.sleep(.3)
        return True

    def panel_open(self) -> bool:
        """A panel lies over the right of the list: its own grey shows between its rows."""
        p = self.picture()
        return sum(p.at(PANEL_X + 3, PANEL_Y + k * PANEL_ROW) == rgb(0x191919) for k in range(1, 9)) >= 6

    def hub_rows(self, picture: Picture | None = None) -> int:
        """How many sticks the open drive list of a hub shows; 0 when it is not open."""
        p = picture or self.picture()
        if sum(v == BLUE for v in p.row(HUB_X, 51, 590)) < 550:
            return 0
        chrome = p.at(HUB_X + 20, HUB_Y + 285)
        return sum(p.at(HUB_X + 44, HUB_Y + i * HUB_ROW + 6) != chrome for i in range(HUB_ROWS))

    def green_rows(self, picture: Picture, count: int) -> list:
        """Of the first rows on screen, which are lit as mixing with the master deck."""
        lit = []
        for i in range(min(count, ROWS)):
            words = picture.row(RAIL_W + 6, LIST_Y + i * ROW_H + 2, 56)
            edge = picture.box(RAIL_W, LIST_Y + i * ROW_H + 4, 3, ROW_H - 8)
            green = rgb(KEY_GREEN)
            lit.append(sum(v == KEY_ROW for v in words) > 40 or sum(v == green for v in edge) > 60)
        return lit

    # -- decks: 0 and 1 are stock's, 2 and 3 the software decks

    def token(self, deck: int) -> int:
        return self.op(9, deck)[0]

    def elapsed(self, deck: int) -> int:
        return self.op(9, deck)[3]

    def stock(self, deck: int) -> dict:
        number, count, play, word = self.op(29, deck, 0)
        return {'play': play, 'load': word & 255, 'sub': word >> 8 & 255}

    def engine(self, deck: int) -> dict:
        r = self.runtime()
        return r['decks'][deck] if deck < 2 else r['software'][deck - 2]

    def settled(self, deck: int, track: int):
        s = self.stock(deck)
        # 6 is "at the cue": the load is over for the player's interface too.
        return s if s['load'] == LOADED and s['play'] not in (0, 1) and self.token(deck) == track else None

    def ask_load(self, deck: int, track: int, port: int):
        before = self.token(deck)
        if deck < 2 and before == track and self.stock(deck)['load'] == LOADED:
            return before, True
        self.op(2, deck, track, port, before)
        return before, False

    def finish_load(self, deck: int, track: int, before: int, same: bool, timeout: float = 12):
        """Waits for the track, then for its stems to be ready or known to be missing."""
        if deck < 2:
            end = time.monotonic() + timeout
            while not self.settled(deck, track):
                if time.monotonic() > end:
                    s = self.stock(deck)
                    raise Failed(f'DECK {deck + 1} is stuck in load state {s["load"]}/{s["sub"]} on track {track}, '
                                 f'{timeout:g} s after the LOAD. Only a restart of the player frees it')
                time.sleep(.05)
        elif not same:
            self.wait(f'DECK {deck + 1} LOAD of {track}',
                      lambda: (lambda r: r[1] == 1 and r[0] != before)(self.op(9, deck)), timeout)

    def stems_known(self, deck: int, timeout: float = 25) -> bool:
        """True: the deck's stems are in RAM and play. False: it has none."""
        def look():
            e = self.engine(deck)
            if e['state'] == 9 and e['prepared']:
                return 'yes'
            if deck < 2:
                return 'no' if e['error'] == 'NO MATCHING PREPARED STEMS' else None
            return 'no' if e['state'] == 4 and not e['prepared'] else None
        return self.wait(f'DECK {deck + 1} stems, or word that there are none', look, timeout, .2) == 'yes'

    def lead(self, deck: int) -> int:
        """How far the deck's stems are decoded ahead of the playhead, in ms."""
        store = self.engine(deck)['store']
        return store['lead_ms'] if deck < 2 else store[3]

    def warm(self, decks: list, timeout: float = 60) -> float:
        """Waits until each deck has 3 s of stems ahead: after a load or a jump the full mix plays until then. The seconds
        it took. The stick serves one deck after another, so with four fresh decks the last one can take half a minute."""
        t = time.monotonic()
        for d in decks:
            self.wait(f'3 s of decoded stems ahead on DECK {d + 1}', lambda d=d: self.lead(d) >= 3000, timeout, .2)
        return time.monotonic() - t

    def load(self, deck: int, track: int, port: int):
        before, same = self.ask_load(deck, track, port)
        self.finish_load(deck, track, before, same)

    def play(self, deck: int, on: bool = True):
        self.op(1, deck, self.token(deck), int(on))

    def seek(self, deck: int, ms: int):
        self.op(3, deck, self.token(deck), ms)

    def pause_all(self):
        """Pauses what plays, and waits until the player says that nothing does."""
        for deck in range(4):
            with contextlib.suppress(hw.Refused):
                if (t := self.token(deck)) > 0 and (deck < 2 or self.op(9, deck)[1]):
                    self.op(1, deck, t, 0)
        self.wait('all decks paused', lambda: not self.bridge.status()['busy'], 6, .2)

    def four(self) -> bool:
        return self.op(9, 2)[2] == 1

    def need_four(self):
        if not self.four():
            raise Skipped('DECK 3/4 have no loopback cable')

    # -- the sticks

    def home(self) -> int:
        """The port of the stick with the matrix playlist: --matrix-usb, else the one the player started from."""
        if self.args.matrix_usb:
            return self.args.matrix_usb
        return 1 if '/usb1/' in (self.status().get('stick') or '') + '/' else 2

    def matrix_tracks(self) -> list:
        """The rows of the QA-FORMAT-MATRIX playlist: [track id]. It is opened by its place in PLAYLIST (--matrix-row)."""
        if self.matrix is None:
            need(self.choose_source(self.home()), f'USB {self.home()} cannot be browsed')
            self.open_category(CAT_PLAYLIST)
            total = self.list()[2]
            if self.args.matrix_row > total:
                raise Skipped(f'USB {self.home()} has {total} playlists, no row {self.args.matrix_row}')
            self.turn(-40)
            self.turn(self.args.matrix_row - 1)
            time.sleep(.2)
            self.browse_key(KEY_PUSH)
            self.wait('the playlist', lambda: self.list()[:2] == (CAT_PLAYLIST, 1), 5)
            time.sleep(.4)
            tracks = [t for t in self.rows() if t]
            if len(tracks) < 2:
                raise Skipped(f'row {self.args.matrix_row} of PLAYLIST holds {len(tracks)} tracks')
            self.matrix = tracks
        return self.matrix

    def open_matrix(self):
        """The matrix playlist on screen, first row highlighted."""
        self.matrix = None
        self.matrix_tracks()


# ---------------------------------------------------------------- the checks

def check_self_test(u: Unit) -> str:
    b = u.bridge
    b.close()
    with hw.Bridge(b.host, b.token[:-1] + ('A' if b.token[-1] != 'A' else 'B'), b.port, b.timeout) as wrong:
        try:
            wrong.status()
        except hw.Refused as err:
            need(err.status == -13 and not err.text, f'a wrong token got {err}')
        else:
            raise Failed('a wrong token was accepted')
    s = u.status()
    need(s['interface_answers'], 'the interface thread does not answer')
    guards = u.op(20, 4)[0]
    need(guards & 1, f'the stock key path is not the one of firmware 1.26 ({guards:#x})')
    colours = u.picture().colours()
    need(colours > 8, f'the screen has {colours} colours')

    class Count:
        total = 0

        def write(self, part):
            self.total += len(part)
    log = Count()
    b.get('session', log)
    need(log.total, 'the session log is empty')
    r = s['runtime']
    return (f"player {s['pid']}, build {r.get('build')} {str(r.get('boot_runtime'))[:8]}, {colours} colours, "
            f"{len(b.files())} recordings, DECK 3/4 {'up' if u.four() else 'down'}")


def check_ota_reload(u: Unit) -> str:
    before = u.status()
    four, path = u.four(), u.args.ota_file
    if not path:
        need(not before.get('reload_running'), 'a reload is still running')
        last = before.get('reload')
        need(not last or last.get('state') == 'ok', f'the last reload ended {last}')
        return ('last reload ok' if last else 'no reload since the start') + '; give --ota-file for a live one'
    kind = hw.IMAGE if path.name.startswith('autoexec') else hw.LIBRARY
    head = path.open('rb').read(20)
    if kind == hw.LIBRARY:
        need(head[:6] == b'\x7fELF\x01\x01' and struct.unpack_from('<HH', head, 16) == (3, 40), f'{path.name} is not an ARM library')
    else:
        need(path.stat().st_size % 512 == 0, f'{path.name} is not whole 512-byte blocks')
    u.pause_all()
    t0 = time.monotonic()
    number = u.bridge.apply(kind, u.bridge.upload(path, kind), force=u.args.force)['reload']
    u.bridge.close()
    end, idle, after = t0 + u.args.ota_wait, 0, None
    while time.monotonic() < end:
        time.sleep(1)
        try:
            s = u.bridge.status()
        except (OSError, hw.Refused):
            continue
        last = s.get('reload') or {}
        idle = idle + 1 if not last and not s.get('reload_running') and s['pid'] == before['pid'] else 0
        need(idle < 5, f'reload {number} never began')
        if last.get('id') == number and last.get('state') != 'running' and not s.get('reload_running'):
            after = s
            break
    need(after, f'reload {number} did not end within {u.args.ota_wait} s')
    need(after['reload']['state'] == 'ok', f"reload {number}: {after['reload']['state']} ({after['reload'].get('detail')})")
    need(after['pid'] != before['pid'], 'the player was not replaced')
    u.wait('the interface after the reload', lambda: u.bridge.status().get('interface_answers'), 20, .3)
    u.wait('the sticks after the reload', lambda: sum(u.runtime()['browser']['tracks']) > 0, 40, .5)
    if four:
        u.wait('DECK 3/4 after the reload', u.four, 30, .3)
    u.fresh = True
    return (f"{time.monotonic() - t0:.0f} s, player {before['pid']} -> {after['pid']}, "
            f"runtime {str(u.runtime().get('boot_runtime'))[:8]}, DECK 3/4 {'back by themselves' if four else 'were down before too'}")


def check_browse_sidebar(u: Unit) -> str:
    """The first tap after BROWSE opened the entry under the finger's place in an unscrolled side bar, not the one drawn."""
    u.go(PLAY)
    u.browse_key(KEY_BROWSE)
    u.wait('BROWSE', lambda: u.screen() == BROWSE, 4)
    u.wait('a list', lambda: u.list()[2] > 0, 15)
    time.sleep(.5)
    opened = []
    for slot in (6, 2, 5):
        before = u.picture()
        y = RAIL_Y + slot * RAIL_ITEM
        if sum(v in (BLUE, RAIL_SELECTED) for v in before.row(2, y + 4, 50)) > 40:
            slot -= 1
            y -= RAIL_ITEM
        label = before.ink(4, y + 4, 50, RAIL_ITEM - 8)
        was = u.list()
        u.tap(RAIL_W // 2, y + RAIL_ITEM // 2)
        u.wait(f'touch {len(opened) + 1} in the side bar', lambda: u.list()[0] != was[0], 5)
        time.sleep(.5)
        after = u.picture()
        lit = sum(v in (BLUE, RAIL_SELECTED) for v in after.row(2, y + 4, 50)) > 40
        likeness = same_ink(label, after.ink(4, y + 4, 50, RAIL_ITEM - 8))
        if not lit or likeness < .75:
            u.save('fail-sidebar-before.png', before)
            u.save('fail-sidebar-after.png', after)
            raise Failed(f'touch {len(opened) + 1}, place {slot + 1} from the top, opened another entry: category {u.list()[0]} '
                         f'(entry lit: {lit}, label alike {likeness:.2f}); see fail-sidebar-*.png')
        opened.append(u.list()[0])
    return f"3 of 3 touches opened the touched entry ({', '.join(map(str, opened))}); " + \
        ('the first was the first after a player start' if getattr(u, 'fresh', False) else 'no player start before it: give --ota-file')


def rows_drawn(picture: Picture, x: int, y: int, w: int, step: int, count: int) -> int:
    """How many list rows hold text."""
    return sum(len(picture.ink(x, y + i * step + 8, w, step - 14)) > 15 for i in range(count))


def check_browse_playlists(u: Unit) -> str:
    best = None
    for port, drive in ((1, 0), (1, 1), (1, 2), (2, 0), (2, 1), (2, 2)):
        if not u.choose_source(port, drive):
            continue
        u.open_category(CAT_PLAYLIST)
        total = u.list()[2]
        if total > OLD_PLAYLIST_LIMIT:
            best = (port, drive, total)
            break
    if not best:
        raise Skipped(f'no stick has more than {OLD_PLAYLIST_LIMIT} playlists')
    port, drive, total = best

    def full(where: str):
        p = u.wait(f'text in every row {where}', lambda: (lambda p: p if rows_drawn(p, 96, LIST_Y, 500, ROW_H, ROWS) == ROWS else None)(u.picture()), 3, .3)
        return p
    full('at the top')
    u.turn(OLD_PLAYLIST_LIMIT + 9)
    time.sleep(.4)
    full(f'past number {OLD_PLAYLIST_LIMIT}')
    u.turn(total)
    time.sleep(.4)
    end = full('at the end')
    u.browse_key(KEY_PUSH)
    u.wait('the last playlist opened', lambda: u.list()[1] == 1, 5)
    time.sleep(.3)
    u.browse_key(KEY_BACK)
    u.wait('back at the playlists', lambda: u.list()[1] == 0, 5)
    time.sleep(.4)
    back = full('after BACK from the last playlist')
    need(same_ink(end.ink(96, LIST_Y, 500, ROWS * ROW_H), back.ink(96, LIST_Y, 500, ROWS * ROW_H)) > .9,
         'BACK from the last playlist did not return to the same rows')
    u.save('browse-playlists-end.png', back)

    # ADD TO PLAYLIST: looked at only. Nothing is pushed inside it, which would add the track.
    u.open_category(CAT_TRACK)
    if u.rail_focused():
        u.browse_key(KEY_PUSH)
        time.sleep(.3)
    u.bridge.key(KEY_MENU, hw.TAP_KEY, 0)
    time.sleep(.6)
    try:
        u.turn(64)
        time.sleep(.3)
        u.turn(-2)
        time.sleep(.4)
        p = u.picture()
        lines = [i for i in range(PANEL_ROWS) if sum(v == BLUE for v in p.row(PANEL_X + 180, PANEL_Y + i * PANEL_ROW + 4, 60)) > 50]
        if len(lines) != 1 or p.find('ADD TO PLAYLIST', PANEL_X + 4, PANEL_Y + lines[0] * PANEL_ROW + 2, 190, PANEL_ROW - 4) < .8:
            u.save('fail-menu.png', p)
            raise Failed('MENU has no ADD TO PLAYLIST where it should be (the interface must be in English); see fail-menu.png')
        u.browse_key(KEY_PUSH)
        time.sleep(.5)
        p = u.picture()
        need(p.find('ADD TO PLAYLIST', PANEL_X + 4, 46, 220, 32) > .8, 'ADD TO PLAYLIST did not open')

        def body():
            return u.picture().ink(PANEL_X + 2, PANEL_Y, 240, PANEL_ROWS * PANEL_ROW)
        u.turn(OLD_PLAYLIST_LIMIT + 4)
        time.sleep(.4)
        at75 = body()
        u.turn(6)
        time.sleep(.4)
        need(same_ink(at75, body()) < .9, f'ADD TO PLAYLIST ends near number {OLD_PLAYLIST_LIMIT} of {total}')
        u.turn(total)
        time.sleep(.5)
        p = u.picture()
        need(rows_drawn(p, PANEL_X + 8, PANEL_Y, 190, PANEL_ROW, PANEL_ROWS) == PANEL_ROWS, 'ADD TO PLAYLIST has empty rows at its end')
        u.save('browse-add-to-playlist-end.png', p)
    finally:
        for _ in range(2):
            u.browse_key(KEY_BACK)
            time.sleep(.35)
    return f'USB {port}{"ABCDE"[drive]}: {total} playlists, the last one opens, BACK returns to it; ADD TO PLAYLIST scrolls to its end'


def load_chip(u: Unit, deck: int) -> tuple:
    """Where LOAD's chip for a deck is on the touched first row."""
    p = u.picture()
    row = p.row(0, LIST_Y + 6, hw.WIDTH)
    white, at, best = rgb(0xffffff), 0, (0, 0)
    for x in range(RAIL_W, hw.WIDTH + 1):
        if x == hw.WIDTH or row[x] != white:
            best = max(best, (x - at, at))
            at = x + 1
    need(best[0] > 170, 'no LOAD on the touched row')
    order = [2, 0, 1, 3] if u.op(9, 4)[2] == LAYOUT_3124 else [0, 1, 2, 3]
    return best[1] + 56 + 34 * order.index(deck) + 17, LIST_Y + ROW_H // 2


def check_usb_hub(u: Unit) -> str:
    u.need_four()
    sticks = []
    for port in (1, 2):
        drives = []
        for drive in range(HUB_ROWS):
            if not u.choose_source(port, drive):
                break
            drives.append(drive)
            u.open_category(CAT_TRACK)
            total = u.list()[2]
            ids = tuple(u.op(31, 4, i)[1] for i in range(min(total, 5)))
            need(ids and ids[0], f'USB {port}{"ABCDEF"[drive]} lists no track')
            deck = 2 + len(sticks) % 2
            before = u.token(deck)
            if u.op(9, deck)[1]:
                u.op(1, deck, before, 0)
            u.tap(260, LIST_Y + ROW_H // 2)
            time.sleep(.5)
            u.tap(*load_chip(u, deck))
            u.wait(f'DECK {deck + 1} LOAD from USB {port}{"ABCDEF"[drive]}', lambda: (lambda r: r[1] == 1 and r[0] != before)(u.op(9, deck)), 15)
            time.sleep(.4)
            moved = play_together(u, [deck], 1.5, seek=5000)[deck]
            sticks.append((port, drive, total, ids, moved))
            u.save(f'hub-usb{port}{"abcdef"[drive]}.png')
        if len(drives) > 1:
            u.hub = port
    u.choose_source(u.home())
    if not getattr(u, 'hub', 0):
        raise Skipped('no USB hub with two or more sticks')
    need(len({s[2:4] for s in sticks}) == len(sticks), 'two sticks show the same list')
    return ', '.join(f'USB {p}{"ABCDEF"[d] if p == u.hub else ""}: {t} tracks, plays' for p, d, t, _, _ in sticks)


def play_together(u: Unit, decks: list, seconds: float, seek: int | None = None, during=None) -> dict:
    """Plays decks, checks that each one's clock runs at its tempo, pauses them. {deck: speed}."""
    if seek is not None:
        for d in decks:
            u.seek(d, seek)
        time.sleep(.3)
    for d in decks:
        u.play(d)
    try:
        time.sleep(.5)
        first = {d: (time.monotonic(), u.elapsed(d)) for d in decks}
        if during:
            during()
        u.sleep(max(.1, seconds - (time.monotonic() - first[decks[0]][0])))
        speed = {}
        for d in decks:
            ms = u.elapsed(d)
            speed[d] = round((ms - first[d][1]) / 1000 / (time.monotonic() - first[d][0]), 3)
    finally:
        for d in decks:
            with contextlib.suppress(hw.Refused):
                u.play(d, False)
    bad = {d + 1: s for d, s in speed.items() if not .8 < s < 1.2}
    need(not bad, f'the clock of DECK {", ".join(map(str, bad))} ran at {list(bad.values())} times real time')
    time.sleep(.2)
    return speed


def label_of(path: str):
    """(format, what the file's name says about stems: True, False or None)."""
    name = path.rsplit('/', 1)[-1].upper()
    kind = FORMATS.get(Path(name.lower()).suffix, Path(name).suffix or '?')
    says = False if re.search(r'NO[-_ ]?STEM', name) else True if re.search(r'QA\d+.*STEMS', name) else None
    return kind, says


def check_qa_format_matrix(u: Unit) -> str:
    u.need_four()
    tracks = u.matrix_tracks()
    n, port = len(tracks), u.home()
    if n < 8:
        raise Skipped(f'the playlist has {n} tracks; the four decks need at least 8 different ones to take turns')
    u.go(PLAY)
    if u.op(9, 4)[2] != LAYOUT_3124:
        u.op(5, 4, LAYOUT_3124)
    if u.op(9, 4)[0] != WAVE_STEMS:
        u.op(4, 4, WAVE_STEMS)
    time.sleep(.5)
    shift = (0, 5 * n // 10, 2, 7 * n // 10)
    cells, info, faults, ready = {}, {}, [], []
    rounds = range(0, n, 2) if u.args.quick else range(n)
    for r in rounds:
        now = {d: tracks[(r + shift[d]) % n] for d in range(4)}
        for d, t in now.items():
            u.load(d, t, port)
            u.seek(d, 20000)
        have = {d: u.stems_known(d) for d in now}
        ready.append(round(u.warm([d for d in now if have[d]]), 1))
        for d in (0, 1):
            info[now[d]] = label_of(u.engine(d)['path'])
        time.sleep(.6)
        shown = u.picture()
        for d in now:
            badge = shown.find('NO STEMS', 600, LANE_Y[d] + 44, 198, 26) > .8
            if badge == have[d]:
                faults.append(f'DECK {d + 1} track {now[d]}: {"NO STEMS shown on a deck with stems" if badge else "NO STEMS missing"}')
                u.save(f'fail-matrix-r{r}-badge.png', shown)
        mixing = [d for d in now if have[d]]

        def mix():
            for d in mixing:
                if d < 2:
                    u.op(7, d, now[d], 50, 50, 50)
                else:
                    u.tap(VOCAL_X, STEM_ROW_Y[d])
            time.sleep(.3)
            a = {d: u.engine(d) for d in mixing}
            time.sleep(.8)
            b = {d: u.engine(d) for d in mixing}
            for d in mixing:
                if d > 1 and not b[d]['muted'] & 7:
                    faults.append(f'DECK {d + 1} track {now[d]}: a touch on VOCAL did not mute it')
                if b[d]['mixed_blocks'] - a[d]['mixed_blocks'] < 20:
                    faults.append(f'DECK {d + 1} track {now[d]}: stems not mixed ({a[d]["mixed_blocks"]} -> {b[d]["mixed_blocks"]} blocks)')
                missed = sum(b[d].get(k, 0) - a[d].get(k, 0) for k in ('miss_blocks', 'skipped_blocks', 'stream_miss_blocks'))
                if missed:
                    faults.append(f'DECK {d + 1} track {now[d]}: {missed} stem blocks came too late')
        try:
            speed = play_together(u, list(now), 1.8, during=mix)
        finally:
            for d in mixing:
                with contextlib.suppress(hw.Refused):
                    if d < 2:
                        u.op(7, d, now[d], 100, 100, 100)
                    elif u.engine(d)['muted'] & 7:
                        u.tap(VOCAL_X, STEM_ROW_Y[d])
                        time.sleep(.2)
        for d, t in now.items():
            cells[t, d] = (have[d], speed[d])
        if r == rounds[0]:
            u.save('matrix-four-decks.png', shown)
    grid: dict = {}
    for (t, d), (has, _) in cells.items():
        kind, says = info.get(t, ('?', None))
        if says is not None and says != has:
            faults.append(f'DECK {d + 1} track {t} ({kind}): stems {"found" if has else "not found"}, its name says otherwise')
        grid.setdefault((kind, has), set()).add(d + 1)
    need(not faults, '; '.join(dict.fromkeys(faults)))
    wanted = [(f, s) for f in ('FLAC', 'AAC', 'MP3', 'WAV', 'AIFF') for s in (True, False)]
    text = [f"{f}{'+stems' if s else ''}" for f, s in wanted if (f, s) in grid]
    missing = [f"{f} {'with' if s else 'without'} stems" for f, s in wanted if (f, s) not in grid]
    u.report['stems_ready_s'] = ready
    u.report['matrix'] = {f"{f} {'with' if s else 'without'} stems": sorted(v) for (f, s), v in sorted(grid.items())}
    need(not missing, f'the playlist has no {", no ".join(missing)}; the {len(cells)} loads it has were fine')
    return (f'{len(cells)} loads: {len(text)} of 10 kinds, each on DECK {"1-4" if not u.args.quick else "1 or 2 and 3 or 4"}, '
            f'clocks, stem mix and NO STEMS badge right, stems buffered {max(ready):.0f} s after the slowest round of loads')


def key_master(u: Unit, deck: int):
    """Makes a stock deck the tempo master."""
    if not u.op(31, deck, -5)[3] & 4:
        u.press('MASTER', deck + 1)
        u.wait(f'DECK {deck + 1} MASTER', lambda: u.op(31, deck, -5)[3] & 4, 3)


def check_browse_key_filter(u: Unit) -> str:
    port = u.home()
    need(u.choose_source(port), f'USB {port} cannot be browsed')
    u.open_category(CAT_TRACK)
    state = u.op(31, 4, -4)
    if state[2] & 2:
        raise Skipped('TRACK FILTER has conditions set by hand; clear them first')
    everything = u.rows()
    need(len(everything) > ROWS, 'the stick has too few tracks')
    u.load(0, everything[0], port)
    key_master(u, 0)
    u.open_category(CAT_TRACK)
    time.sleep(1.2)

    green, checked = set(), 0
    if u.rail_focused():
        u.browse_key(KEY_PUSH)
    pages = min(3, len(everything) // ROWS)
    u.turn(-len(everything))
    for page in range(pages):
        # The selector goes to the page's last row, so the page shows rows page*ROWS .. +ROWS-1.
        u.turn(ROWS - 1 if not page else ROWS)
        time.sleep(.6)
        p = u.picture()
        if not page:
            u.save('browse-key-rows.png', p)
        for i, lit in enumerate(u.green_rows(p, ROWS)):
            checked += 1
            if lit:
                green.add(everything[page * ROWS + i])
    need(everything[0] in green, "the master deck's own track is not lit green")
    try:
        filter_panel(u, True)
        u.filtered = 'key'
        u.tap(*FILTER_KEY)
        u.wait('TRACK FILTER on', lambda: u.op(31, 4, -4)[2] & 2, 3)
        u.wait('a shorter list', lambda: 0 < u.op(31, 4, 0)[0] < len(everything), 5)
        time.sleep(.5)
        u.save('browse-filter.png')
        filter_panel(u, False)
        kept = u.rows()
        p = u.picture()
        lit = u.green_rows(p, len(kept))
        need(all(lit), f'{lit.count(False)} of the {len(lit)} filtered rows on screen are not green')
        wrong = {t for t in everything[:pages * ROWS] if (t in green) != (t in kept)}
        need(not wrong, f'green rows and MATCH MASTER KEY disagree on track {sorted(wrong)}')
    finally:
        clear_filter(u)
    u.wait('the whole list again', lambda: u.op(31, 4, 0)[0] == len(everything), 5)
    return f'{len(green)} of {checked} rows green, exactly those MATCH MASTER KEY keeps; the filter shows {len(kept)} of {len(everything)} and clears'


def filter_panel(u: Unit, on: bool):
    """Opens or closes TRACK FILTER's conditions: the FILTER tile does either."""
    for _ in range(3):
        if u.panel_open() == on:
            return
        u.tap(*FILTER_TILE)
        time.sleep(.5)
    raise Failed(f'the FILTER panel did not {"open" if on else "close"}')


def clear_filter(u: Unit):
    """Takes back what a check chose in TRACK FILTER: the key is a switch, BPM steps through its choices to OFF."""
    if u.op(31, 4, -4)[2] & 2:
        filter_panel(u, True)
        for _ in range(8):
            u.tap(*(FILTER_KEY if u.filtered == 'key' else FILTER_BPM))
            time.sleep(.5)
            if not u.op(31, 4, -4)[2] & 2:
                break
        need(not u.op(31, 4, -4)[2] & 2, 'TRACK FILTER could not be cleared')
    u.filtered = ''
    filter_panel(u, False)


def check_sfs_load_lock(u: Unit) -> str:
    need(u.load_lock() == 1, 'LOAD LOCK is off')
    need(u.op(34, 4, 0, 0)[0] == 1, 'the left side does not drive DECK 1 (press SHIFT twice)')
    u.go(BROWSE)
    u.open_matrix()
    ids = u.matrix
    # LOAD from the list, on a paused deck: TRACK SEARCH then walks this list.
    u.press('LOAD', 1)
    u.wait('DECK 1 LOAD from the list', lambda: u.settled(0, ids[0]), 12)
    u.go(PLAY)
    time.sleep(.5)

    def state():
        a, s = u.op(31, 0, 0), u.stock(0)
        return {'id': u.token(0), 'asked': a[2] >> 16 & 0xffff, **s}
    u.play(0)
    u.wait('DECK 1 playing', lambda: u.stock(0)['play'] == PLAYING, 3)
    lines = []
    fast = struct.unpack('<i', struct.pack('<f', 1.0))[0], struct.unpack('<i', struct.pack('<f', -1.0))[0]
    # (name, what it does, direction, how many rows at least)
    runs = [('>>', lambda: u.press('TRACK_NEXT', 1), 1, 1),
            ('fast >>', lambda: u.op(hw.OP_JOG, 0, 200, fast[0], 1200, hw.DECK_KEYS['TRACK_NEXT']), 1, 2),
            ('fast <<', lambda: u.op(hw.OP_JOG, 0, -200, fast[1], 1200, hw.DECK_KEYS['TRACK_PREV']), -1, 2),
            ('>> again', lambda: u.press('TRACK_NEXT', 1), 1, 1),
            ('fast >> again', lambda: u.op(hw.OP_JOG, 0, 200, fast[0], 900, hw.DECK_KEYS['TRACK_NEXT']), 1, 2),
            ('fast << again', lambda: u.op(hw.OP_JOG, 0, -200, fast[1], 1200, hw.DECK_KEYS['TRACK_PREV']), -1, 2)]
    for name, act, way, least in runs:
        was = state()
        need(was['play'] == PLAYING, f'DECK 1 stopped before {name}')
        act()
        time.sleep(1.4 if least > 1 else .3)
        end = time.monotonic() + 9
        while True:
            now = state()
            if now['load'] == LOADED and now['id'] != was['id'] and now['id'] in ids and now['play'] == PLAYING:
                break
            if time.monotonic() > end:
                raise Failed(f'{name} with LOAD LOCK on: DECK 1 at {now["id"]}, load state {now["load"]}/{now["sub"]}, '
                             f'{"playing" if now["play"] == PLAYING else "play state " + str(now["play"])}, from {was["id"]}')
            time.sleep(.1)
        time.sleep(.5)
        again = state()
        step = ids.index(again['id']) - ids.index(was['id'])
        need(step * way >= least, f'{name} went {step:+d} rows')
        ms = u.elapsed(0)
        time.sleep(.4)
        need(u.elapsed(0) > ms, f'DECK 1 stands still after {name}')
        lines.append(f'{name} {step:+d}')
    # An ordinary LOAD on the playing deck must still be refused.
    held = u.token(0)
    u.open_matrix()
    if u.op(31, 4, 0)[1] == held:
        u.turn(1)
    u.press('LOAD', 1)
    time.sleep(1.5)
    need(u.token(0) == held and u.stock(0)['load'] == LOADED, 'LOAD on the playing deck got past LOAD LOCK')
    u.play(0, False)
    return f'LOAD LOCK on, DECK 1 playing: {", ".join(lines)} rows, all loaded and played on; a plain LOAD was refused'


def near_tempo(u: Unit) -> list:
    """Four tracks of the main stick with a beat grid and near tempos, found with TRACK FILTER's BPM around the master."""
    port = u.home()
    need(u.choose_source(port), f'USB {port} cannot be browsed')
    u.open_category(CAT_TRACK)
    if u.op(31, 4, -4)[2] & 2:
        raise Skipped('TRACK FILTER has conditions set by hand; clear them first')
    everything = u.rows()
    for master in everything[::max(1, len(everything) // 8)]:
        u.load(0, master, port)
        time.sleep(.5)
        if u.op(31, 0, -5)[2] >> 4 < 64:
            continue
        key_master(u, 0)
        u.go(BROWSE)
        try:
            filter_panel(u, True)
            u.filtered = 'bpm'
            for _ in range(3):                                        # the master's tempo +-2, 4, 6 BPM
                u.tap(*FILTER_BPM)
                time.sleep(1)
                near = [t for t in u.rows() if t and t != master]
                if 3 <= len(near) < len(everything) - 1:
                    return [master] + near[:3]
        finally:
            clear_filter(u)
    raise Skipped('no four tracks of near tempo on the stick; give --align-tracks')


def check_classic_align(u: Unit) -> str:
    u.need_four()
    port = u.home()
    if u.args.align_tracks:
        tracks = [int(t) for t in u.args.align_tracks.split(',')]
        need(len(tracks) == 4, '--align-tracks takes four track ids')
        need(u.choose_source(port), f'USB {port} cannot be browsed')
    else:
        tracks = near_tempo(u)
    u.go(PLAY)
    for d in range(4):
        u.load(d, tracks[d], port)
    for d in range(4):
        u.stems_known(d)
        u.seek(d, 40000 + 7000 * d)
    time.sleep(.5)
    synced = []
    try:
        u.play(0)
        time.sleep(.4)
        key_master(u, 0)
        if not u.op(31, 1, -5)[3] & 1:
            u.press('SYNC', 2)
            synced.append(1)
        for d in (2, 3):
            if not u.op(11, d, 0)[0] & 1:
                u.op(10, d, 0)
                synced.append(d)
        time.sleep(.3)
        for d in (1, 2, 3):
            u.play(d)
            time.sleep(.2)
        bpm = u.op(31, 0, -5)[0]

        def locked():
            # DECK 2 is stock's: it reports SYNC and its tempo, not a lock. Its beat is measured in CLASSIC below.
            two = u.op(31, 1, -5)
            return two[3] & 1 and abs(two[0] - bpm) <= 5 and all(u.op(11, d, 0)[0] & 2 for d in (2, 3))
        u.wait('SYNC on DECK 2 and its lock on DECK 3 and 4', locked, 12, .2)
        time.sleep(1.5)
        phase = {}
        for d in (2, 3):
            seen = sorted(abs(u.op(11, d, 0)[1]) for _ in range(9))
            phase[d + 1] = seen[4] / 1000
            need(phase[d + 1] < 3, f'DECK {d + 1} plays {phase[d + 1]:.1f} ms off the beat')
            need(abs(u.op(11, d, 0)[3] - bpm) <= 5, f'DECK {d + 1} plays {u.op(11, d, 0)[3] / 100} BPM, the master {bpm / 100}')
        u.save('align-modern.png')
        u.set_modern(False)
        time.sleep(1.5)
        # The capture reads the screen while it scrolls, so one lane can be a frame older than another: take the middle
        # of many pictures.
        spacing: dict = {d: [] for d in range(4)}
        offset: dict = {d: [] for d in range(1, 4)}
        kept = None
        end = time.monotonic() + 14
        while time.monotonic() < end and min(map(len, offset.values())) < 15:
            p = u.picture()
            lanes = {}
            for d, edges in CLASSIC_LANES.items():
                for y0, y1 in edges:
                    if (g := lane_grid(bar_marks(p, y0, y1))):
                        lanes[d] = g
                        spacing[d].append(g[0])
                        break
            if 0 in lanes:
                for d in offset:
                    if d in lanes:
                        offset[d].append((lanes[d][1] - lanes[0][1] + lanes[0][0] / 2) % lanes[0][0] - lanes[0][0] / 2)
            if len(lanes) == 4:
                kept = p
        u.save('align-classic.png', kept)
        few = [d + 1 for d, v in offset.items() if len(v) < 5]
        need(not few, f'the bar marks of DECK {few} could not be read in CLASSIC; see align-classic.png')
        middle = {d: sorted(v)[len(v) // 2] for d, v in spacing.items()}
        need(max(middle.values()) - min(middle.values()) < 1, f'bar spacing differs between the lanes: {middle}')
        beat = middle[0] / 4
        off = {}
        for d, v in offset.items():
            # The lanes share the beat; which beat of the bar sounds together is the DJ's choice.
            m = sorted(v)[len(v) // 2]
            off[d] = (m + beat / 2) % beat - beat / 2
        drift, errors = lane_errors([off[2], 0.0, off[1], off[3]])
        shown = ', '.join(f'{e:+.1f}' for e in errors)
        need(-2.5 <= drift <= .7 and max(map(abs, errors)) <= 1.5,
             f'CLASSIC lanes of DECK 3, 1, 2, 4 are off the beat by {shown} px, with {drift:+.1f} px a lane from top to bottom')
        return (f'{bpm / 100:.2f} BPM on all, DECK 3/4 {phase[3]:.2f} and {phase[4]:.2f} ms off the master; CLASSIC bars '
                f'{middle[0]:.1f} px on all lanes, DECK 3, 1, 2, 4 off by {shown} px')
    finally:
        u.set_modern(True)
        u.pause_all()
        for d in synced:
            with contextlib.suppress(hw.Refused):
                u.press('SYNC', 2) if d == 1 else u.op(10, d, 0)


def recorder(u: Unit, on: bool):
    """MASTER REC, with the arm token its bench operation asks for. The player takes no stop in the first 2.5 s."""
    r = u.op(19, 4, 1)
    need(r[0] & 1, 'the recorder is not known on this unit')
    if bool(r[0] & 2) == on:
        return
    if not on and r[1] < 2700:
        u.sleep((2700 - r[1]) / 1000)
        r = u.op(19, 4, 1)
    need(r[0] & 4, 'MASTER REC cannot be armed')
    u.op(18, 4, 1, r[3], int(not on), REC_MAGIC)
    u.wait(f'MASTER REC {"start" if on else "stop"}', lambda: bool(u.op(19, 4, 0)[0] & 2) == on, 6, .1)


def check_master_rec_dsp(u: Unit) -> str:
    port, four = u.home(), u.four()
    tracks = u.matrix_tracks()
    decks = list(range(4 if four else 2))
    u.go(PLAY)
    for d in decks:
        u.load(d, tracks[(d * 2) % len(tracks)], port)
        u.seek(d, 30000)
    u.warm([d for d in decks if u.stems_known(d)])
    known = {f['name'] for f in u.bridge.files()}
    a = {d: u.engine(d) for d in decks}
    try:
        for d in decks:
            u.play(d)
        time.sleep(1)
        start = {d: u.elapsed(d) for d in decks}
        recorder(u, True)
        u.sleep(max(3.0, u.args.rec_seconds))
        moved = {d: u.elapsed(d) - start[d] for d in decks}
    finally:
        recorder(u, False)
        u.pause_all()
    need(min(moved.values()) > 2000, f'a deck stood still during the recording: {moved}')
    b = {d: u.engine(d) for d in decks}
    late = {d + 1: n for d in decks if (n := sum(b[d].get(k, 0) - a[d].get(k, 0) for k in ('miss_blocks', 'stream_miss_blocks')))}
    new = u.wait('the recording on the stick', lambda: [f for f in u.bridge.files() if f['name'] not in known and hw.is_sound(f['name'])], 10, .5)
    path = u.out / new[-1]['name'].rsplit('/', 1)[-1]
    hw.fetch(u.bridge, new[-1]['name'], path)
    r = hw.check_recording(path)
    u.report['recording'] = r
    need(r['seconds'] > max(3.0, u.args.rec_seconds) - 1.5, f"{path.name} holds only {r['seconds']:.1f} s")
    need((r['rms_dbfs'] or -99) > -40, f"{path.name} is silent or nearly so ({r['rms_dbfs']} dBFS); are the channel faders up?")
    need(r['ok'], f"{path.name}: {len(r['repeats'])} repeats {r['repeats'][:3]}, {len(r['holes'])} holes {r['holes'][:3]}, "
                  f"{len(r['clicks'])} clicks at {r['clicks'][:5]}")
    need(not late, f'stem blocks came too late: {late}')
    return (f"{path.name}, {len(decks)} decks, {r['seconds']:.1f} s, RMS {r['rms_dbfs']} dBFS, {r['clipped_samples']} clipped samples: "
            f"0 repeats, 0 holes, 0 clicks")


def check_screenshot(u: Unit) -> str:
    u.go(PLAY)
    time.sleep(.4)
    p = u.picture()
    need(p.colours() > 8, f'the screen has {p.colours()} colours')
    path = Path(u.save('hil-screen.png', p))
    data = path.read_bytes()
    need(data[:8] == b'\x89PNG\r\n\x1a\n' and struct.unpack('>II', data[16:24]) == (hw.WIDTH, hw.HEIGHT), 'bad PNG')
    return f'{path} ({p.colours()} colours, sha256 {hashlib.sha256(p.raw).hexdigest()[:12]})'


def check_leave_clean(u: Unit) -> str:
    """Puts back what the checks changed. Every step runs, whatever the one before did."""
    trouble = []

    def step(name, act):
        try:
            act()
        except (hw.Refused, OSError, AssertionError) as err:
            trouble.append(f'{name}: {err}')
    was = u.found
    step('MASTER REC', lambda: recorder(u, False))
    step('decks', u.pause_all)
    for d in (0, 1):
        step(f'stems of DECK {d + 1}', lambda d=d: u.op(7, d, u.token(d), 100, 100, 100) if u.stock(d)['load'] == LOADED and u.token(d) else None)
    step('INTERFACE', lambda: u.set_modern(True))
    step('TRACK FILTER', lambda: clear_filter(u) if u.filtered else None)
    if was.get('source') in (0, 1):
        step('source', lambda: u.choose_source(was['source'] + 1) if u.runtime()['browser']['source'] != was['source'] else None)
    step('PLAY screen', lambda: u.go(PLAY))
    if u.op(9, 4)[2] != was['layout']:
        step('DECK VIEW', lambda: u.op(5, 4, was['layout']))
    if u.op(9, 4)[0] != was['wave']:
        step('waveform look', lambda: u.op(4, 4, was['wave']))
    step('LOAD LOCK', lambda: u.set_load_lock(1 if u.args.leave_locked else was['load_lock']))
    step('INTERFACE as found', lambda: u.set_modern(was['modern']))
    time.sleep(.8)
    s, r = u.bridge.status(), u.op(19, 4, 0)
    need(not s['busy'], 'the player still counts as playing')
    need(not r[0] & 2, 'MASTER REC still records')
    for d in range(2):
        k = u.stock(d)
        if u.token(d) and k['load'] != LOADED:
            trouble.append(f'DECK {d + 1} is left in load state {k["load"]}/{k["sub"]}; restart the player')
    need(not trouble, '; '.join(trouble))
    return f'busy=false, rec=false, LOAD LOCK {"on" if u.load_lock() else "off"}, {"MODERN" if u.modern() else "CLASSIC"}, DECK VIEW and waveform look as found'


CHECKS = [
    ('self-test', check_self_test),
    ('ota-reload', check_ota_reload),
    ('browse-sidebar', check_browse_sidebar),
    ('browse-playlists', check_browse_playlists),
    ('usb-hub', check_usb_hub),
    ('qa-format-matrix', check_qa_format_matrix),
    ('browse-key-filter', check_browse_key_filter),
    ('sfs-load-lock', check_sfs_load_lock),
    ('classic-align', check_classic_align),
    ('master-rec-dsp', check_master_rec_dsp),
    ('screenshot', check_screenshot),
    ('leave-clean', check_leave_clean),
]
ALL_CHECKS = tuple(name for name, _ in CHECKS)
READ_ONLY = {'self-test'}


# ---------------------------------------------------------------- running them

def table(host: str, rows: list, seconds: float) -> str:
    count = {s: sum(r['status'] == s for r in rows) for s in ('PASS', 'FAIL', 'SKIP')}
    lines = [f'XZ Mods hardware-in-the-loop, {host}', '']
    lines += [f"{r['status']}  {r['id']:<18}{r['seconds']:>6.1f} s  {r['detail']}" for r in rows]
    lines += ['', f"RESULT: {'FAIL' if count['FAIL'] else 'PASS'}  "
                  f"({count['PASS']} passed, {count['FAIL']} failed, {count['SKIP']} skipped) in {seconds:.0f} s"]
    return '\n'.join(lines)


class InUse(Exception):
    pass


def run_suite(bridge, args) -> tuple:
    chosen = set(ALL_CHECKS)
    if args.only:
        chosen = {name.strip() for part in args.only for name in part.split(',') if name.strip()}
        if unknown := chosen - set(ALL_CHECKS):
            raise ValueError(f'no such check: {", ".join(sorted(unknown))}. There are: {", ".join(ALL_CHECKS)}')
    skipped = {name.strip() for part in args.skip or () for name in part.split(',')}
    u = Unit(bridge, args)
    u.out.mkdir(parents=True)
    u.report, u.fresh, u.filtered = {}, False, ''
    touches = bool(chosen - READ_ONLY)
    if touches:
        s = u.status()
        if (s['busy'] or s['runtime']['recorder'].get('recording')) and not args.force:
            raise InUse('a deck plays or MASTER REC records: somebody uses the unit. --force pauses the decks and goes on')
        u.remember()
        u.pause_all()
        u.set_modern(True)
        u.set_load_lock(1)
    rows, t0 = [], time.monotonic()
    for name, check in CHECKS:
        if name == 'leave-clean':
            if not touches:
                continue
        elif name not in chosen or name in skipped:
            continue
        print(f'... {name}', file=sys.stderr, flush=True)
        t = time.monotonic()
        try:
            state, detail = 'PASS', check(u)
        except Skipped as why:
            state, detail = 'SKIP', str(why)
        except (hw.Refused, AssertionError, OSError, ValueError, KeyError, IndexError) as err:
            state, detail = 'FAIL', str(err) if isinstance(err, (AssertionError, hw.Refused)) else f'{type(err).__name__}: {err}'
            with contextlib.suppress(Exception):
                u.save(f'fail-{name}.png')
            with contextlib.suppress(Exception):
                for log in ('mods-log', 'session'):
                    with (u.out / f'fail-{name}-{log}.txt').open('wb') as f:
                        bridge.get(log, f)
            if name != 'leave-clean':
                with contextlib.suppress(Exception):
                    u.pause_all()
                    u.set_modern(True)
        if state == 'SKIP' and args.strict:
            state, detail = 'FAIL', f'skipped, which --strict does not allow: {detail}'
        rows.append({'id': name, 'status': state, 'seconds': round(time.monotonic() - t, 1), 'detail': detail})
        print(f"{state} {name}: {detail}", file=sys.stderr, flush=True)
    seconds = round(time.monotonic() - t0, 1)
    ok = all(r['status'] != 'FAIL' for r in rows)
    report = {'ok': ok, 'host': bridge.host, 'out': str(u.out), 'seconds': seconds, 'checks': rows, 'found': u.found, **u.report}
    (u.out / 'report.json').write_text(json.dumps(report, indent=2) + '\n')
    (u.out / 'report.txt').write_text(table(bridge.host, rows, seconds) + '\n')
    return (0 if ok else 1), report


def build_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--host', default=os.environ.get('XZ_HOST'), help='address of the unit (default: $XZ_HOST)')
    p.add_argument('--port', type=int, default=hw.PORT, help=argparse.SUPPRESS)
    p.add_argument('--token-file', type=Path, help=f'default: $XZ_DEV_TOKEN, else {hw.token_store()}')
    p.add_argument('--out-dir', type=Path, default=Path('hil-artifacts'), help='each run makes a folder of its own here: screenshots, recording, report.json, report.txt')
    p.add_argument('--only', action='append', metavar='CHECKS', help='comma-separated checks; leave-clean always runs after them')
    p.add_argument('--skip', action='append', metavar='CHECKS', help='comma-separated checks to leave out')
    p.add_argument('--list', action='store_true', help='print the checks and exit')
    p.add_argument('--strict', action='store_true', help='a check that had to be skipped counts as failed')
    p.add_argument('--quick', action='store_true', help='half the format matrix: each track on one stock and one software deck')
    p.add_argument('--force', action='store_true', help='go on although a deck plays; also passed on to the reload')
    p.add_argument('--leave-locked', action='store_true', help='leave LOAD LOCK on at the end, whatever it was before')
    p.add_argument('--ota-file', type=Path, help='libxz-mods*.so (RAM only) or autoexec.bin to reload live')
    p.add_argument('--ota-wait', type=int, default=240, metavar='S', help='longest wait for the reload (default 240)')
    p.add_argument('--rec-seconds', type=float, default=12, metavar='S', help='length of the MASTER REC (default 12)')
    p.add_argument('--matrix-usb', type=int, choices=(1, 2), help='port of the stick with the matrix (default: the one it started from)')
    p.add_argument('--matrix-row', type=int, default=1, metavar='N', help=f'place of {MATRIX} in PLAYLIST, from 1 (default 1)')
    p.add_argument('--align-tracks', metavar='ID,ID,ID,ID', help='tracks for classic-align (default: found with TRACK FILTER)')
    p.add_argument('--json', action='store_true', help='print report.json instead of the table')
    return p


def main(argv=None) -> int:
    p = build_parser()
    args = p.parse_args(argv)
    if args.list:
        print('\n'.join(ALL_CHECKS))
        return 0
    if not args.host:
        p.error('give --host or set XZ_HOST')
    if args.ota_file and not args.ota_file.is_file():
        p.error(f'no such file: {args.ota_file}')
    try:
        with hw.Bridge(args.host, hw.read_token(args), args.port) as bridge:
            code, report = run_suite(bridge, args)
    except (ValueError, InUse) as err:
        print(err, file=sys.stderr)
        return 2
    except hw.Refused as err:
        print('the token was not accepted' if err.status == NOT_ALLOWED else f'the unit refused: {err}', file=sys.stderr)
        return 1
    except OSError as err:
        print(f'no connection to the developer bridge on {args.host}:{args.port}: {err}\n'
              'It runs only when the unit started from a stick with VJTOOLS/dev-bridge.token (docs/DEV-BRIDGE.md).', file=sys.stderr)
        return 3
    print(json.dumps(report, indent=2) if args.json else table(args.host, report['checks'], report['seconds']) + f"\n{report['out']}")
    return code


if __name__ == '__main__':
    sys.exit(main())
