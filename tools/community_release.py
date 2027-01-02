"""Build the player side of a community release from this source, and the resources both desktop apps share.

    bridge     compile the DECK 3/4 helper for one runtime, receiver and hub module
    sources    write the matching source archives
    resources  put the built parts into the resources of the pinned 0.8.0 release, and write the package record
    desktop    add what the app needs on the computer it is built on (Mac or Windows)
    record     bring release-source.json up to date with the checked-out source
    version    check that every place that names the version agrees (and matches --tag)

The parts that did not change since 0.8.0 (Doom, the network client, the Link helpers, the licence texts) are the
published 0.8.0 binaries, pinned by the SHA-256 of their archive. No firmware, boot key or game data goes in: the app
still gets those itself on the DJ's computer. .github/workflows/community-release.yml runs these steps.
"""
import argparse
import hashlib
import importlib.metadata
import io
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import tomllib
import urllib.request
import zipfile

APP = Path(__file__).resolve().parents[1]
TOOLKIT = APP / 'source/xdj-xz-toolkit'
QUAD = TOOLKIT / 'vendor/tools/xz_quad'
SHA_SOURCE = TOOLKIT / 'mods/audio/vendor/sha256'
BASE_SHA256 = '93fc60292a3e17b4840b33c61d90c0ab27453fc7c447823c141ee1e1034069d0'  # XZ-Mods-Builder-preview-win64.zip, 0.8.0
BASE_PROFILE_SHA256 = '4cf1d64c353e5994e2db9d66fccb2ba2ea5a7340f378a8ad7176a99ca693ce0e'
# 0.8.0's source archives for the parts that are still 0.8.0's.
RETAINED_ARCHIVES = {
    'licenses/xz-network-client-source.tar.gz': '4dab5be26c650f8992198ced75a5edd222d63ee4a810f6fb052c1d1c02cf3cd4',
    'licenses/source/xz-link-peer-source.tar.gz': '13f3fb66930a3ce4f09c99f7f40a107d6d872377c74c63476fcce7d9bc2e74a5',
}
ORCHESTRATOR_BRIDGE_MD5 = 'ff09ae2a229793f4b552e57d3e9a87ae'
ORCHESTRATOR_MODULE_MD5 = '5758787588f11479dbcca905f294ea69'
INFERENCE = ('inference.py', 'overcue_roles.py', 'overcue_flac_pack.py', 'grouped_stems.py', 'resample_source.py', 'stem_align.py',
             'stem_waveforms.py', 'live_stems_worker.py', 'raw4_render.py', 'models.json', 'models_four_stem.json')
UV_VERSION = '0.11.33'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def file_sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def encode(value):
    return (json.dumps(value, indent=2) + '\n').encode('utf-8')


def replace_once(data, pattern, value):
    data, count = re.subn(pattern, lambda m: m[1] + value.encode() + m[2], data)
    if count != 1:
        raise ValueError('Expected one pin for ' + pattern.decode())
    return data


def bridge(args):
    """The helper accepts only the runtime, receiver and module it is pinned to, so each build needs its own."""
    from elftools.elf.elffile import ELFFile
    args.output.mkdir(parents=True)
    runtime, receiver = args.runtime / 'libxz-mods-development.so', args.runtime / 'libxz-directfb-mods-test.so'
    contract = (QUAD / 'contract.h').read_bytes()
    for name, path in ((b'RUNTIME_SHA', runtime), (b'RECEIVER_SHA', receiver), (b'MODULE_SHA', args.module)):
        contract = replace_once(contract, rb'(#define ' + name + rb' ")[0-9a-f]{64}(")', file_sha(path))
    (args.output / 'contract.h').write_bytes(contract)
    for name in ('bridge.c', 'port_layout.h'):
        shutil.copyfile(QUAD / name, args.output / name)
    binary = args.output / 'xz-auto-bridge'
    subprocess.run([str(args.zig), 'cc', '-target', 'arm-linux-gnueabi.2.13', '-mcpu=cortex_a9', '-O2', '-std=c11', '-Wall', '-Wextra',
                    '-Werror', '-fno-pie', '-no-pie', '-I' + str(args.output), '-I' + str(SHA_SOURCE), str(args.output / 'bridge.c'),
                    str(SHA_SOURCE / 'sha256.c'), '-s', '-o', str(binary)], check=True)
    blob = binary.read_bytes()
    pins = {name: re.search(rf'#define {name} "([^"]+)"', contract.decode())[1]
            for name in ('RBP_SHA', 'RUNTIME_SHA', 'RECEIVER_SHA', 'MODULE_SHA', 'KERNEL_RELEASE')}
    if any(value.encode() not in blob for value in pins.values()):
        raise ValueError('The helper does not carry its pins')
    elf = ELFFile(io.BytesIO(blob))
    versions = {aux.name for _, group in elf.get_section_by_name('.gnu.version_r').iter_versions() for aux in group}
    if elf['e_machine'] != 'EM_ARM' or elf['e_flags'] & 0x400 or any(
            tuple(map(int, v[6:].split('.'))) > (2, 4) for v in versions if v.startswith('GLIBC_')):
        raise ValueError('The helper needs more than the player has')
    subprocess.run(['qemu-arm', '-cpu', 'cortex-a9', '/usr/arm-linux-gnueabi/lib/ld-linux.so.3', '--library-path',
                    '/usr/arm-linux-gnueabi/lib', str(binary), '--self-test'], check=True)
    (args.output / 'build.json').write_bytes(encode({'pins': pins, 'sha256': sha(blob), 'self_test_passed': True}))
    print('helper', sha(blob))


