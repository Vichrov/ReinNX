"""Integration with an official Bunker server, over the same three LAN relay ports."""
import argparse
import asyncio
import http.client
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time
from test_server import rpc
ROOT=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(ROOT/'tools'))
import bunker_lan
def check_http(host,port):
    c=http.client.HTTPConnection(host,port,timeout=2)
    try:
        c.request('GET','/companion/health');r=c.getresponse();data=r.read()
        assert r.status==200 and data
    finally:c.close()
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    if len(sys.argv)==3 and sys.argv[1]=='--loopback-child':
        args=argparse.Namespace(server=None,config=Path(sys.argv[2]))
        asyncio.run(bunker_lan.serve(args,'127.0.0.1','127.0.0.1'));return
    parser.add_argument('--server',type=Path,required=True)
    parser.add_argument('--assets',type=Path,required=True)
    parser.add_argument('--bind',default='127.0.0.1',help='one local private IPv4 used as both endpoints for this test')
    opts=parser.parse_args()
    with tempfile.TemporaryDirectory() as t:
        temp=Path(t)
        backend=subprocess.Popen([opts.server.resolve(),'-stdin','-data',temp/'data','-assets',opts.assets,'-self-test'],stdin=subprocess.PIPE,
                                 stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
        proxy=None
        try:
            for _ in range(120):
                if backend.poll() is not None:raise AssertionError('Bunker exited')
                try:check_http('127.0.0.1',8080);break
                except OSError:time.sleep(.25)
            else:raise AssertionError('Bunker startup timeout')
            cfg=temp/'bunker-host.txt'
            cmd=([sys.executable,__file__,'--loopback-child',cfg] if opts.bind=='127.0.0.1' else
                 [sys.executable,ROOT/'tools/bunker_lan.py','--running','--bind',opts.bind,'--switch',opts.bind,'--config',cfg])
            proxy=subprocess.Popen(cmd)
            for _ in range(100):
                if proxy.poll() is not None:raise AssertionError('relay exited')
                if cfg.exists():break
                time.sleep(.05)
            assert cfg.read_text().strip()==opts.bind
            for port in (18080,13000):check_http(opts.bind,port)
            status,data=rpc(18003,'/grpc.health.v1.Health/Check',host=opts.bind)
            assert status==0 and data==b'\x08\x01'
            print('PASS: official Bunker account and asset HTTP health through the relay, HTTP/2 gRPC returned SERVING. Test interface:',opts.bind)
        finally:
            if proxy is not None:proxy.terminate();proxy.wait(timeout=6)
            backend.stdin.close();backend.wait(timeout=15)
if __name__=='__main__':main()
