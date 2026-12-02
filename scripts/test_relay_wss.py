#!/usr/bin/env python3
"""Isolated TLS/WebSocket fault fixture for the native curl relay client."""
import argparse
import base64
import hashlib
from pathlib import Path
import socket
import ssl
import struct
import subprocess
import tempfile
import threading
import time


def exact(stream, length):
    data = bytearray()
    while len(data) < length:
        chunk = stream.recv(length - len(data))
        if not chunk:
            raise EOFError()
        data.extend(chunk)
    return bytes(data)


def read_frame(stream):
    first, second = exact(stream, 2)
    assert second & 128, 'clients must mask'
    length = second & 127
    if length == 126:
        length = struct.unpack('!H', exact(stream, 2))[0]
    elif length == 127:
        length = struct.unpack('!Q', exact(stream, 8))[0]
    assert length <= 65543
    mask = exact(stream, 4)
    body = exact(stream, length)
    return first, bytes(value ^ mask[index % 4] for index, value in enumerate(body))


def frame(body, opcode=2, final=True):
    length = len(body)
    head = bytes([(128 if final else 0) | opcode])
    if length < 126:
        head += bytes([length])
    elif length <= 65535:
        head += b'\x7e' + struct.pack('!H', length)
    else:
        head += b'\x7f' + struct.pack('!Q', length)
    return head + body


