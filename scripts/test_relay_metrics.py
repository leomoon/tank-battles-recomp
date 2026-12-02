"""Check bounded diagnostic metadata and disabled-mode file behavior."""
import os,shutil,subprocess,tempfile,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
class RelayMetrics(unittest.TestCase):
 def test_trace_is_bounded_and_does_not_store_payload(self):
  cc=shutil.which('c++')
  if not cc:self.skipTest('C++ compiler required')
  with tempfile.TemporaryDirectory() as d:
   root=Path(d);source=root/'test.cpp';exe=root/'test';trace=root/'packet.trace'
   source.write_text('#include "rpcn/relay_metrics.h"\nint main(){const unsigned char p[]={83,69,67,82,69,84};for(int i=0;i<66000;++i)tb::rpcn::relay_packet_trace(0,p,sizeof p);}')
   subprocess.run([cc,'-std=c++20','-pthread','-I',str(ROOT),str(source),'-o',str(exe)],check=True)
   env={k:v for k,v in os.environ.items() if k!='TB_RELAY_PACKET_TRACE'}
   subprocess.run([str(exe)],check=True,env=env);self.assertFalse(trace.exists())
   subprocess.run([str(exe)],check=True,env={**env,'TB_RELAY_PACKET_TRACE':str(trace)})
   value=trace.read_text();self.assertNotIn('SECRET',value)
   lines=value.splitlines();self.assertEqual(len(lines),65536)
   self.assertTrue(all(len(line.split())==4 for line in lines))
