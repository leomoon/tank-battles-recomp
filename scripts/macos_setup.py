"""Apple tools installation and compatibility checks for the packaged builder."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from toolchain import macos_prerequisites


def install_apple_tools():
    if sys.platform != 'darwin':
        raise ValueError('Apple build tools can only be installed on macOS.')
    result = subprocess.run(['/usr/bin/xcode-select', '--install'], capture_output=True,
                            text=True, timeout=20)
    if result.returncode:
        detail = (result.stderr + result.stdout).strip()
        if 'already installed' in detail.lower():
            subprocess.run(['/usr/bin/open', 'x-apple.systempreferences:com.apple.Software-Update-Settings.extension'],
                           check=True, timeout=20)
            return 'Apple tools are installed. Check Software Update if an update is needed, then press Check Apple tools.'
        raise ValueError(f'Could not open Apple’s installer: {detail}')
    return 'Finish Apple’s installation window, then press Check Apple tools.'


def check_apple_tools():
    try:
        tools = macos_prerequisites()
        return True, f"Apple build tools ready (clang {tools['clang_version']}, SDK {tools['sdk_version']})."
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        return False, str(error)


def verify_compatibility(bundle, toolchain, workspace, source, prerequisite, execute=None):
    """Compile/link/run the synthetic PPU/SPU consumer with this Mac's tools.

    Cache success by runtime, toolchain and local Apple tool identity. No user
    game inputs are used; failures retain their full log for diagnosis.
    """
    root = Path(__file__).resolve().parents[1]
    bundle, workspace = Path(bundle), Path(workspace)
    identity = hashlib.sha256((bundle / 'manifest.json').read_bytes()
        + (toolchain.root / 'toolchain.json').read_bytes()
        + toolchain.toolchain_file.read_bytes()
        + json.dumps(prerequisite, sort_keys=True).encode()).hexdigest()
    base = workspace / 'compatibility'
    base.mkdir(parents=True, exist_ok=True)
    marker = base / (identity + '.ok')
    if marker.is_file():
        return
    check = Path(tempfile.mkdtemp(prefix='apple-tools-', dir=base))
    log = check / 'compatibility.log'
    command = [sys.executable, str(root / 'scripts/verify_runtime_consumer.py'),
               '--bundle', str(bundle), '--toolchain', str(toolchain.root),
               '--source', source, '--output', str(check / 'consumer')]
    print('[verify] Checking Apple tools against the bundled runtime before translation.', flush=True)
    if execute:
        # The setup engine owns this process group, including compiler children,
        # so Cancel stops the probe just like an ordinary build stage.
        try:
            execute([sys.executable, str(Path(__file__).resolve()), str(log), *command])
            status = 0
        except subprocess.CalledProcessError as error:
            status = error.returncode
    else:
        with log.open('w') as stream:
            status = subprocess.run(command, stdout=stream, stderr=subprocess.STDOUT).returncode
    if status:
        raise ValueError(f'Apple tools could not build and run the bundled runtime check. '
                         f'Check Apple tools in the builder. Log: {log}\n'
                         + log.read_text(errors='replace')[-2000:])
    marker.write_text('Native ARM64 runtime consumer passed.\n')


def run_logged(log, command):
    with Path(log).open('w') as output:
        process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, errors='replace')
        with process.stdout:
            for line in process.stdout:
                output.write(line)
                output.flush()
                print(line, end='', flush=True)
        return process.wait()


if __name__ == '__main__':
    raise SystemExit(run_logged(sys.argv[1], sys.argv[2:]))