def toolkit_sources():
    names = subprocess.run(['git', 'ls-files', '-z', 'mods', 'vendor', 'helpers', 'LICENSE'], cwd=TOOLKIT, check=True,
                           capture_output=True, text=True).stdout.split('\0')
    return {name: (TOOLKIT / name).read_bytes() for name in sorted(filter(None, names))}


def sources(args):
    args.output.mkdir(parents=True)
    with zipfile.ZipFile(args.output / f'XZ-Mods-{app_version()}-source.zip', 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name, data in toolkit_sources().items():
            info = zipfile.ZipInfo(name, (2026, 1, 1, 0, 0, 0))
            info.compress_type, info.external_attr = zipfile.ZIP_DEFLATED, 0o644 << 16
            archive.writestr(info, data)
    # The hub module's kernel tree with this release's module and helper sources in place of 0.8.0's.
    overlay = {path.name: path.read_bytes() for path in QUAD.iterdir() if path.is_file()}
    with tarfile.open(args.hub_archive, 'r:gz') as old, tarfile.open(args.output / 'xz-hub-source.tar.gz', 'w:gz', compresslevel=6) as new:
        for member in old:
            name = member.name.removeprefix('./')
            if name in overlay:
                continue
            new.addfile(member, old.extractfile(member) if member.isfile() else None)
        for name, data in sorted(overlay.items()):
            info = tarfile.TarInfo(name)
            info.size, info.mode = len(data), 0o644
            new.addfile(info, io.BytesIO(data))
    for key, expected in RETAINED_ARCHIVES.items():
        source = args.retained / Path(key).name
        if file_sha(source) != expected:
            raise ValueError('Source archive differs from 0.8.0: ' + source.name)
        shutil.copyfile(source, args.output / source.name)
    for path in sorted(args.output.iterdir()):
        print(file_sha(path), path.name)


def resources(args):
    sys.path[:0] = [str(APP / 'tools'), str(TOOLKIT)]
    from builder.quad_payload import verified_files
    from source_offer import build_source_offer
    version, out = app_version(), args.output
    if file_sha(args.base) != BASE_SHA256:
        raise ValueError('The 0.8.0 package differs from the pinned one')
    prefix = 'XZ Mods Builder/resources/'
    with zipfile.ZipFile(args.base) as archive:
        for name in archive.namelist():
            relative = name.removeprefix(prefix)
            if name.endswith('/') or relative == name or not relative.startswith(('runtime/', 'licenses/', 'branding/', 'bootstrap.sh')) \
                    or relative.startswith('licenses/dependencies/'):
                continue
            target = (out / relative).resolve()
            if not target.is_relative_to(out.resolve()):
                raise ValueError('Unsafe path in the 0.8.0 package')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(archive.read(name))
    verified_files(out, BASE_PROFILE_SHA256)
    profile = json.loads((out / 'runtime/quad-package.json').read_bytes())
    receipt = json.loads((args.runtime / 'libxz-mods-development.json').read_text())
    helper, module = (args.bridge / 'xz-auto-bridge').read_bytes(), args.module.read_bytes()
    bootstrap = (TOOLKIT / 'vendor/tools/xz_runtime/orchestrator.sh').read_bytes()
    for old, data in ((ORCHESTRATOR_BRIDGE_MD5, helper), (ORCHESTRATOR_MODULE_MD5, module)):
        if bootstrap.count(old.encode()) != 2 or b'\r' in bootstrap:
            raise ValueError('The loader script does not name its helper files as expected')
        bootstrap = bootstrap.replace(old.encode(), hashlib.md5(data).hexdigest().encode())
    evidence = {
        'schema': 'xz-quad-build-evidence/1', 'source_commit': args.commit, 'hardware_acceptance': False,
        'runtime': {'sha256': receipt['sha256'], 'symbol_versions': receipt['symbol_versions']},
        'receiver': {'sha256': receipt['display_bridge']['sha256']},
        'bridge': {**json.loads((args.bridge / 'build.json').read_text()), 'source_sha256': file_sha(QUAD / 'bridge.c')},
        'module': {'sha256': sha(module), 'source_sha256': file_sha(QUAD / 'xz_hub_depth.c'), 'source_derived_import_crcs': True},
        'detach': {'sha256': profile['components']['detach']['sha256'], 'unchanged_since': '0.8.0'},
        'retained': 'Every other program in runtime/ is the published 0.8.0 binary.',
    }
    new = {
        'bootstrap.sh': bootstrap,
        'runtime/libxz-mods.so': (args.runtime / 'libxz-mods-development.so').read_bytes(),
        'runtime/libxz-receiver.so': (args.runtime / 'libxz-directfb-mods-test.so').read_bytes(),
        'runtime/xz-runtime-smoke': (args.runtime / 'runtime-smoke').read_bytes(),
        'runtime/settings-schema.json': (TOOLKIT / 'mods/settings-schema.json').read_bytes(),
        'runtime/quad/xz-auto-bridge': helper, 'runtime/quad/xz_hub_depth.ko': module,
        'runtime/quad/contract.h': (args.bridge / 'contract.h').read_bytes(),
        'licenses/xz-quad-build.json': encode(evidence),
    }
    if sha(new['runtime/libxz-mods.so']) != receipt['sha256'] or sha(new['runtime/libxz-receiver.so']) != receipt['display_bridge']['sha256']:
        raise ValueError('The runtime differs from its build record')
    archives = {'runtime/source.zip': file_sha(args.sources / f'XZ-Mods-{version}-source.zip'),
                **{key: file_sha(args.sources / Path(key).name) for key in ('licenses/xz-hub-source.tar.gz', *RETAINED_ARCHIVES)}}
    new['licenses/SOURCE-OFFER.txt'] = build_source_offer(version=version, source_commit=args.commit, repository=args.repository,
                                                          archives=archives, written_offer=False).encode('utf-8')
    # The player's decks 3 and 4 and the AAC stems decode with FAAD3, which 0.8.0 did not have.
    new['licenses/FAAD3-LGPL-2.1.txt'] = (TOOLKIT / 'mods/audio/vendor/faad3/COPYING').read_bytes()
    profile['payload']['licenses/FAAD3-LGPL-2.1.txt'] = 'licenses/FAAD3-LGPL-2.1.txt'
    for name, data in new.items():
        (out / name).write_bytes(data)
        profile['resources'][name] = sha(data)
    for component, name in (('runtime', 'runtime/libxz-mods.so'), ('receiver', 'runtime/libxz-receiver.so'),
                            ('bridge', 'runtime/quad/xz-auto-bridge'), ('module', 'runtime/quad/xz_hub_depth.ko')):
        profile['components'][component]['sha256'] = profile['resources'][name]
    receiver = profile['components']['receiver']
    receiver['source_paths'] = sorted({'vendor/tools/xz_runtime/' + path.name for path in (TOOLKIT / 'vendor/tools/xz_runtime').glob('xz_*.h')}
                                      | set(receiver['source_paths']))
    native = toolkit_sources()
    profile.update(source_commit=args.commit, bootstrap_utf8=bootstrap.decode('utf-8'), source_archives=archives,
                   source_files={name: sha(data) for name, data in native.items()})
    profile['contract']['sha256'] = profile['resources'][profile['contract']['path']]
    manifest = profile['runtime_manifest']
    manifest.pop('bundle_manifest_sha256', None)
    manifest.update(source_repository=args.repository, source_commit=args.commit, source_zip_sha256=archives['runtime/source.zip'],
                    runtime_sha256=receipt['sha256'], receiver_sha256=receipt['display_bridge']['sha256'],
                    bootstrap_sha256=sha(bootstrap), ota_runtime_smoke_sha256=profile['resources']['runtime/xz-runtime-smoke'],
                    settings_schema_sha256=profile['resources']['runtime/settings-schema.json'])
    raw = encode(profile)
    (out / 'runtime/quad-package.json').write_bytes(raw)
    (out / 'runtime/manifest.json').write_bytes(encode({**manifest, 'quad_package_sha256': sha(raw)}))
    (out / 'inference').mkdir()
    for name in INFERENCE:
        shutil.copyfile(TOOLKIT / 'builder' / name, out / 'inference' / name)
    registry = json.loads((TOOLKIT / 'builder/models.json').read_text(encoding='utf-8'))
    for name, record in registry['licenses'].items():
        (out / 'licenses' / (name + '.txt')).write_text(record['text'], encoding='utf-8')
    verified_files(out, sha(raw))
    print(sha(raw))


def desktop(args):
    import certifi
    system = {('Darwin', 'arm64'): 'aarch64-apple-darwin', ('Darwin', 'x86_64'): 'x86_64-apple-darwin',
              ('Windows', 'AMD64'): 'x86_64-pc-windows-msvc'}[platform.system(), platform.machine()]
    windows = os.name == 'nt'
    res = args.resources
    shutil.copyfile(certifi.where(), res / 'cacert.pem')
    for name in ('certifi', 'truststore', 'cryptography', 'cffi', 'pyinstaller', 'pycdlib', 'inflate64'):
        distribution = importlib.metadata.distribution(name)
        for item in distribution.files or []:
            if any(word in item.name.lower() for word in ('license', 'copying', 'notice')):
                original = Path(distribution.locate_file(item))
                if original.is_file():
                    target = res / 'licenses/dependencies' / name / str(item).replace('..', '_')
                    target.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(original, target)
    asset = f'uv-{system}.' + ('zip' if windows else 'tar.gz')
    url = f'https://github.com/astral-sh/uv/releases/download/{UV_VERSION}/{asset}'
    expected = urllib.request.urlopen(url + '.sha256', timeout=60).read().decode().split()[0]
    data = urllib.request.urlopen(url, timeout=120).read()
    if sha(data) != expected:
        raise ValueError('uv differs from its published checksum')
    uv = res / ('uv.exe' if windows else 'uv')
    if windows:
        with zipfile.ZipFile(io.BytesIO(data)) as archive:
            member, = [name for name in archive.namelist() if Path(name).name == 'uv.exe']
            uv.write_bytes(archive.read(member))
    else:
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            member, = [m for m in archive.getmembers() if m.isfile() and Path(m.name).name == 'uv']
            uv.write_bytes(archive.extractfile(member).read())
        uv.chmod(0o755)
    (res / 'uv-source.json').write_bytes(encode({'version': UV_VERSION, 'url': url, 'archive_sha256': expected, 'executable_sha256': file_sha(uv)}))
    suffix = '.exe' if windows else ''
    for script, name in (('build_audio_helper.py', 'xz-audio-helper'), ('build_overcue_check.py', 'xz-overcue-check')):
        subprocess.run([sys.executable, str(TOOLKIT / 'builder' / script), '--zig', str(args.zig), '--output', str(res / (name + suffix))], check=True)
        (res / (name + '.pdb')).unlink(missing_ok=True)
    if not windows:
        shutil.copyfile(APP / 'tools/uninstall_macos.command', res / 'uninstall_macos.command')
        (res / 'uninstall_macos.command').chmod(0o755)
    profile = file_sha(res / 'runtime/quad-package.json')
    subprocess.run([sys.executable, str(APP / 'tools/build_backend.py'), '--toolkit', str(TOOLKIT), '--quad-profile-sha256', profile], check=True)
    if not windows:
        sign(res)
    for path in res.rglob('*'):
        if path.is_file() and (path.suffix.lower() in ('.key', '.upd', '.wad', '.pth', '.ckpt', '.safetensors')
                               or path.name in ('rbp', 'rbp.patched', 'autoexec.bin', 'imagedata.dat', 'XDJXZ_v126.zip')):
            raise ValueError('A release never contains ' + path.name)


def sign(res):
    """Ad-hoc signatures: Apple Silicon runs nothing without one."""
    magic = (b'\xcf\xfa\xed\xfe', b'\xce\xfa\xed\xfe', b'\xca\xfe\xba\xbe')
    found = []
    for path in sorted(res.rglob('*')):
        if path.is_file() and not path.is_symlink() and not any(p.suffix == '.framework' for p in path.parents):
            with path.open('rb') as stream:
                if stream.read(4) in magic:
                    found.append(path)
    found += [path for path in res.rglob('*.framework') if not path.is_symlink()]
    for path in found:
        subprocess.run(['/usr/bin/codesign', '--force', '--sign', '-', str(path)], check=True, capture_output=True)


def app_version():
    return json.loads((APP / 'src-tauri/tauri.conf.json').read_text(encoding='utf-8'))['version']


def version(args):
    expected = app_version()
    package = tomllib.loads((APP / 'src-tauri/Cargo.toml').read_text(encoding='utf-8'))['package']
    lock = tomllib.loads((APP / 'src-tauri/Cargo.lock').read_text(encoding='utf-8'))['package']
    notes = json.loads((APP / 'release-notes.json').read_text(encoding='utf-8'))['releases'][0]
    found = {
        'Cargo.toml': package['version'],
        'Cargo.lock': next(p['version'] for p in lock if p['name'] == package['name']),
        'service.py': re.search(r"^VERSION='([^']+)'", (TOOLKIT / 'builder/service.py').read_text(encoding='utf-8'), re.M)[1],
        'release-notes.json': notes['version'],
        'release-source.json': json.loads((APP / 'release-source.json').read_text())['version'],
        'CHANGELOG.md': re.search(r'^## (\S+) - ', (APP / 'CHANGELOG.md').read_text(encoding='utf-8'), re.M)[1],
        **{f'ui/index.html {i}': v for i, v in enumerate(re.findall(r'data-app-version>([^<]+)', (APP / 'ui/index.html').read_text(encoding='utf-8')))},
    }
    if args.tag:
        found['tag'] = args.tag.removeprefix('v')
    wrong = {name: value for name, value in found.items() if value != expected}
    if wrong:
        raise SystemExit(f'Version {expected} expected: {wrong}')
    if args.notes:
        sections = (('features', 'New features'), ('fixes', 'Bug fixes'), ('changes', 'Other changes'), ('requirements', 'Known limitations and setup'))
        args.notes.write_text('\n\n'.join('## ' + title + '\n' + '\n'.join('- ' + line for line in notes[field])
                                          for field, title in sections if notes.get(field)) + '\n', encoding='utf-8')
    print(expected)


def record(args):
    path = APP / 'release-source.json'
    data = json.loads(path.read_text())
    tracked = subprocess.run(['git', 'ls-files', '-z', '.'], cwd=TOOLKIT, check=True, capture_output=True, text=True).stdout.split('\0')
    files = {name: file_sha(TOOLKIT / name) for name in sorted(filter(None, tracked))}
    data.update(version=app_version(), source_repository=args.repository, matching_archive=f'XZ-Mods-{app_version()}-source.zip', files=files)
    for side in ('native_source', 'builder_source'):
        data[side].update(repository=args.repository)
        data[side].pop('commit', None)
        if args.commit:
            data[side]['commit'] = args.commit
    # The build writes these; a hash of an unbuilt runtime would be a wrong one.
    for name in ('runtime_sha256', 'receiver_sha256', 'native_source_archive_sha256'):
        data.pop(name, None)
    if args.resources:
        manifest = json.loads((args.resources / 'runtime/manifest.json').read_text())
        data.update(runtime_sha256=manifest['runtime_sha256'], receiver_sha256=manifest['receiver_sha256'],
                    native_source_archive_sha256=manifest['source_zip_sha256'])
    path.write_bytes(encode(data))
    print(len(files), 'files')


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    commands = parser.add_subparsers(dest='command', required=True)

    def command(name, function, *names, **optional):
        sub = commands.add_parser(name)
        sub.set_defaults(run=function)
        for option in names:
            sub.add_argument('--' + option, type=Path, required=True)
        return sub

    command('bridge', bridge, 'runtime', 'module', 'zig', 'output')
    command('sources', sources, 'hub-archive', 'retained', 'output')
    sub = command('resources', resources, 'base', 'runtime', 'bridge', 'module', 'sources', 'output')
    for option in ('commit', 'repository'):
        sub.add_argument('--' + option, required=True)
    command('desktop', desktop, 'resources', 'zig')
    sub = command('record', record)
    sub.add_argument('--repository', required=True)
    sub.add_argument('--commit')
    sub.add_argument('--resources', type=Path)
    sub = command('version', version)
    sub.add_argument('--tag')
    sub.add_argument('--notes', type=Path)
    args = parser.parse_args()
    args.run(args)


if __name__ == '__main__':
    main()
