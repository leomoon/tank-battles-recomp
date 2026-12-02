import json,os,socket,subprocess,sys,tempfile,threading,time,unittest
from pathlib import Path
from relay_delay_proxy import conditions
ROOT=Path(__file__).resolve().parents[1]

class PacketConditions(unittest.TestCase):
 def test_bounds_and_explicit_units(self):
  with tempfile.TemporaryDirectory() as d:
   p=Path(d)/'conditions.json';p.write_text('{"delay_ms":25,"jitter_ms":3,"loss":0.1}')
   self.assertEqual(conditions(p),(25.,3.,.1))
   p.write_text('{"loss":2}')
   with self.assertRaises(ValueError):conditions(p)

 @unittest.skipUnless(sys.platform.startswith('linux'),'Linux device binding fixture')
 def test_bidirectional_delay_and_live_configuration(self):
  with tempfile.TemporaryDirectory() as d,socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as echo,socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as client:
   path=Path(d)/'conditions.json';path.write_text('{"delay_ms":30}')
   echo.bind(('127.0.0.1',0));echo.settimeout(.1)
   client.bind(('127.0.0.1',0));client.settimeout(2)
   with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as reserve:
    reserve.bind(('127.0.0.1',0));port=reserve.getsockname()[1]
   stop=threading.Event()
   def reflect():
    while not stop.is_set():
     try:data,address=echo.recvfrom(1201);echo.sendto(data,address)
     except socket.timeout:pass
   worker=threading.Thread(target=reflect);worker.start()
   proxy=subprocess.Popen([sys.executable,str(ROOT/'scripts/relay_delay_proxy.py'),'--listen',f'127.0.0.1:{port}','--remote',f'127.0.0.1:{echo.getsockname()[1]}','--device','lo','--conditions',str(path)],stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
   try:
    time.sleep(.2);self.assertIsNone(proxy.poll())
    begin=time.monotonic();client.sendto(b'opaque-fixture',('127.0.0.1',port))
    self.assertEqual(client.recv(1201),b'opaque-fixture');self.assertGreaterEqual(time.monotonic()-begin,.05)
    pending=path.with_suffix('.tmp');pending.write_text('{"delay_ms":0}');pending.replace(path);time.sleep(.15)
    client.sendto(b'updated',('127.0.0.1',port));self.assertEqual(client.recv(1201),b'updated')
   finally:
    proxy.terminate();proxy.communicate(timeout=3);stop.set();worker.join()
