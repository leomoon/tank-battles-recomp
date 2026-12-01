#!/usr/bin/env python3
"""Start isolated relay-enabled RPCN with synthetic A/B accounts for gameplay tests.

No public server or existing database is accessed. Profiles are fixture-only.
"""
import argparse
from pathlib import Path
import shutil
import signal
import socket
import ssl
import struct
import subprocess
import time
ROOT=Path(__file__).resolve().parents[1]
HEADER=struct.Struct('<BHIQ')
def exact(s,n):
    result=b''
    while len(result)<n:
        part=s.recv(n-len(result))
        if not part: raise EOFError()
        result+=part
    return result

def receive(s):
    kind,command,length,request=HEADER.unpack(exact(s,15))
    assert 15<=length<=65536
    return kind,command,request,exact(s,length-15)

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root',required=True,type=Path)
    parser.add_argument('--server',type=Path,default=ROOT/'server/target/debug/rpcn')
    args=parser.parse_args();root=args.root.resolve()
    if root.exists() and any(root.iterdir()): raise SystemExit('Use a new empty fixture directory')
    root.mkdir(parents=True,exist_ok=True)
    for cfg in (ROOT/'server').glob('*.cfg'): shutil.copy2(cfg,root/cfg.name)
    subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',str(root/'key.pem'),'-out',str(root/'cert.pem'),'-subj','/CN=RPCN-local-fixture','-addext','subjectAltName=IP:127.0.0.2','-days','2'],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
    with socket.socket() as s:s.bind(('127.0.0.2',0));port=s.getsockname()[1]
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as s:s.bind(('127.0.0.2',0));udp_port=s.getsockname()[1]
    config=(root/'rpcn.cfg').read_text().replace('Host=0.0.0.0','Host=127.0.0.2').replace('HostIPv6=::','HostIPv6=invalid').replace('Port=31313',f'Port={port}')
    config+=f'\nrelay_udp_bind=127.0.0.2:{udp_port}\nrelay_udp_public_host=127.0.0.2\nrelay_udp_public_port={udp_port}\n'
    (root/'rpcn.cfg').write_text(config)
    with (root/'server.log').open('w') as log:
        server=subprocess.Popen([str(args.server.resolve())],cwd=root,stdout=log,stderr=log)
        def stop(*_):server.terminate()
        signal.signal(signal.SIGTERM,stop);signal.signal(signal.SIGINT,stop)
        context=ssl.create_default_context(cafile=str(root/'cert.pem'))
        def connect():
            stream=context.wrap_socket(socket.create_connection(('127.0.0.2',port),timeout=3),server_hostname='127.0.0.2')
            assert receive(stream)==(3,0,0,struct.pack('<I',34));return stream
        def command(s,code,fields):
            body=b''.join(field.encode()+b'\0' for field in fields);s.sendall(HEADER.pack(0,code,15+len(body),1)+body)
            while True:
                kind,cmd,request,body=receive(s)
                if kind==1:assert (cmd,request)==(code,1);return body
        try:
            deadline=time.monotonic()+10
            while True:
                try:
                    with connect():break
                except OSError:
                    if server.poll() is not None or time.monotonic()>deadline:raise
                    time.sleep(.05)
            for letter in 'ABCD':
                npid=f'Relay{letter}'
                with connect() as stream:assert command(stream,2,[npid,'fixture-password-only',npid,'https://example.invalid/avatar',f'{npid}@example.invalid'])==b'\0'
                profile=root/f'{letter}.ini';profile.write_text(f'endpoint=127.0.0.2:{port}\nnpid={npid}\npassword=fixture-password-only\nca=cert.pem\n');profile.chmod(0o600)
            for owner,friend in [('A','B'),('B','A')]:
                with connect() as stream:
                    assert command(stream,0,[f'Relay{owner}','fixture-password-only',''])[0]==0
                    assert command(stream,8,[f'Relay{friend}'])[0]==0
            (root/'ready').write_text(f'127.0.0.2:{port}\n')
            print(f'Relay fixture ready: {root}; accounts RelayA and RelayB are friends',flush=True)
            server.wait()
        finally:
            server.terminate()
            try:server.wait(timeout=5)
            except subprocess.TimeoutExpired:server.kill();server.wait()
if __name__=='__main__':main()