def allocation(url, udp=False):
    string = lambda value: struct.pack('<H', len(value)) + value.encode()
    flags = 3 if udp else 2
    return (b'\0' + b'a' * 16 + b'b' * 16 + struct.pack('<QHQIIHHH', 1, 1, 1, 60, 65507, 1200, flags, flags)
            + string('127.0.0.1' if udp else '') + struct.pack('<H', 9 if udp else 0) + string(url) + b'k' * 64 + b'p' * 8
            + struct.pack('<H', 32) + b't' * 32)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--runner', required=True)
    parser.add_argument('--runtime-runner')
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='relay-wss-') as directory:
        root = Path(directory)
        for name in ('good', 'wrong'):
            subprocess.run(['openssl', 'req', '-x509', '-newkey', 'rsa:2048', '-nodes', '-keyout', str(root / f'{name}.key'),
                            '-out', str(root / f'{name}.pem'), '-subj', '/CN=localhost', '-addext', 'subjectAltName=DNS:localhost', '-days', '1'],
                           check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        for mode in ('echo', 'wrong-host', 'wrong-ca', 'redirect', 'protocol', 'auth', 'text', 'oversize', 'stall', *(['reconnect', 'latency'] if args.runtime_runner else [])):
            errors = []
            context = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(root / 'good.pem', root / 'good.key')
            with socket.socket() as listener:
                listener.bind(('127.0.0.1', 0))
                listener.listen()
                listener.settimeout(10)
                port = listener.getsockname()[1]
                def server():
                    try:
                        if mode in ('reconnect', 'latency'):
                            with listener.accept()[0] as raw, context.wrap_socket(raw, server_side=True) as first:
                                first.settimeout(9)
                                header = bytearray()
                                while not header.endswith(b'\r\n\r\n'):
                                    header.extend(exact(first, 1))
                                key = next(line.split(':', 1)[1].strip() for line in header.decode().split('\r\n') if line.lower().startswith('sec-websocket-key:'))
                                accept = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest())
                                first.sendall(b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + b'\r\nSec-WebSocket-Protocol: rpcn-relay.v1\r\n\r\n')
                                assert read_frame(first)[1] == b'RLA1\x20\0' + b't' * 32
                                first.sendall(frame(b'RLA1\0') + frame(b'\x03\xe8', 8))
                        with listener.accept()[0] as raw, context.wrap_socket(raw, server_side=True) as stream:
                            stream.settimeout(9)
                            header = bytearray()
                            while not header.endswith(b'\r\n\r\n'):
                                header.extend(exact(stream, 1))
                                assert len(header) <= 16384
                            headers = dict(line.split(':', 1) for line in header.decode().split('\r\n')[1:] if ':' in line)
                            key = next(value.strip() for name, value in headers.items() if name.lower() == 'sec-websocket-key')
                            if mode == 'redirect':
                                stream.sendall(b'HTTP/1.1 302 Found\r\nLocation: wss://localhost:1/stolen\r\nContent-Length: 0\r\n\r\n')
                                return
                            accept = base64.b64encode(hashlib.sha1((key + '258EAFA5-E914-47DA-95CA-C5AB0DC85B11').encode()).digest())
                            protocol = b'wrong' if mode == 'protocol' else b'rpcn-relay.v1'
                            stream.sendall(b'HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + b'\r\nSec-WebSocket-Protocol: ' + protocol + b'\r\n\r\n')
                            if mode == 'protocol':
                                assert not stream.recv(1), 'ticket sent before protocol validation'
                                return
                            _, auth = read_frame(stream)
                            assert auth == b'RLA1\x20\0' + (b'q' if mode in ('reconnect', 'latency') else b't') * 32
                            if mode == 'stall':
                                assert read_frame(stream)[0] == 136
                                return
                            stream.sendall(frame(b'RLA1' + (b'\x01' if mode == 'auth' else b'\0')))
                            if mode == 'auth':
                                return
                            if mode == 'text':
                                stream.sendall(frame(b'wrong', 1))
                                return
                            if mode == 'oversize':
                                stream.sendall(frame(b'z' * 65544))
                                return
                            if mode == 'latency':
                                # Plain, immediate echoes: the runner times the worker's own scheduling.
                                for _ in range(21):
                                    opcode, data = read_frame(stream)
                                    while opcode == 138:
                                        opcode, data = read_frame(stream)
                                    stream.sendall(frame(data[:4] + data[14:24] + data[4:14] + data[24:]))
                                time.sleep(.05)
                                return
                            for expected in ((4,) if mode == 'reconnect' else (0, 4096, 65507)):
                                opcode, data = read_frame(stream)
                                while opcode == 138:
                                    assert data == b'ping'
                                    opcode, data = read_frame(stream)
                                assert opcode == 130
                                assert data[:4] == b'RLD1' and len(data) == 36 + expected
                                # Reverse the member identities for the echo. Split at both frame and TCP boundaries.
                                reply = data[:4] + data[14:24] + data[4:14] + data[24:]
                                split = min(50, len(reply))
                                wire = frame(reply[:split], final=False) + frame(b'ping', 9) + frame(reply[split:], opcode=0)
                                for offset in range(0, len(wire), 137):
                                    stream.sendall(wire[offset:offset + 137])
                            time.sleep(.05)
                    except (ssl.SSLError, ConnectionResetError, BrokenPipeError, EOFError) as error:
                        if mode == 'echo':
                            errors.append(error)
                    except Exception as error:
                        errors.append(error)
                thread = threading.Thread(target=server, daemon=True)
                thread.start()
                hostname = '127.0.0.1' if mode == 'wrong-host' else 'localhost'
                reply = root / 'allocation.bin'
                reply.write_bytes(allocation(f'wss://{hostname}:{port}/custom-relay', udp=mode in ('reconnect', 'latency')))
                ca = root / ('wrong.pem' if mode == 'wrong-ca' else 'good.pem')
                runner = [args.runtime_runner] if mode in ('reconnect', 'latency') else [args.runner]
                result = subprocess.run([*runner, str(reply), str(ca), *(['latency'] if mode == 'latency' else [])], capture_output=True, text=True, timeout=10)
                thread.join(timeout=10)
                assert not thread.is_alive(), mode
                assert not errors, (mode, errors, result.stderr)
                assert result.returncode == (0 if mode in ('echo', 'reconnect', 'latency') else 3), (mode, result.stdout, result.stderr)
                print(f'PASS: WSS {mode}' + (f' ({result.stdout.strip()})' if mode == 'latency' else ''), flush=True)


if __name__ == '__main__':
    main()
