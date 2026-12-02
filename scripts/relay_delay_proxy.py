#!/usr/bin/env python3
"""Opaque bounded UDP test proxy. Delay applies per direction, not per RTT.

Use a dedicated instance per synthetic player. It forwards encrypted packets
unchanged, never implements relay authorization and never changes system routes.
A JSON control file can change delay_ms/jitter_ms/loss while the game runs.
"""
import argparse
import heapq
import json
from pathlib import Path
import random
import selectors
import socket
import time


def conditions(path):
    try:value=json.loads(path.read_text())
    except (OSError,ValueError):return (0.,0.,0.)
    delay,jitter,loss=(float(value.get(k,0)) for k in ('delay_ms','jitter_ms','loss'))
    if not (0<=delay<=500 and 0<=jitter<=500 and 0<=loss<=1):
        raise ValueError('Packet conditions outside test limits')
    return delay,jitter,loss


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--listen',required=True);p.add_argument('--remote',required=True)
    p.add_argument('--device',required=True);p.add_argument('--conditions',required=True,type=Path)
    args=p.parse_args()
    host,port=args.listen.rsplit(':',1)
    if not host.startswith('127.'):p.error('Test listener must be loopback')
    remote,rport=args.remote.rsplit(':',1)
    front=socket.socket(socket.AF_INET,socket.SOCK_DGRAM);front.bind((host,int(port)))
    back=socket.socket(socket.AF_INET,socket.SOCK_DGRAM)
    back.setsockopt(socket.SOL_SOCKET,socket.SO_BINDTODEVICE,args.device.encode()+b'\0')
    back.connect((remote,int(rport)))
    front.setblocking(False);back.setblocking(False)
    sel=selectors.DefaultSelector();sel.register(front,selectors.EVENT_READ,0);sel.register(back,selectors.EVENT_READ,1)
    queue=[];client=None;counter=0;rng=random.Random(17)
    stats={'received':0,'sent':0,'condition_drop':0,'overflow':0,'send_error':0}
    next_report=time.monotonic()+5;next_conditions=0;setting=(0.,0.,0.)
    try:
        while True:
            now=time.monotonic()
            if now>=next_conditions:
                setting=conditions(args.conditions);next_conditions=now+.1
            while queue and queue[0][0]<=now:
                _,_,direction,data=heapq.heappop(queue)
                try:
                    if direction==0:back.send(data)
                    elif client is not None:front.sendto(data,client)
                    stats['sent']+=1
                except OSError:stats['send_error']+=1
            if now>=next_report:
                print(json.dumps(dict(stats,queued=len(queue),delay_ms=setting[0],jitter_ms=setting[1],loss=setting[2])),flush=True);next_report=now+5
            deadline=min(next_report,next_conditions,queue[0][0] if queue else now+.1)
            for key,_ in sel.select(max(0,deadline-time.monotonic())):
                try:data,address=key.fileobj.recvfrom(1201)
                except BlockingIOError:continue
                if len(data)>1200:stats['overflow']+=1;continue
                direction=key.data
                if direction==0:
                    if client is None:client=address
                    if address!=client:continue
                stats['received']+=1
                delay,jitter,loss=setting
                if rng.random()<loss:stats['condition_drop']+=1;continue
                if len(queue)>=256:stats['overflow']+=1;continue
                at=time.monotonic()+max(0,delay+rng.uniform(-jitter,jitter))/1000
                counter+=1;heapq.heappush(queue,(at,counter,direction,data))
    finally:
        sel.close();front.close();back.close()


if __name__=='__main__':main()
