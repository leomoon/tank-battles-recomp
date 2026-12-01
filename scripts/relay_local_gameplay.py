#!/usr/bin/env python3
"""Launch and control isolated Linux relay-test players without changing normal input.

Prepare synthetic profiles with relay_local_fixture.py. Start that fixture using
systemd-run --user for sustained tests. This helper touches only its own units.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time
ROOT=Path(__file__).resolve().parents[1]
KEYS={'up':82,'down':81,'left':80,'right':79,'select':29,'back':27,'start':40,'refresh':4}

def pid(letter):
    result=subprocess.run(['systemctl','--user','show',f'rpcn-relay-test-{letter.lower()}','--property=MainPID','--value'],capture_output=True,text=True)
    return int(result.stdout.strip() or '0') if result.returncode==0 else 0

def arrange(players):
    expected={pid(letter) for letter in players}-{0}
    deadline=time.monotonic()+12
    while time.monotonic()<deadline:
        clients=[c for c in json.loads(subprocess.check_output(['hyprctl','-j','clients'])) if c['pid'] in expected]
        if len(clients)==len(expected):
            for c in clients:
                if c['grouped']:
                    target=json.dumps('address:'+c['address'])
                    subprocess.run(['hyprctl','eval',f'hl.dispatch(hl.dsp.window.move({{out_of_group=true,window={target}}}))'],check=True)
            # Re-read the compositor state after all changes.
            current=json.loads(subprocess.check_output(['hyprctl','-j','clients']))
            assert all(not c['grouped'] for c in current if c['pid'] in expected)
            return
        time.sleep(.1)
    raise RuntimeError('Test windows did not appear')

def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action',choices=['launch','arrange','tap','stop','status'])
    parser.add_argument('--fixture',type=Path,required=True)
    parser.add_argument('--build',type=Path,default=ROOT/'build')
    parser.add_argument('--players',default='AB')
    parser.add_argument('--keys',default='select')
    args=parser.parse_args();fixture=args.fixture.resolve()
    if not args.players or any(letter not in 'ABCD' for letter in args.players):parser.error('Players must be A, B, C or D')
    for letter in args.players:
        profile=(fixture/f'{letter}.ini').read_text()
        if f'npid=Relay{letter}\n' not in profile or 'endpoint=127.0.0.2:' not in profile:raise SystemExit('Only isolated fixture profiles are accepted')
    if args.action=='launch':
        for letter in args.players:
            if pid(letter):raise SystemExit(f'Test {letter} already running; use stop first')
        driver=fixture/'input_driver.so'
        flags=subprocess.check_output(['pkg-config','--cflags','sdl2'],text=True).split()
        # A later launch of C/D must not truncate the inode mapped by A/B.
        with tempfile.TemporaryDirectory(dir=fixture, prefix='.input-build-') as staging:
            built=Path(staging)/'input_driver.so'
            subprocess.run(['cc','-shared','-fPIC',str(ROOT/'tests/rpcn/relay/input_driver.c'),'-o',str(built),'-ldl',*flags],check=True)
            built.replace(driver)
        for letter in args.players:
            (fixture/f'{letter}.keys').write_text('0')
            logs=fixture/f'logs-{letter}';logs.mkdir(exist_ok=True)
            env={'TB_RPCN_RELAY':'udp','TB_FPS_OVERLAY':'1','PS3RECOMP_FULLSCREEN':'0','TB_RENDER_SCALE':'100','PS3_NET_ONLINE':'1','LD_PRELOAD':str(driver),'TB_TEST_INPUT_FILE':str(fixture/f'{letter}.keys'),'TB_LOG_DIR':str(logs),'TB_SETTINGS_FILE':str(fixture/f'{letter}-settings.ini')}
            subprocess.run(['systemd-run','--user',f'--unit=rpcn-relay-test-{letter.lower()}','--collect',f'--working-directory={ROOT}',*[f'--setenv={key}={value}' for key,value in env.items()],str(args.build.resolve()/'TankBattlesRecomp'),str(ROOT/'game/dev_hdd0/game/NPUB30154/USRDIR/EBOOT.elf'),'--rpcn-profile',str(fixture/f'{letter}.ini')],check=True)
        arrange(args.players)
    elif args.action=='arrange':arrange(args.players)
    elif args.action=='stop':
        subprocess.run(['systemctl','--user','stop',*[f'rpcn-relay-test-{letter.lower()}' for letter in args.players]],check=True)
    elif args.action=='tap':
        for letter in args.players:
            path=fixture/f'{letter}.keys'
            try:
                for key in args.keys.split(','):
                    path.write_text(str(KEYS[key]));time.sleep(.2);path.write_text('0');time.sleep(1.2)
            finally:path.write_text('0')
    else:
        for letter in args.players:print(f'{letter}: PID {pid(letter)}')
if __name__=='__main__':main()
