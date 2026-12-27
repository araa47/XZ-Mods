#!/usr/bin/env python3
"""Tests of tools/xz_hil_suite.py without a unit: python3 -m unittest tools/test_xz_hil_suite.py

The checks run against a stand-in player that keeps decks, LOAD LOCK, a playlist and a recorder, and can be told to fail
the way a real one did. Its screen is drawn from the same geometry the suite reads."""
from __future__ import annotations

import array
import contextlib
import io
import json
import math
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import wave

sys.path.insert(0, str(Path(__file__).resolve().parent))
import xz_hil_suite as hil  # noqa: E402

hw = hil.hw
TOKEN = 'hil-test-token-1234567890'


def sound(seconds: float, hole: bool = False) -> bytes:
    out = array.array('h')
    for i in range(int(hw.RATE * seconds)):
        v = int(9000 * math.sin(2 * math.pi * 220 * i / hw.RATE) + 2000 * math.sin(2 * math.pi * 331.7 * i / hw.RATE))
        if hole and hw.RATE < i < hw.RATE + 400:
            v = 0
        out.extend((v, v))
    buffer = io.BytesIO()
    with wave.open(buffer, 'wb') as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(hw.RATE)
        w.writeframes(out.tobytes())
    return buffer.getvalue()


class Canvas:
    def __init__(self):
        self.words = array.array('H', [0]) * (hw.WIDTH * hw.HEIGHT)

    def box(self, x, y, w, h, colour):
        for j in range(y, y + h):
            self.words[j * hw.WIDTH + x:j * hw.WIDTH + x + w] = array.array('H', [colour]) * w

    def caption(self, name, x, y, colour):
        width, rows, _ = hil.CAPTIONS[name]
        for j, bits in enumerate(rows):
            for i in range(width):
                if bits >> i & 1:
                    self.words[(y + j) * hw.WIDTH + x + i] = colour

    def picture(self):
        return hil.Picture(self.words.tobytes())


class Clock:
    """Time that passes only when somebody sleeps, plus 10 ms for each request."""

    def __init__(self):
        self.now = 1000.0

    def sleep(self, seconds):
        self.now += seconds

    def monotonic(self):
        return self.now


