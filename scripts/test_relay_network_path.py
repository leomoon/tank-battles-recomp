"""Linux-only socket isolation checks for the diagnostic preload."""
import os,shutil,socket,subprocess,sys,tempfile,threading,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
@unittest.skipUnless(sys.platform.startswith('linux'),'Linux diagnostic preload')
class NetworkPath(unittest.TestCase):
 def test_loopback_redirection_and_missing_device_fail_closed(self):
  compiler=shutil.which('cc')
  if not compiler:self.skipTest('C compiler required')
  with tempfile.TemporaryDirectory() as d,socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as echo:
   library=Path(d)/'path.so'
   subprocess.run([compiler,'-shared','-fPIC',str(ROOT/'tests/rpcn/relay/network_path.c'),'-ldl','-o',str(library)],check=True)
   echo.bind(('127.0.0.1',0));echo.settimeout(3)
   errors=[]
   def reflect():
    try:data,address=echo.recvfrom(128);echo.sendto(data,address)
    except Exception as error:errors.append(error)
   thread=threading.Thread(target=reflect);thread.start()
   env={**os.environ,'LD_PRELOAD':str(library),'TB_TEST_NETWORK_DEVICE':'lo','TB_TEST_RELAY_PORT':'3659','TB_TEST_RELAY_PROXY':f'127.0.0.1:{echo.getsockname()[1]}'}
   try:
    subprocess.run([sys.executable,'-c',"import socket;s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.settimeout(2);s.connect(('198.18.0.1',3659));s.send(b'test');assert s.recv(128)==b'test'"],env=env,check=True,timeout=4)
   finally:thread.join()
   self.assertFalse(errors)
   env.pop('TB_TEST_RELAY_PROXY');env['TB_TEST_NETWORK_DEVICE']='tb-nonexistent'
   value=subprocess.run([sys.executable,'-c',"import socket;s=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);s.connect(('198.18.0.1',3659))"],env=env,capture_output=True,timeout=3)
   self.assertNotEqual(value.returncode,0)
