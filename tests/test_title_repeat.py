"""Linux host stress check on the ports used by the game. Stop other test servers first.
Usage: python3 tests/test_title_repeat.py <host-test-binary> [--old <0.4.0-host-test-binary>]
"""
from pathlib import Path
import argparse
import http.client
import re
import select
import signal
import subprocess
import tempfile
import time
from test_server import rpc, CONFIG

URLS = ['/web/static/en/terms/termsofuse', '/web/static/en/terms/privacypolicy',
        '/assets/release/20240404193219/database.bin', '/assets/release/20240404193219/database.bin.e',
        '/nx/health']

def get(url):
    client=http.client.HTTPConnection('127.0.0.1',8080,timeout=2)
    try:
        client.request('GET',url)
        reply=client.getresponse()
        return reply.status,reply.read()
    finally:
        client.close()

def check(binary,old=False):
    with tempfile.TemporaryDirectory() as root:
        master=b'test-db-unchanged'
        Path(root,'master.bin.e').write_bytes(master)
        proc=subprocess.Popen([str(binary.resolve()),root,'8080','8003'],
                              stdout=subprocess.DEVNULL,stderr=subprocess.PIPE)
        try:
            for i in range(60):
                assert proc.poll() is None
                try:
                    if get('/nx/health')[0]==200:break
                except OSError:time.sleep(.03)
            else:raise AssertionError('local HTTP health timed out')
            results=[get(u) for u in URLS]
            assert proc.poll() is None
            codes=[r[0] for r in results]
            print('0.4.0' if old else 'updated',codes)
            assert codes==([404,404,404,200,200] if old else [200]*5)
            if old:return
            for n in range(100):
                if n in (30,60):
                    proc.send_signal(signal.SIGUSR1 if n==30 else signal.SIGUSR2)
                    assert select.select([proc.stderr],[],[],4)[0]
                    assert proc.stderr.readline().startswith(b'recovered')
                assert get('/web/static/en/terms/unavailable')[0]==404
                res=get(URLS[n%2])
                assert res[0]==200 and int(re.sub(rb'[^0-9]',b'',re.search(rb'###.*?###',res[1]).group()))==123
                assert get(URLS[2+n%2])==(200,master)
                assert rpc(8003,CONFIG)[0]==0
            print('PASS 100 rounds on 127.0.0.1 ports 8080 and 8003 with two forced listener failures')
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            proc.stderr.close()

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary',type=Path)
    parser.add_argument('--old',type=Path)
    options=parser.parse_args()
    if options.old:check(options.old,True)
    check(options.binary)