class Player:
    """Stands in for hw.Bridge. Tracks 101..110 are the matrix playlist: five formats with stems, five without."""
    NAMES = [f'QA{i + 1:02d}_{kind}_{"STEMS" if i < 5 else "NOSTEM"}_x.{ext}' for i, (kind, ext) in
             enumerate([('FLAC', 'flac'), ('AAC', 'm4a'), ('MP3', 'mp3'), ('WAV', 'wav'), ('AIFF', 'aiff')] * 2)]

    def __init__(self, clock, **faults):
        self.clock, self.faults = clock, faults
        self.host, self.port, self.token, self.timeout = 'unit', 1, TOKEN, 1
        self.tracks = list(range(101, 111))
        self.lock, self.locks_written, self.is_modern, self.layout, self.wave = 1, [], True, 2, 3
        self.on, self.category, self.depth, self.cursor, self.on_rail = hil.PLAY, hil.CAT_PLAYLIST, 0, 0, True
        self.deck = [{'id': 0, 'rev': 0, 'play': False, 'ms': 0.0, 'at': 0.0, 'load': 1, 'mixed': 0.0, 'muted': 0, 'level': 100} for _ in range(4)]
        self.asked, self.held = 0, None
        self.rec, self.rec_at, self.rec_gen, self.files_ = False, 0.0, 0, {}

    # hw.Bridge's side
    def close(self):
        pass

    def screen(self):
        c = Canvas()
        for y in range(0, hw.HEIGHT, 16):
            c.box(0, y, 40, 4, hil.rgb(0x010101 * (y // 2)))
        if self.on == hil.PLAY:
            for d in range(4):
                if self.deck[d]['id'] and self.has_stems(d) == bool(self.faults.get('badge')):
                    c.caption('NO STEMS', 660, hil.LANE_Y[d] + 53, hil.rgb(0xa4a4a4))
        elif self.on == hil.BROWSE:
            c.box(0, hil.RAIL_Y, hil.RAIL_W, hil.RAIL_ITEM, hil.BLUE if self.on_rail else hil.RAIL_SELECTED)
        return c.words.tobytes()

    def status(self):
        self.clock.now += .01
        self.tick()
        decks = [self.engine(d) for d in range(4)]
        return {'pid': 7, 'interface_answers': True, 'busy': any(d['play'] for d in self.deck) or self.faults.get('busy', False),
                'stick': '/media/usb2/sda1', 'reload_running': False, 'reload': None,
                'runtime': {'build': 'test', 'boot_runtime': 'feedbeef00', 'decks': decks[:2], 'software': decks[2:],
                            'recorder': {'recording': self.rec},
                            'browser': {'tracks': [0, 10], 'source': 1, 'browse_list': [self.category, self.depth, 3 if not self.depth else 10]}}}

    def files(self):
        return [{'name': n, 'bytes': len(v), 'modified': 0} for n, v in self.files_.items()]

    def get(self, name, sink):
        sink.write(self.files_.get(name, b'log\n'))
        return 1

    def key(self, code, how, channel, value=0):
        return self.op(hw.OP_RAW_KEY, 4, code, how, channel, value)

    def tap(self, x, y, hold_ms=80):
        for d, at in hil.STEM_ROW_Y.items():
            if self.on == hil.PLAY and y == at and x == hil.VOCAL_X and d > 1:
                self.tick()
                self.deck[d]['muted'] ^= 4
        if self.on == hil.BROWSE and x == 30:
            self.on = hil.SOURCE
        elif self.on == hil.SOURCE and x == 103 + 198:
            self.on, self.depth, self.on_rail = hil.BROWSE, 0, True

    # the player's side
    def has_stems(self, d):
        return self.deck[d]['id'] in self.tracks[:5]

    def tick(self):
        for i, d in enumerate(self.deck):
            past = self.clock.now - d['at']
            if d['play']:
                d['ms'] += past * 1000
                if self.has_stems(i) and (d['muted'] or d['level'] < 100):
                    d['mixed'] += past * 80
            d['at'] = self.clock.now

    def engine(self, d):
        k, stems = self.deck[d], self.has_stems(d)
        name = self.NAMES[self.tracks.index(k['id'])] if k['id'] in self.tracks else ''
        same = {'state': 9 if stems else 3 if d < 2 else 4, 'prepared': stems, 'mixed_blocks': int(k['mixed']), 'stream_miss_blocks': 0}
        if d < 2:
            return {**same, 'path': f'/media/usb2/{name}', 'error': '' if stems else 'NO MATCHING PREPARED STEMS',
                    'miss_blocks': 0, 'skipped_blocks': 0, 'store': {'lead_ms': 9000}}
        return {**same, 'muted': k['muted'], 'store': [12, 12, 12, 9000, 0]}

    def put(self, d, track):
        if self.faults.get('wedge') == (d, track):
            self.deck[d].update(id=track, load=7)
            return
        self.deck[d].update(id=track, ms=0.0, load=hil.LOADED, muted=0, level=100, rev=self.deck[d]['rev'] + 1)

    def op(self, number, d=4, *a):
        self.clock.now += .01
        self.tick()
        a = [*a, 0, 0, 0, 0][:4]
        r = self.answer(number, d, *a)
        if r is None:
            raise AssertionError(f'the stand-in has no operation {number} on deck {d} with {a}')
        if isinstance(r, int):
            raise hw.Refused(r, '')
        return [*r, 0, 0, 0, 0][:4]

    def step(self, way):
        """TRACK SEARCH on DECK 1."""
        d = self.deck[0]
        at = self.tracks.index(d['id']) + way
        if 0 <= at < len(self.tracks):
            self.asked += 1
            if self.faults.get('sfs_wedge') and d['play'] and self.lock:
                d['load'] = 7
            else:
                self.put(0, self.tracks[at])

    def answer(self, number, d, a0, a1, a2, a3):
        k = self.deck[d] if d < 4 else None
        if number == 9:
            if d == 4:
                return [self.wave, 0, self.layout, 1]
            return [k['id'], k['load'], 3, int(k['ms'])] if d < 2 else [k['rev'], int(k['id'] > 0), 1, int(k['ms'])]
        if number == 29 and d < 2:
            return [1, 1, 2 if k['play'] else 4, k['load'] | k['load'] << 8]
        if number == 2:
            if d < 2 and k['play'] and self.lock:
                return -16
            self.put(d, a0)
            return [0]
        if number == 1:
            k['play'] = bool(a1)
            return [0]
        if number == 3:
            k['ms'] = a1
            return [0]
        if number == 7:
            k['level'] = min(a1, a2, a3)
            return [0]
        if number == 22:
            if a1 != -1:
                self.lock = a1
                self.locks_written.append(a1)
            return [1, self.lock, 5, int(self.is_modern)]
        if number == 13:
            self.is_modern = bool(a1)
            return [0]
        if number == 34:
            return [1, 2]
        if number == 20:
            return [0x1ff]
        if number == 31 and d == 4 and a0 >= 0:
            rows = self.tracks if self.depth else [0, 0, 0]
            return [len(rows), rows[a0] if a0 < len(rows) else 0, 1, self.on]
        if number == 31 and d == 4:
            return [0, 0, 0, 0]
        if number == 31 and a0 == 0:
            return [0, 0, self.asked << 16, 3]
        if number == 21:
            return self.browse(a0, a1)
        if number == hw.OP_RAW_KEY and d == 4:
            if a0 == hw.DECK_KEYS['LOAD'] and not (self.deck[0]['play'] and self.lock and not self.faults.get('no_lock')):
                self.put(0, self.tracks[self.cursor])
            elif a0 == hw.DECK_KEYS['TRACK_NEXT']:
                self.step(1)
            return [1]
        if number == hw.OP_JOG:
            self.step(3 if a0 > 0 else -3)
            return [1]
        if number == 19:
            return [1 | 2 * self.rec | 4 * a0, int((self.clock.now - self.rec_at) * 1000) if self.rec else 0, self.rec_gen, 55]
        if number == 18:
            if a3 != hil.REC_MAGIC or a1 != 55 or a2 != int(self.rec):
                return -22
            if self.rec:
                self.rec_gen += 1
                self.files_[f'rec:usb2/sda1/REC{self.rec_gen:03d}.WAV'] = sound(min(4, self.clock.now - self.rec_at), self.faults.get('hole', False))
            self.rec, self.rec_at = not self.rec, self.clock.now
            return [0]
        return None

    def browse(self, key, value):
        """BROWSE's selector: the side bar, the playlists, the rows of the one playlist."""
        if key == hil.KEY_BROWSE:
            self.on = hil.BROWSE if self.on == hil.PLAY else hil.PLAY
        elif key == hil.KEY_BACK:
            if self.on == hil.SOURCE:
                self.on = hil.BROWSE
            elif self.depth:
                self.depth = 0
            elif not self.on_rail:
                self.on_rail = True
            else:
                self.on = hil.PLAY
        elif key == hil.KEY_TURN and self.depth:
            self.cursor = max(0, min(9, self.cursor + value))
        elif key == hil.KEY_PUSH and self.on == hil.BROWSE:
            if self.on_rail:
                self.on_rail = False
            elif not self.depth:
                self.depth, self.cursor = 1, 0
        return [1]


class SuiteTest(unittest.TestCase):
    def run_checks(self, only, *more, **faults):
        clock = Clock()
        self.player = Player(clock, **faults)
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        args = hil.build_parser().parse_args(['--host', 'unit', '--out-dir', self.dir.name, '--only', only, '--rec-seconds', '3', *more])
        with mock.patch.object(hil.time, 'sleep', clock.sleep), mock.patch.object(hil.time, 'monotonic', clock.monotonic), \
                contextlib.redirect_stderr(io.StringIO()):
            code, report = hil.run_suite(self.player, args)
        self.report = report
        return code, {r['id']: (r['status'], r['detail']) for r in report['checks']}

    def left_clean(self):
        p = self.player
        self.assertFalse(any(d['play'] for d in p.deck))
        self.assertFalse(p.rec)
        self.assertEqual((p.is_modern, p.layout, p.wave, p.on), (True, 2, 3, hil.PLAY))
        self.assertNotIn(0, p.locks_written, 'LOAD LOCK was switched off')

    def test_matrix_loads_every_track_on_every_deck(self):
        code, r = self.run_checks('qa-format-matrix')
        self.assertEqual((code, r['qa-format-matrix'][0]), (0, 'PASS'), r)
        self.assertIn('40 loads: 10 of 10 kinds', r['qa-format-matrix'][1])
        self.assertTrue(all(v == [1, 2, 3, 4] for v in self.report['matrix'].values()))
        self.left_clean()

    def test_quick_matrix_takes_half_the_loads(self):
        _, r = self.run_checks('qa-format-matrix', '--quick')
        self.assertIn('20 loads: 10 of 10 kinds', r['qa-format-matrix'][1])
        self.assertTrue(all(len(v) == 2 for v in self.report['matrix'].values()))

    def test_matrix_sees_a_wrong_badge(self):
        code, r = self.run_checks('qa-format-matrix', '--quick', badge=True)
        self.assertEqual(code, 1)
        self.assertIn('NO STEMS shown on a deck with stems', r['qa-format-matrix'][1])

    def test_a_stuck_load_is_named_and_the_unit_is_still_cleaned_up(self):
        code, r = self.run_checks('qa-format-matrix', wedge=(0, 103))
        self.assertEqual(code, 1)
        self.assertIn('DECK 1 is stuck in load state 7/7 on track 103', r['qa-format-matrix'][1])
        self.assertEqual(r['leave-clean'][0], 'FAIL')
        self.assertIn('restart the player', r['leave-clean'][1])
        self.left_clean()

    def test_search_under_load_lock(self):
        code, r = self.run_checks('sfs-load-lock')
        self.assertEqual((code, r['sfs-load-lock'][0]), (0, 'PASS'), r)
        self.left_clean()

    def test_search_that_wedges(self):
        code, r = self.run_checks('sfs-load-lock', sfs_wedge=True)
        self.assertEqual((code, r['sfs-load-lock'][0]), (1, 'FAIL'))
        self.assertIn('load state 7', r['sfs-load-lock'][1])

    def test_load_that_ignores_load_lock(self):
        code, r = self.run_checks('sfs-load-lock', no_lock=True)
        self.assertEqual(code, 1)
        self.assertIn('got past LOAD LOCK', r['sfs-load-lock'][1])

    def test_recording(self):
        code, r = self.run_checks('master-rec-dsp')
        self.assertEqual((code, r['master-rec-dsp'][0]), (0, 'PASS'), r)
        self.assertIn('4 decks', r['master-rec-dsp'][1])
        self.left_clean()

    def test_recording_with_a_hole(self):
        code, r = self.run_checks('master-rec-dsp', hole=True)
        self.assertEqual(code, 1)
        self.assertIn('1 holes', r['master-rec-dsp'][1])
        self.left_clean()

    def test_a_unit_in_use_is_left_alone(self):
        with self.assertRaises(hil.InUse):
            self.run_checks('screenshot', busy=True)
        self.assertEqual(self.player.locks_written, [])

    def test_skips(self):
        with mock.patch.object(hil.Unit, 'four', lambda u: False):
            code, r = self.run_checks('qa-format-matrix')
            self.assertEqual((code, r['qa-format-matrix'][0]), (0, 'SKIP'))
            code, r = self.run_checks('qa-format-matrix', '--strict')
            self.assertEqual((code, r['qa-format-matrix'][0]), (1, 'FAIL'))

    def test_reports_are_written(self):
        code, r = self.run_checks('screenshot')
        self.assertEqual(code, 0, r)
        out = Path(self.report['out'])
        self.assertEqual(out.parent, Path(self.dir.name))
        self.assertTrue(json.loads((out / 'report.json').read_text())['ok'])
        self.assertIn('RESULT: PASS', (out / 'report.txt').read_text())
        self.assertEqual((out / 'hil-screen.png').read_bytes()[:4], b'\x89PNG')

    def test_unknown_check(self):
        with self.assertRaises(ValueError):
            self.run_checks('no-such-check')


class ScreenTest(unittest.TestCase):
    def test_captions(self):
        c = Canvas()
        c.box(0, 0, hw.WIDTH, hw.HEIGHT, hil.BLUE)
        c.caption('ADD TO PLAYLIST', 550, 293, 0xffff)
        self.assertEqual(c.picture().find('ADD TO PLAYLIST', 540, 286, 190, 30), 1)
        self.assertLess(c.picture().find('NO STEMS', 540, 286, 190, 30), .8)
        self.assertEqual(c.picture().find('ADD TO PLAYLIST', 540, 86, 190, 30), 0)

    def test_side_bar_focus_and_green_rows(self):
        c = Canvas()
        c.box(0, hil.RAIL_Y + 2 * hil.RAIL_ITEM, hil.RAIL_W, hil.RAIL_ITEM, hil.RAIL_SELECTED)
        c.box(hil.RAIL_W, hil.LIST_Y + hil.ROW_H, 600, hil.ROW_H, hil.KEY_ROW)
        c.box(hil.RAIL_W, hil.LIST_Y, 600, hil.ROW_H, hil.BLUE)
        c.box(hil.RAIL_W, hil.LIST_Y, 4, hil.ROW_H, hil.rgb(hil.KEY_GREEN))
        u = hil.Unit(None, hil.build_parser().parse_args(['--host', 'x']))
        self.assertFalse(u.rail_focused(c.picture()))
        self.assertEqual(u.green_rows(c.picture(), 3), [True, True, False])
        c.box(0, hil.RAIL_Y + 2 * hil.RAIL_ITEM, hil.RAIL_W, hil.RAIL_ITEM, hil.BLUE)
        self.assertTrue(u.rail_focused(c.picture()))

    def test_classic_lanes(self):
        c = Canvas()
        for x in (200, 275, 350, 500, 575, 650):
            c.box(x, 22, 2, 4, 0xf800)
        c.box(400, 22, 2, 4, 0xf800)                # the playhead
        spacing, phase = hil.lane_grid(hil.bar_marks(c.picture(), 20, 30))
        self.assertAlmostEqual(spacing, 75, places=3)
        self.assertAlmostEqual(phase, 25, places=3)
        self.assertIsNone(hil.lane_grid([200, 275, 350]))
        drift, errors = hil.lane_errors([1.3, 0, -1.7, -2.9])       # measured on a unit: the capture's own drift
        self.assertAlmostEqual(drift, -1.43, places=2)
        self.assertLess(max(map(abs, errors)), .3)
        self.assertGreater(max(map(abs, hil.lane_errors([0, 0, 5, 0])[1])), 1.5)
        self.assertIsNone(hil.lane_grid([200, 275, 380, 425, 500]))

    def test_names(self):
        self.assertEqual(hil.label_of('/m/QA06_FLAC_NOSTEM_a.flac'), ('FLAC', False))
        self.assertEqual(hil.label_of('/m/QA04_WAV_STEMS_b.wav'), ('WAV', True))
        self.assertEqual(hil.label_of('/m/A - B.m4a'), ('AAC', None))


class CommandTest(unittest.TestCase):
    def test_wrong_use(self):
        with contextlib.redirect_stderr(io.StringIO()) as err:
            for argv in ([], ['--host', 'x', '--ota-file', '/no/such/file']):
                with mock.patch.dict(hil.os.environ, {}, clear=True), self.assertRaises(SystemExit) as stop:
                    hil.main(argv)
                self.assertEqual(stop.exception.code, 2)
        self.assertIn('no such file', err.getvalue())

    def test_list(self):
        with contextlib.redirect_stdout(io.StringIO()) as out:
            self.assertEqual(hil.main(['--list']), 0)
        self.assertEqual(out.getvalue().split(), list(hil.ALL_CHECKS))


if __name__ == '__main__':
    unittest.main()
