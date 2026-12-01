#!/usr/bin/env python3
"""Game-free native relay negotiation tests against a loopback TLS fixture."""
import argparse
from pathlib import Path
import socket
import ssl
import struct
import subprocess
import tempfile
import threading

HEADER=struct.Struct('<BHIQ')
def exact(s,n):
    b=b''
    while len(b)<n:
        part=s.recv(n-len(b))
        if not part: raise EOFError()
        b+=part
    return b

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--session-runner',required=True)
    args=parser.parse_args()
    with tempfile.TemporaryDirectory(prefix='relay-tls-') as directory:
        tmp=Path(directory)
        subprocess.run(['openssl','req','-x509','-newkey','rsa:2048','-nodes','-keyout',str(tmp/'key.pem'),'-out',str(tmp/'cert.pem'),'-subj','/CN=localhost','-days','1'],check=True,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        for extension,malformed,cancel in ((False,False,False),(True,False,False),(True,True,False),(True,False,True)):
            context=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            context.load_cert_chain(tmp/'cert.pem',tmp/'key.pem')
            if extension: context.set_alpn_protocols(['rpcn-relay/1'])
            failures=[]
            with socket.socket() as listener:
                listener.bind(('127.0.0.1',0));listener.listen();listener.settimeout(10)
                port=listener.getsockname()[1]
                def server():
                    try:
                        with listener.accept()[0] as raw,context.wrap_socket(raw,server_side=True) as stream:
                            stream.settimeout(10)
                            assert stream.selected_alpn_protocol()==('rpcn-relay/1' if extension else None)
                            hello=struct.pack('<I',34)+(b'RLY1\x01\x00'+(b'\x04\x00' if malformed else b'\x03\x00') if extension else b'')
                            stream.sendall(HEADER.pack(3,0,15+len(hello),0)+hello)
                            if malformed:
                                try: assert not stream.recv(1)
                                except (ConnectionResetError,ssl.SSLError): pass
                                return
                            kind,command,length,request=HEADER.unpack(exact(stream,15));exact(stream,length-15)
                            assert (kind,command)==(0,0)
                            if cancel:
                                try: assert not stream.recv(1)
                                except (ConnectionResetError,ssl.SSLError): pass
                                return
                            body=b'\0FixturePlayer\0\0'+struct.pack('<QIIII',42,0,0,0,0)
                            stream.sendall(HEADER.pack(1,0,15+len(body),request)+body)
                            try:
                                header=exact(stream,15)
                                kind,command,length,request=HEADER.unpack(header);exact(stream,length-15)
                                assert command==1
                            except EOFError: pass
                    except Exception as error: failures.append(error)
                thread=threading.Thread(target=server,daemon=True);thread.start()
                profile=tmp/'profile.ini'
                profile.write_text(f'endpoint=localhost:{port}\nnpid=FixturePlayer\npassword=fixture-secret\nca=cert.pem\n')
                result=subprocess.run([args.session_runner,str(profile)]+(['--cancel'] if cancel else []),capture_output=True,text=True,timeout=15)
                thread.join(timeout=12)
                assert not thread.is_alive()
                assert not failures,failures
                assert result.returncode==(3 if malformed else 0),(result.stdout,result.stderr)
                if not malformed and not cancel: assert f'capabilities={3 if extension else 0}' in result.stdout,result.stdout
    print('PASS: stock and ALPN-negotiated native relay sessions')
if __name__=='__main__': main()
