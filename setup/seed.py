"""Generate a private, first-boot profile using official Bunker, never bundled in Setup."""
import contextlib, hashlib, json, os, shutil, socket, struct, subprocess, time, uuid
from pathlib import Path
from server_data import fields

USER='/apb.api.user.UserService/'
DATA='/apb.api.data.DataService/'
def enc(n):
    b=bytearray()
    while n>127:b.append(128|(n&127));n>>=7
    return bytes(b)+bytes([n])
def msg(n,data):
    if isinstance(data,str):data=data.encode()
    return enc(n*8+2)+enc(len(data))+data

def rpc(port,path,request=b'',session=''):
    from h2.config import H2Configuration
    from h2.connection import H2Connection
    from h2.events import DataReceived,ResponseReceived,TrailersReceived,StreamEnded,StreamReset,ConnectionTerminated
    h=H2Connection(config=H2Configuration(client_side=True,header_encoding='utf-8'))
    with socket.create_connection(('127.0.0.1',port),timeout=15) as s:
        h.initiate_connection()
        headers=[(':method','POST'),(':scheme','http'),(':authority','127.0.0.1:'+str(port)),(':path',path),
                 ('te','trailers'),('content-type','application/grpc'),('user-agent','grpc-csharp/2.34.0'),('x-apb-platform','android')]
        if session:headers.append(('x-apb-session-key',session))
        h.send_headers(1,headers)
        h.send_data(1,struct.pack('>BI',0,len(request))+request,end_stream=True)
        s.sendall(h.data_to_send()); buf=bytearray(); status={}
        while True:
            incoming=s.recv(65536)
            if not incoming:raise ValueError('Bunker closed the connection: '+path)
            for ev in h.receive_data(incoming):
                if isinstance(ev,(ResponseReceived,TrailersReceived)):status.update(ev.headers)
                if isinstance(ev,DataReceived):
                    buf.extend(ev.data)
                    if len(buf)>16<<20:raise ValueError('Bunker response too large.')
                    h.acknowledge_received_data(ev.flow_controlled_length,ev.stream_id)
                if isinstance(ev,(StreamReset,ConnectionTerminated)):raise ValueError('gRPC failure: '+path)
                if isinstance(ev,StreamEnded):
                    if status.get('grpc-status')!='0':raise ValueError('Bunker '+path+' '+status.get('grpc-message',str(status.get('grpc-status'))))
                    if len(buf)<5 or buf[0] or int.from_bytes(buf[1:5],'big')!=len(buf)-5:raise ValueError('Malformed response: '+path)
                    return bytes(buf[5:])
            if pending:=h.data_to_send():s.sendall(pending)

def project(port,dest):
    if rpc(port,'/grpc.health.v1.Health/Check')!=b'\x08\x01':raise ValueError('Bunker gRPC is not ready.')
    version=rpc(port,DATA+'GetLatestMasterDataVersion')
    if not dict(fields(version)).get(1,b'').startswith(b'20240404193219'):raise ValueError('Global master data required.')
    identity=str(uuid.uuid4())
    reg=dict(fields(rpc(port,USER+'RegisterUser',msg(1,identity)+msg(2,'ReinNX'))))
    auth=dict(fields(rpc(port,USER+'Auth',msg(1,identity)+msg(2,reg[2]))))
    if not reg[1] or auth[4]!=reg[1] or not auth[1]:raise ValueError('Bunker did not create a profile.')
    token=auth[1].decode('ascii')
    rpc(port,USER+'GameStart',session=token)
    # Project only public counters. Never replay account diffs or session metadata.
    header=dict(fields(rpc(port,'/apb.api.notification.NotificationService/GetHeaderNotification',session=token)))
    counts=[header.get(i,0) for i in (1,2,3)]
    if not all(isinstance(v,int) and 0<=v<=limit for v,limit in zip(counts,(2147483647,2147483647,1))):
        raise ValueError('Invalid Bunker notification counters.')
    names=rpc(port,DATA+'GetUserDataNameV2',session=token)
    keys=list(dict.fromkeys(t for f,b in fields(names) if f==1 for n,t in fields(b) if n==1))
    if b'IUser' not in keys or len(keys)>1024:raise ValueError('Missing user schema.')
    tables={}
    for i in range(0,len(keys),32):
        chunk=keys[i:i+32]
        data=rpc(port,DATA+'GetUserData',b''.join(msg(1,t) for t in chunk),token)
        for f,entry in fields(data):
            if f==1:
                item=dict(fields(entry)); key=item[1]; value=item.get(2,b'[]')
                if key not in chunk or not isinstance(json.loads(value),list):raise ValueError('Invalid Bunker table.')
                tables[key]=value
    if set(keys)!=set(tables) or not json.loads(tables[b'IUser']):raise ValueError('Missing Bunker initial state.')
    # No account secrets or captured session tokens are exported.
    with (dest/'player.seed').open('wb') as out:
        out.write(b'RNXSEED1'+struct.pack('<QIII',reg[1],len(version),len(names),len(tables)))
        out.write(version);out.write(names)
        for k,v in sorted(tables.items()):
            out.write(struct.pack('<II',len(k),len(v)));out.write(k);out.write(v)
        if any(counts):out.write(struct.pack('<4sIII',b'NTF1',*counts))
    return len(tables)

def build(exe,master,listing,temp,target):
    # Private temporary Bunker instance. No LAN listener and no existing saves.
    asset=temp/'instance';data=temp/'state'
    for name,p in [('release/20240404193219.bin.e',master),('revisions/0/android/list.bin',listing)]:
        path=asset/'assets'/name;path.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(p,path)
    # Choose a non-default offset so a running desktop installation is untouched.
    offset=21000+int.from_bytes(os.urandom(2),'little')%17000
    with (temp/'bunker.log').open('wb') as log:
        proc=subprocess.Popen([str(exe),'-data',str(data),'-assets',str(asset),'-port-offset',str(offset),'-stdin','-self-test'],
                              cwd=temp,stdin=subprocess.PIPE,stdout=log,stderr=subprocess.STDOUT,creationflags=getattr(subprocess,'CREATE_NO_WINDOW',0))
        try:
            for i in range(300):
                if proc.poll() is not None:
                    tail=(temp/'bunker.log').read_bytes()[-800:].decode('utf8','replace')
                    raise ValueError('Bunker rejected the master data. '+tail)
                try:
                    with socket.create_connection(('127.0.0.1',8003+offset),timeout=.2):break
                except OSError:time.sleep(.25)
            else:raise ValueError('Bunker startup timed out after 75 seconds.')
            return project(8003+offset,target)
        finally:
            proc.stdin.close()
            try:proc.wait(12)
            except subprocess.TimeoutExpired:proc.terminate();proc.wait()
