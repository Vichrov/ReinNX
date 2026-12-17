"""Connect one Switch on the LAN to the official Bunker server on this PC."""
import argparse
import asyncio
from contextlib import AsyncExitStack, suppress
import ipaddress
from pathlib import Path
import socket
import sys
import urllib.request

PORTS=(8003,8080,3000)
NETWORKS=tuple(map(ipaddress.ip_network,('10.0.0.0/8','172.16.0.0/12','192.168.0.0/16')))

def lan(value):
    ip=ipaddress.IPv4Address(value)
    if not any(ip in net for net in NETWORKS):
        raise ValueError(f'Expected a private IPv4 address: {value}')
    return str(ip)

def route(peer):
    with socket.socket(socket.AF_INET,socket.SOCK_DGRAM) as sock:
        sock.connect((peer,9))
        return lan(sock.getsockname()[0])

async def pipe(reader,writer):
    while data:=await reader.read(65536):
        writer.write(data)
        await writer.drain()
    if writer.can_write_eof():
        writer.write_eof()

async def relay(reader,writer,peer,port):
    remote=None
    try:
        if writer.get_extra_info('peername')[0]!=peer:
            return
        incoming,remote=await asyncio.open_connection('127.0.0.1',port)
        async with asyncio.TaskGroup() as group:
            group.create_task(pipe(reader,remote))
            group.create_task(pipe(incoming,writer))
    except (OSError,ConnectionError,ExceptionGroup) as e:
        print(f'Bunker TCP {port}: {e}',file=sys.stderr)
    finally:
        for stream in (remote,writer):
            if stream:
                stream.close()
                with suppress(OSError): await stream.wait_closed()

async def run(args):
    peer=lan(args.switch)
    bind=lan(args.bind) if args.bind else route(peer)
    await serve(args,peer,bind)

async def serve(args,peer,bind):
    async with AsyncExitStack() as stack:
        if args.server:
            if not (args.data and args.assets):
                raise ValueError('Specify --data and --assets for bunker-server.')
            proc=await asyncio.create_subprocess_exec(str(args.server.resolve()),'-stdin','-data',str(args.data),'-assets',str(args.assets),
                                                      '-self-test',stdin=asyncio.subprocess.PIPE)
            async def stop():
                if proc.returncode is None:
                    proc.stdin.close()
                    try: await asyncio.wait_for(proc.wait(),10)
                    except TimeoutError:
                        proc.terminate();await proc.wait()
            stack.push_async_callback(stop)
        else:
            proc=None
        def health():
            for port in (3000,8080):
                with urllib.request.urlopen(f'http://127.0.0.1:{port}/companion/health',timeout=.8) as response:
                    if response.status!=200:raise ValueError('Bunker health')
            with socket.create_connection(('127.0.0.1',8003),timeout=.8): pass
        for _ in range(120 if proc else 1):
            try:
                await asyncio.to_thread(health)
                break
            except (OSError,ValueError):
                if proc and proc.returncode is not None:raise ValueError('Bunker exited during startup.')
                await asyncio.sleep(.5)
        else:raise ValueError('Bunker has not started or its assets are missing.')
        for port in PORTS:
            server=await asyncio.start_server(lambda r,w,p=port: relay(r,w,peer,p),bind,port+10000)
            await stack.enter_async_context(server)
        if args.config:
            args.config.write_text(bind+'\n',encoding='ascii')
        print(f'Bunker {bind} to Switch {peer}. Press Ctrl+C to stop.',flush=True)
        if proc:
            code=await proc.wait()
            if code: raise ValueError(f'Bunker exited with status {code}')
        else:await asyncio.Event().wait()

if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    mode=parser.add_mutually_exclusive_group(required=True)
    mode.add_argument('--running',action='store_true',help='use an already running Bunker instance')
    mode.add_argument('--server',type=Path,help='official bunker-server program')
    parser.add_argument('--assets',type=Path);parser.add_argument('--data',type=Path)
    parser.add_argument('--switch',required=True,help='IP of the Switch')
    parser.add_argument('--bind',help='PC LAN IP if necessary');parser.add_argument('--config',type=Path,help='write bunker-host.txt')
    try: asyncio.run(run(parser.parse_args()))
    except KeyboardInterrupt: pass
    except (ValueError,OSError) as e:sys.exit(str(e))
