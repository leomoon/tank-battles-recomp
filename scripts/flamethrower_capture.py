#!/usr/bin/env python3
"""Portable offline flamethrower launch and scene capture requests (Python 3.11+)."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import math
import time
import threading
import tomllib

ROOT = Path(__file__).resolve().parents[1]
PHASES = ('idle', 'flame-start', 'sustained-flame', 'release')


def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            h.update(block)
    return h.hexdigest()


def completed(directory, label):
    """A done marker alone cannot certify a truncated capture."""
    for frame in range(3):
        stem = directory / f'{label}-{frame:03}'
        if Path(str(stem)+'.done').read_text() != 'complete\n':
            raise ValueError('Invalid completion marker: '+str(stem))
        for suffix in ('.initial', '.scope', '.methods'):
            p = Path(str(stem)+suffix)
            if not p.is_file() or not p.stat().st_size:
                raise ValueError('Missing or empty capture: '+str(p))
        if Path(str(stem)+'.methods').stat().st_size % 12:
            raise ValueError('Truncated method record: '+str(stem))


def request(output, label, timeout=30):
    if not re.fullmatch(r'[A-Za-z0-9-]{1,48}', label):
        raise ValueError('Label needs 1..48 alphanumeric or hyphen characters')
    directory = output / 'rsx'
    if not directory.is_dir():
        raise ValueError('Launch a traced session first')
    if len(list(directory.glob('*.scope'))) >= 48:
        raise ValueError('Session limit reached (16 three-flip requests); launch a fresh session')
    if any(directory.glob(label+'-*')):
        raise ValueError('Label already used; use a unique repetition suffix')
    manifest = json.loads((output/'manifest.json').read_text())
    if not manifest['trace']:
        raise ValueError('This session has tracing disabled')
    # Exclusive lock prevents another terminal from replacing an active request.
    lock = directory/'request.lock'
    with lock.open('x') as stream:
        stream.write(label+'\n')
    try:
        for name in ('textures', 'gpu'):
            target=output/name
            if target.is_dir():
                (target/label).mkdir()
                (target/'request').write_text(label+'\n')
        temporary = directory/'request.tmp'
        temporary.write_text(label+'\n')
        temporary.replace(directory/'request')
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            if all((directory/f'{label}-{n:03}.done').exists() for n in range(3)):
                completed(directory, label)
                files = sorted(p for p in directory.iterdir() if p.is_file() and
                               (p.name.startswith(label+'-') or p.suffix == '.raw'))
                result = dict(label=label, files={p.name:dict(bytes=p.stat().st_size, sha256=digest(p)) for p in files},
                              scope='Three guest flips; ingress only, not a complete GPU replay')
                (output/(label+'.capture.json')).write_text(json.dumps(result, indent=2)+'\n')
                return result
            time.sleep(.1)
        raise TimeoutError('Incomplete capture: '+label+'; preserve files and use a new label')
    finally:
        for name in ('textures', 'gpu'):
            arm=output/name/'request'
            if arm.exists():
                arm.unlink()
        lock.unlink()


def require_policy(build):
    ninja = (build/'build.ninja').read_text()
    policies = re.findall(r'-DTB_DEVELOPER_DIAGNOSTICS=([01])\b', ninja)
    if not policies or set(policies) != {'1'}:
        raise ValueError('Use a Ninja build with diagnostics ON for both runtime and title')


def report(output):
    log = (output/'startup.log').read_text(errors='replace')
    manifest = json.loads((output/'manifest.json').read_text())
    grants = [line for line in log.splitlines() if '[flamethrower-diagnostic]' in line]
    backend = [line for line in log.splitlines() if any(key in line.lower() for key in
               ('using device', 'window swapchain', 'moltenvk', 'vulkan initialized'))]
    result = dict(collection=dict(spirv_modules=len(list((output/'gpu').glob('*.spv'))),
                  draw_payloads=len(list((output/'gpu').glob('*/*.vertices'))),
                  decoded_rgba=len(list((output/'textures').glob('*/*.rgba'))),
                  completed_scopes=len(list((output/'rsx').glob('*.done')))),
                  native_grant=any('native=1' in line for line in grants),
                  native_projectiles=any('event=native-projectile-created' in line for line in grants),
                  backend_evidence=backend[-32:], grant_evidence=grants[:16],
                  source_commit=manifest['source_commit'],
                  missing_fields=manifest['limits'])
    (output/'report.json').write_text(json.dumps(result, indent=2)+'\n')
    return result


def launch(args):
    from port import launch_environment
    from user_profiles import open_profile
    from boot_session import run_session
    build, output = args.build.resolve(), args.output.resolve()
    require_policy(build)
    if not output.is_relative_to(ROOT/'analysis/rendering'):
        raise ValueError('Output must be a fresh directory under analysis/rendering/')
    if not args.profile.resolve().is_relative_to(ROOT/'analysis'):
        raise ValueError('Use an isolated profile under analysis/')
    config = tomllib.loads((ROOT/'config.toml').read_text())
    content = args.content.resolve()
    executable = build/'TankBattlesRecomp'
    title = content/'USRDIR/EBOOT.elf'
    for p in (executable, title, content/'PARAM.SFO'):
        if not p.is_file():
            raise ValueError('Missing input: '+str(p))
    output.mkdir(parents=True, exist_ok=False, mode=0o700)
    metadata, profile_lock = open_profile(args.profile.resolve(), args.source_hdd.resolve(), content,
                                         config['game'].get('title_id', 'NPUB30154'), 'purchased', args.resume)
    env = launch_environment(config, str(content/'PARAM.SFO'), mounts=metadata['mounts'])
    for key in tuple(env):
        if key.startswith(('TB_', 'PS3RECOMP_', 'RSX_', 'VK_DRAW_', 'PAD_', 'SDL_')):
            env.pop(key)
    env.update(metadata['mounts'])
    env.update(TB_DIAGNOSTIC_FLAMETHROWER='1', TB_RENDER_SCALE='100', TB_FXAA='0',
               PS3RECOMP_VK_WINDOW='1', PS3RECOMP_VK_GUEST_PROGRAMS='1', VK_DRAW_BATCH='1',
               PS3_TITLE='Tank Battles flamethrower diagnostic', PS3RECOMP_FULLSCREEN='0')
    # Let SDL select the native macOS driver. No input injection or device filter.
    if args.trace:
        for name in ('rsx', 'shaders', 'textures', 'gpu'):
            (output/name).mkdir()
        env.update(TB_RSX_TRACE=str(output/'rsx'), RSX_ENGINE_SHADER_DUMP=str(output/'shaders'),
                   TB_FLAME_GPU_CAPTURE=str(output/'gpu'), TB_RSX_TEXTURE_CAPTURE=str(output/'textures'), TB_RSX_TEXTURE_CAPTURE_ARM=str(output/'textures/request'))
    if args.ordinary:
        env.pop('TB_DIAGNOSTIC_FLAMETHROWER', None)
    revision = subprocess.check_output(['git', 'rev-parse', 'HEAD'], cwd=ROOT, text=True).strip()
    changes = subprocess.check_output(['git', 'diff', 'HEAD', '--'], cwd=ROOT)
    manifest = dict(schema=1, source_commit=revision, tracked_diff_sha256=hashlib.sha256(changes).hexdigest(),
                    tracked_dirty=bool(changes), build_metadata_sha256=digest(build/'build.ninja'), host=dict(system=platform.system(), version=platform.version(), machine=platform.machine()),
                    executable_sha256=digest(executable), title_sha256=digest(title), diagnostics=1,
                    trace=args.trace, runner_sha256=digest(__file__), weapon_override=not args.ordinary, scenario=dict(mode='offline Battle', map='Field of War 1', tank='yellow slot 0',
                    humans=1, phases=PHASES, render_scale=100, fxaa=0, keyboard=True, controller=True),
                    environment={k:v for k,v in env.items() if k.startswith(('TB_', 'PS3RECOMP_', 'RSX_', 'VK_DRAW_'))},
                    limits=['GPU/driver, loaded MoltenVK version and drawable size require startup log/operator evidence',
                            'Geometry is post-fetch engine input; draw records precede target validation and do not prove GPU execution',
                            'Scene texture uploads preserve RGBA alpha when decoded; GPU-compressed uploads retain DDS blocks',
                            'Module bytes are recorded on successful engine shader creation; handles are process-local',
                            'No intermediate color/depth readbacks; record these gaps before comparison'])
    (output/'manifest.json').write_text(json.dumps(manifest, indent=2)+'\n')
    budget_stop = threading.Event()
    exceeded = threading.Event()
    watcher = None
    def started(process):
        nonlocal watcher
        def monitor():
            while not budget_stop.wait(1):
                total = sum(p.stat().st_size for p in output.rglob('*') if p.is_file())
                if total > 512 * 1024 * 1024:
                    exceeded.set()
                    process.terminate()
                    return
        watcher = threading.Thread(target=monitor, daemon=True)
        watcher.start()
    status, session = run_session([str(executable), str(title)], cwd=ROOT, env=env,
                                  timeout=args.timeout, log_path=output/'startup.log', on_start=started)
    budget_stop.set()
    if watcher:
        watcher.join(timeout=2)
    session['output_budget_exceeded'] = exceeded.is_set()
    session['output_budget_bytes'] = 512 * 1024 * 1024
    (output/'session.json').write_text(json.dumps(session, indent=2)+'\n')
    # Keep the profile lock alive until the child exits.
    profile_lock.close()
    report(output)
    return status


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    p = commands.add_parser('launch')
    for name in ('build', 'output', 'profile', 'content', 'source-hdd'):
        p.add_argument('--'+name, type=Path, required=True)
    p.add_argument('--resume', action='store_true')
    p.add_argument('--trace', action='store_true')
    p.add_argument('--ordinary', action='store_true', help='Disable the grant for the ordinary-weapon control run')
    p.add_argument('--timeout', type=float, default=600)
    p = commands.add_parser('request')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--label', required=True)
    p.add_argument('--timeout', type=float, default=30)
    p = commands.add_parser('report')
    p.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if args.command == 'report':
        print(json.dumps(report(args.output), indent=2))
        return 0
    if not math.isfinite(args.timeout) or not 0 < args.timeout <= (1800 if args.command == 'launch' else 60):
        parser.error('Timeout must be positive and at most 1800s (launch) or 60s (request)')
    try:
        if args.command == 'launch':
            return launch(args)
        print(json.dumps(request(args.output, args.label, args.timeout), indent=2))
        return 0
    except (OSError, ValueError, TimeoutError) as error:
        parser.exit(1, str(error)+'\n')


if __name__ == '__main__':
    raise SystemExit(main())
