"""Bring the navigation videos up to date without the Blender model they were made with.

    python tools/refresh_nav_videos.py --captures <new nav-capture dir> [--flow GLOB] [--jobs N]

tools/build_nav_videos.py needs the control clips, OpticMystic's 3D renders of the XDJ-XZ, which are not in this
repository. They are in the published videos, though: the right half of each is the render, with the player's screen on
the display where the camera sees it. This tool keeps those renders and puts the screens of the new capture in: on the left
at full size, and on the display in the close-up, at the place VIEWS gives for that camera. Steps and captions come from the
new capture. A flow that uses its controls at other times than before, or has no video yet, cannot be refreshed; it is named
and left alone.

VIEWS was measured from the videos themselves: the same screen stands in both halves of every frame.
"""
import argparse
from concurrent.futures import ProcessPoolExecutor
import fnmatch
import json
from pathlib import Path
import shutil
import subprocess
import sys

import build_nav_videos as base

ROOT, H, SCREEN_W, PANE = base.ROOT, base.H, base.SCREEN_W, base.PANE
RENDERS = "OpticMystic's 3D renders from the videos of XZ Mods 0.8.0 (tools/refresh_nav_videos.py)"
# The display's corners (top left, top right, bottom right, bottom left) in the right half, for every close-up that shows it.
VIEWS = {
    'back': [[-1053.4, 189.8], [39.3, 189.8], [-2.4, 930.8], [-1320.9, 930.8]],
    'browse': [[83.2, 325.1], [1131.3, 325.4], [1300.8, 1053.4], [53.4, 1053.2]],
    'info': [[-407.5, 325.2], [642.0, 324.1], [711.1, 1050.2], [-529.5, 1053.2]],
    'load': [[-1021.6, -331.0], [77.3, -331.0], [41.5, 300.8], [-1193.9, 300.8]],
    'menu': [[-654.3, 325.0], [396.4, 325.1], [427.5, 1053.3], [-824.4, 1056.1]],
    'rotary-selector': [[-783.8, 92.1], [46.2, 92.1], [17.3, 613.5], [-935.7, 613.5]],
    'tag-list': [[-161.3, 325.2], [886.0, 325.1], [1015.6, 1057.3], [-240.0, 1057.4]],
    'touch-screen': [[54.9, 129.2], [425.1, 129.2], [440.7, 348.7], [39.4, 348.7]],
    'track-filter': [[-948.5, -96.4], [57.5, -96.4], [22.6, 521.0], [-1171.3, 521.0]],
}


def controls(timeline, clips):
    """What assign_clips needs of the control clips' manifest: the timeline's name for each control."""
    known = {clip: {'timeline_control': []} for clip in clips}
    for name in dict.fromkeys(event['control'] for event in timeline):
        clip = name.lower().replace(' deck performance pad ', '-pad-').replace(' deck ', '-').replace(' ', '-').replace('/', '-')
        if clip in known: known[clip]['timeline_control'].append(name)
    return {'controls': known}


class View:
    """One camera: puts a screen on its display."""

    def __init__(self, clip):
        import cv2
        import numpy as np
        source = np.float32([[0, 0], [SCREEN_W, 0], [SCREEN_W, H], [0, H]])
        self.matrix = cv2.getPerspectiveTransform(source, np.float32(VIEWS[clip]))
        glass = np.zeros((PANE * 4, PANE * 4), np.uint8)
        cv2.fillPoly(glass, [np.int32(np.round(np.array(VIEWS[clip]) * 4))], 255)
        self.glass = (cv2.resize(glass, (PANE, PANE), interpolation=cv2.INTER_AREA).astype(np.float32) / 255)[:, :, None]

    def show(self, screen):
        import cv2
        return cv2.warpPerspective(screen, self.matrix, (PANE, PANE), flags=cv2.INTER_AREA)


