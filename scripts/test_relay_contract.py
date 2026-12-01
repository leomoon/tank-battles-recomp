#!/usr/bin/env python3
"""Build independent Rust/C++ relay wire probes, optionally checking native dependencies."""
import argparse
from pathlib import Path
import shlex
import struct
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / 'tests/rpcn/relay'

def run(args):
    return subprocess.check_output([str(x) for x in args], text=True).strip()

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--dependencies', action='store_true')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='rpcn-relay-contract-') as directory:
        tmp = Path(directory)
        run(['c++', '-std=c++20', '-Wall', '-Wextra', '-Werror', FIXTURES/'contract.cpp', '-o', tmp/'cpp'])
        run(['rustc', '--edition=2024', '-Dwarnings', FIXTURES/'contract.rs', '-o', tmp/'rust'])
        expected = (FIXTURES/'endpoints.hex').read_text().strip()
        for exe in ('cpp', 'rust'):
            assert run([tmp/exe, FIXTURES/'endpoints.hex']) == expected
        def record(flags=3, host=b'relay.example', port=3659, url=b'wss://relay.example/custom/path'):
            return (struct.pack('<HH', flags, len(host)) + host + struct.pack('<HH', port, len(url)) + url).hex()
        for n, data in enumerate((record(flags=4), record(port=0), record(host=b'0.0.0.0'), record(host=b'a/b'),
                                  record(url=b'ws://relay.example/path'), record(url=b'wss://user:pass@relay.example/path'),
                                  record(url=b'wss://relay.example/path?ticket=secret'), record(url=b'wss://relay.example'),
                                  record(flags=1), record(flags=2), record(host=b'a'*254))):
            invalid = tmp / f'invalid-{n}.hex'
            invalid.write_text(data)
            for exe in ('cpp', 'rust'):
                result = subprocess.run([str(tmp/exe), str(invalid)], capture_output=True)
                assert result.returncode != 0, (exe, n)
        if args.dependencies:

            flags = shlex.split(run(['pkg-config', '--cflags', '--libs', 'libcurl', 'openssl']))
            run(['c++', '-std=c++20', FIXTURES/'dependencies.cpp', '-o', tmp/'dependencies', *flags])
            run([tmp/'dependencies'])
    print('PASS: Rust/C++ endpoint contract and truncation checks' + ('; native dependency probe' if args.dependencies else ''))

if __name__ == '__main__':
    main()
