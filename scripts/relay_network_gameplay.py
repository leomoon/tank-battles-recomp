#!/usr/bin/env python3
"""Launch two synthetic public-RPCN test players on separate Linux interfaces.

Profiles must already exist as A/fixture.ini and B/fixture.ini, protected by mode
0600. This helper never prints passwords or modifies system routing. The test
UDP proxy is launched separately; enabling it redirects only the advertised UDP
relay port to the corresponding dedicated loopback proxy.
"""
import argparse
import json
from pathlib import Path
import subprocess
import signal
import time
ROOT=Path(__file__).resolve().parents[1]
KEYS={'up':82,'down':81,'left':80,'right':79,'select':29,'back':27,'start':40}


def main():
    def cancelled(sig,frame):raise SystemExit(128+sig)
    signal.signal(signal.SIGTERM,cancelled)
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('action',choices=['launch','tap','capture','stop','arrange'])
    p.add_argument('--fixture',required=True,type=Path)
    p.add_argument('--run',default='baseline')
    p.add_argument('--players',default='AB')
    p.add_argument('--keys',default='select')
    p.add_argument('--device-a',default='enp12s0');p.add_argument('--device-b',default='wlp10s0')
    p.add_argument('--host',choices=['A','B'],default='A')
    p.add_argument('--proxy-base',type=int,help='Dedicated loopback proxy port for A; B uses port+1')
    p.add_argument('--relay-port',type=int,default=3659)
    p.add_argument('--binary',type=Path,default=ROOT/'build/TankBattlesRecomp')
    p.add_argument('--pacing-policy',choices=['recovery-render','catchup-render'],default='recovery-render')
    args=p.parse_args();r=args.fixture.resolve()
    if any(x not in 'AB' for x in args.players) or not args.players:p.error('Players must be A/B')
    if not args.run or any(c not in 'abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_' for c in args.run):p.error('Unsafe run name')
    if args.action=='stop':
        subprocess.run(['systemctl','--user','stop',*[f'rpcn-dual-{x.lower()}' for x in args.players]],check=True);return
    if args.action=='tap':
        for key in args.keys.split(','):
            try:
                for x in args.players:(r/x/'keys').write_text(str(KEYS[key]))
                time.sleep(.2)
            finally:
                for x in args.players:(r/x/'keys').write_text('0')
            time.sleep(1.2)
        return
    if args.action=='capture':
        for x in args.players:
            (r/x/args.run/'trigger').touch();(r/x/args.run/'frame.trigger').touch()
        return
    if args.action=='launch':
        for x in args.players:
            profile=r/x/'fixture.ini'
            values=dict(line.split('=',1) for line in profile.read_text().splitlines() if '=' in line)
            if values.get('npid')!='RelayDiag'+x or values.get('endpoint')!='play.lmx.to:31313':
                p.error('Only the authorized public RelayDiag fixture accounts are accepted')
            if profile.stat().st_mode&0o077:p.error('Fixture profiles must have mode 0600')
            directory=r/x/args.run;directory.mkdir(exist_ok=False)
            (r/x/'keys').write_text('0')
            env={'TB_RPCN_RELAY':'udp','TB_RELAY_METRICS':'1','TB_RELAY_PACKET_TRACE':str(directory/'packets.trace'),
                 'TB_ONLINE_PACING':args.pacing_policy,'TB_GAMEPLAY_TIMING':str(directory/'gameplay.jsonl'),'TB_GAMEPLAY_TIMING_SECONDS':'3600','TB_FPS_OVERLAY':'1','PS3RECOMP_FULLSCREEN':'0','TB_RENDER_SCALE':'100','PS3_NET_ONLINE':'1',
                 'TB_TEST_ALLOW_DIRECT':'1','LD_PRELOAD':str(r/'network_path.so')+':'+str(r/'input_driver.so'),
                 'TB_TEST_NETWORK_DEVICE':args.device_a if x=='A' else args.device_b,'TB_TEST_INPUT_FILE':str(r/x/'keys'),
                 'TB_LOG_DIR':str(directory/'logs'),'TB_SETTINGS_FILE':str(r/x/'settings.ini'),
                 'TB_PACING_TRACE':str(directory/'pacing.jsonl'),'TB_PACING_TRIGGER':str(directory/'trigger'),
                 'TB_PACING_ROLE':'host' if x==args.host else 'invited','TB_PACING_SECONDS':'10','TB_PACING_REPEAT':'1',
                 'TB_PACING_FRAME_ONLY':'1','TB_FRAME_BUDGET':str(directory/'frame.trace'),
                 'TB_FRAME_BUDGET_TRIGGER':str(directory/'frame.trigger'),'TB_FRAME_BUDGET_DELAY':'0','TB_FRAME_BUDGET_SECONDS':'10',
                 'TB_RELAY_WORKER_CONTROL':str(r/x/'worker.control')}
            if args.proxy_base:
                env.update(TB_TEST_RELAY_PROXY=f'127.0.0.9:{args.proxy_base+ord(x)-ord("A")}',TB_TEST_RELAY_PORT=str(args.relay_port))
            subprocess.run(['systemd-run','--user','--collect','--unit=rpcn-dual-'+x.lower(),'--working-directory='+str(ROOT),
                            *[f'--setenv={k}={v}' for k,v in env.items()],str(args.binary.resolve()),
                            str(ROOT/'game/dev_hdd0/game/NPUB30154/USRDIR/EBOOT.elf'),'--rpcn-profile',str(profile)],check=True)
    expected={int(subprocess.check_output(['systemctl','--user','show','rpcn-dual-'+x.lower(),'-p','MainPID','--value'])) for x in args.players}
    deadline=time.monotonic()+12
    while time.monotonic()<deadline:
        clients=json.loads(subprocess.check_output(['hyprctl','-j','clients']))
        found=[c for c in clients if c['pid'] in expected]
        if len(found)==len(expected):
            for c in found:
                if c['grouped']:
                    subprocess.run(['hyprctl','eval','hl.dispatch(hl.dsp.window.move({out_of_group=true,window='+json.dumps('address:'+c['address'])+'}))'],check=True)
            return
        time.sleep(.2)
    raise RuntimeError('Diagnostic windows did not appear')


if __name__=='__main__':main()