def refresh(flow, captures, media):
    import cv2
    import numpy as np
    from PIL import Image
    entry, folder = media['flows'][flow], Path(captures) / flow
    timeline = json.loads((folder / 'timeline.json').read_text())
    frames = json.loads((folder / 'frames.json').read_text())
    gestures = base.assign_clips(base.gestures(timeline), controls(timeline, entry['clips']))
    clips = sorted({g.clip for g in gestures if g.clip})
    if clips != entry['clips'] or abs(frames['duration_ms'] / 1000 - entry['seconds']) > 0.02:
        return flow, None, f'it uses {clips} for {frames["duration_ms"]} ms, its video {entry["clips"]} for {entry["seconds"]} s'
    before = [(step['t_ms']) for step in entry['steps']]
    steps = base.steps(gestures)
    if [int(t) for t, _ in steps] != before:
        return flow, None, 'its steps come at other times than in its video'
    taps = [g for g in gestures if g.kind == 'touch']
    layouts, views, screens = base.layouts(gestures), {}, {}

    def screen_at(t):
        name = [f['frame'] for f in frames['frames'] if f['t_ms'] <= t][-1:] or [frames['frames'][0]['frame']]
        if name[0] not in screens:
            screens[name[0]] = cv2.imread(str(folder / name[0]), cv2.IMREAD_COLOR)[:, :, ::-1].copy()
        return base.ring_screen(screens[name[0]], taps, t)

    def shown(layout):
        """The camera whose display is in the picture. Two controls at once are always far from the display."""
        if len(layout) != 1 or layout[0] not in VIEWS: return None
        return views.setdefault(layout[0], View(layout[0]))

    old = cv2.VideoCapture(str(ROOT / 'ui' / entry['video']))
    video = ROOT / 'ui' / (entry['video'] + '.new.mp4')
    encoder = subprocess.Popen(
        ['ffmpeg', '-v', 'error', '-y', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-s', f'{base.W}x{H}', '-r', str(base.FPS), '-i', '-',
         '-an', '-c:v', 'libx264', '-preset', 'slower', '-tune', 'stillimage', '-crf', str(base.CRF), '-g', str(base.FPS * 10), '-threads', '2',
         '-pix_fmt', 'yuv420p', '-movflags', '+faststart', '-map_metadata', '-1', '-fflags', '+bitexact', '-flags:v', '+bitexact',
         str(video)], stdin=subprocess.PIPE)
    poster_at = min(frames['duration_ms'] - 1, (gestures[-1].up + 500) if gestures else 0)
    poster, count = None, 0
    while True:
        ok, picture = old.read()
        if not ok: break
        picture = picture[:, :, ::-1].copy()
        t = count * 1000 / base.FPS
        layout, previous, since = layouts[0][1], None, -1e9
        for start, item in layouts:
            if start <= t: previous, layout, since = layout, item, start
        screen, was = screen_at(t), picture[:, :SCREEN_W].copy()
        right = picture[:, SCREEN_W:].astype(np.float32)
        fading = previous is not None and previous != layout and t - since < base.FADE_MS
        if fading:      # both cameras are in the picture: exchange the difference, each by its share
            k = (t - since) / base.FADE_MS
            for camera, share in ((shown(previous), 1 - k), (shown(layout), k)):
                if camera: right += share * camera.glass * (camera.show(screen).astype(np.float32) - camera.show(was))
        elif shown(layout):
            camera = shown(layout)
            right = right * (1 - camera.glass) + camera.show(screen) * camera.glass
        picture[:, SCREEN_W:] = np.clip(right, 0, 255).astype(np.uint8)
        picture[:, :SCREEN_W] = screen
        picture[:, SCREEN_W:SCREEN_W + 2] = (34, 34, 34)
        encoder.stdin.write(picture.tobytes())
        if poster is None or t <= poster_at: poster = picture
        count += 1
    encoder.stdin.close()
    if encoder.wait() or count != int(round(frames['duration_ms'] * base.FPS / 1000)):
        video.unlink(missing_ok=True)
        return flow, None, f'its video has {count} pictures'
    video.replace(ROOT / 'ui' / entry['video'])
    Image.fromarray(poster).save(ROOT / 'ui' / entry['poster'], 'WEBP', quality=55, method=6)
    return flow, [dict(t_ms=int(t), text=text) for t, text in steps], ''


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--captures', type=Path, required=True)
    parser.add_argument('--flow', default='*')
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if not shutil.which('ffmpeg'): raise SystemExit('ffmpeg is not on PATH')
    subprocess.run([sys.executable, str(ROOT / 'tools/capture_manual_nav.py'), '--zig', 'unused', '--out', str(args.captures), '--check'], check=True)
    outputs = json.loads((args.captures / 'manifest.json').read_text())['outputs_sha256']
    media = json.loads(base.MEDIA.read_text(encoding='utf-8'))
    wanted = base.chapter_flows()
    flows = [flow for flow in sorted(wanted) if fnmatch.fnmatchcase(flow, args.flow)]
    left = [(flow, 'it has no video yet') for flow in flows if flow not in media['flows']]
    flows = [flow for flow in flows if flow in media['flows']]
    recorded = {flow: base.digest({name: outputs[name] for name in sorted(outputs) if name.startswith(flow + '/')}) for flow in flows}
    same = [flow for flow in flows if media['flows'][flow]['sha256']['capture'] == recorded[flow]
            and media['flows'][flow]['sha256']['script'] == base.text_sha256(ROOT / f'manual/nav/{flow}.json')]
    print(len(same), 'videos already show these screens')
    flows = [flow for flow in flows if flow not in same]
    for flow in flows:
        for kind in ('video', 'poster'):
            if base.sha256(ROOT / 'ui' / media['flows'][flow][kind]) != media['flows'][flow]['sha256'][kind]:
                raise SystemExit(f'{flow}: its {kind} is not the one nav-media.json records')
    with ProcessPoolExecutor(args.jobs) as pool:
        for flow, steps, problem in pool.map(refresh, flows, [args.captures] * len(flows), [media] * len(flows)):
            if problem:
                left.append((flow, problem))
                continue
            entry = media['flows'][flow]
            entry.update(steps=steps, renders=RENDERS)
            entry['sha256'].update(video=base.sha256(ROOT / 'ui' / entry['video']), poster=base.sha256(ROOT / 'ui' / entry['poster']),
                                   script=base.text_sha256(ROOT / f'manual/nav/{flow}.json'),
                                   capture=recorded[flow])
            print('refreshed', flow, flush=True)
    for flow, problem in left: print(f'NOT refreshed: {flow}: {problem}')
    for flow in set(media['flows']) - set(wanted):
        for kind in ('video', 'poster'): (ROOT / 'ui' / media['flows'][flow][kind]).unlink(missing_ok=True)
        del media['flows'][flow]
    if not left and args.flow == '*': media['capture_inputs_sha256'] = base.digest(base.capture_inputs())
    base.MEDIA.write_bytes((json.dumps(media, indent=1, sort_keys=True, ensure_ascii=False) + '\n').encode('utf-8'))
    raise SystemExit(bool(left))


if __name__ == '__main__':
    main()
