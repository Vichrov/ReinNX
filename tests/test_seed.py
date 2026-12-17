"""Loopback HTTP/2 tests of the Setup export and Switch server. Synthetic rows only."""
from pathlib import Path
import tempfile,sys,os,subprocess,time,socket,struct,signal,select,http.client
from unittest.mock import patch
from test_tools import revision,server_data
from test_server import free_port
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'setup'))
import seed,json
from title_login import login
import quest_fixture as story
from seed import msg,fields,USER,DATA
HEADER='/apb.api.notification.NotificationService/GetHeaderNotification'
snapshot=b''
def fixture(port,path,request=b'',session=''):
    if path.endswith('/Check'):return b'\x08\x01'
    if path.endswith('/GetLatestMasterDataVersion'):return msg(1,'20240404193219_100')
    if path.endswith('/RegisterUser'):return b'\x08\x2a'+msg(2,'person')
    if path.endswith('/Auth'):return msg(1,'local-secret')+b'\x20\x2a'
    assert session=='local-secret'
    if path==HEADER:return snapshot+msg(99,'local-secret')
    if path.endswith('/GameStart'):return b''
    if path.endswith('/GetUserDataNameV2'):return msg(1,msg(1,'IUser')+msg(1,'IUserDeck')+msg(1,'IUserProfile')+b''.join(msg(1,k) for k in story.rows))
    if path.endswith('/GetUserData'):
        if b'IUserProfile' in request:
            return fixture(port,path,session=session)+b''.join(msg(1,msg(1,k)+msg(2,json.dumps(v))) for k,v in story.rows.items())+msg(1,msg(1,'IUserProfile')+msg(2,'[{"name":"","nameUpdateDatetime":0,"userId":42,"message":"stay"}]'))
        return msg(1,msg(1,'IUser')+msg(2,'[{"userId":42,"payload":"'+'x'*180000+'"}]'))+msg(1,msg(1,'IUserDeck')+msg(2,'[]'))
    raise AssertionError(path)
def rejected(*args):
    try:seed.rpc(*args)
    except ValueError:return
    raise AssertionError('request should be rejected')
with tempfile.TemporaryDirectory() as work:
    root=Path(work);d=root/'server';save=root/'save'
    server_data.stage_server(d,revision(root/'rev'),None)
    with patch.object(seed,'rpc',fixture):assert seed.project(1111,d)==13
    assert b'local-secret' not in (d/'player.seed').read_bytes()
    (d/'master.bin.e').write_bytes(story.master())
    original=(d/'player.seed').read_bytes()
    signature=None
    canonical='u'+'0'*32+'42'
    second='v'+'1'*32+'43'
    third='w'+'2'*32+'44'
    for iteration,(device,returning) in enumerate(((canonical,False),(canonical,True),
                    (second,False),(second,True),(second,False),(third,False),
                    (third,True),(canonical,False))):
        if iteration==1:story.old_save(save,canonical)
        a,b=free_port(),free_port()
        while a==b:b=free_port()
        if iteration==4:
            snapshot=b'\x08\x82\x01\x10\x03\x18\x01'
            with patch.object(seed,'rpc',fixture):assert seed.project(1111,d)==13
            updated=(d/'player.seed').read_bytes()
            # IDs are randomized by Setup, fixture profile and rows are stable.
            assert updated==original+b'NTF1'+struct.pack('<III',130,3,1)
            original=updated
        proc=subprocess.Popen([os.environ['REIN_SERVER_HOST'],str(d),str(a),str(b),str(save)],stderr=subprocess.PIPE)
        try:
            for i in range(50):
                try:
                    with socket.create_connection(('127.0.0.1',a),.1):break
                except OSError:time.sleep(.03)
            assert seed.rpc(b,'/grpc.health.v1.Health/Check')==b'\x08\x01'
            assert seed.rpc(b,DATA+'GetLatestMasterDataVersion')==msg(1,'20240404193219_100')
            if iteration==2:
                # The original UUID persisted, but a new client has no registration.
                rejected(b,USER+'Auth',msg(1,second))
                rejected(b,USER+'TransferUser',msg(1,second))
                rejected(b,USER+'RegisterUser',msg(1,b'bad\0id'))
                assert not (save/'local-client.id').exists()
            if iteration==6:
                rejected(b,USER+'Auth',msg(1,second))
            uuid,signature,token=login(b,returning,signature,device)
            print('PASS: HTTP/2 Android args, retries and Auth, boot=',iteration+1,'returning=',returning)
            if iteration==2:
                old_token=token
                _,signature,token=login(b,False,signature,device)
                assert old_token!=token
                rejected(b,USER+'GameStart',b'',old_token)
            if iteration==0:
                for side,signum in enumerate((signal.SIGUSR1,signal.SIGUSR2)):
                    proc.send_signal(signum)
                    assert select.select([proc.stderr],[],[],4)[0]
                    assert proc.stderr.readline().strip()==f"recovered {side}".encode()
                    c=http.client.HTTPConnection("127.0.0.1",a,timeout=2)
                    c.request("GET","/web/static/en/terms/termsofuse")
                    assert b"###123###" in c.getresponse().read()
                    c.close()
                    assert seed.rpc(b,'/grpc.health.v1.Health/Check')==b'\x08\x01'
            # Must still accept the very same session and count this start once.
            assert seed.rpc(b,USER+'GameStart',session=token)==b'' 
            rejected(b,HEADER)
            rejected(b,HEADER,b'','bad')
            rejected(b,HEADER,b'\x80',token)
            rejected(b,HEADER+'Unknown',b'',token)
            assert seed.rpc(b,HEADER,session=token)==snapshot
            check='/apb.api.gameplay.GamePlayService/CheckBeforeGamePlay'
            request=msg(1,'{"list":[]}')+bytes([16,1,24,2])
            rejected(b,check,request,'expired')
            rejected(b,check,b'\x0a\x08x',token)
            rejected(b,check+'Unknown',request,token)
            assert seed.rpc(b,check,request,token)==b''
            assert seed.rpc(b,check,session=token)==b''
            assert b'IUser' in seed.rpc(b,DATA+'GetUserDataNameV2' ,session=token)
            rejected(b,DATA+'GetUserData',msg(1,'IUser'),'expired')
            rows=seed.rpc(b,DATA+'GetUserData',msg(1,'IUser')+msg(1,'IUserDeck'),token)
            assert rows==fixture(b,DATA+'GetUserData',session='local-secret')
            def profile():
                response=seed.rpc(b,DATA+'GetUserData',msg(1,'IUserProfile'),token)
                return json.loads(dict(fields(dict(fields(response))[1]))[2])[0]
            if iteration:assert profile()['name']==previous
            rejected(b,USER+'SetUserName',msg(1,'wrong'),'expired')
            for invalid in ('',' ', '12345678901',b'bad\0name',b'\xff'):
                rejected(b,USER+'SetUserName',msg(1,invalid),token)
            previous='\u0422\u0435\u0441\u0442"'+str(iteration)
            assert seed.rpc(b,USER+'SetUserName',msg(1,previous),token)==b''
            row=profile()
            assert row['name']==previous and row['nameUpdateDatetime']>0 and row['message']=='stay'
            rejected(b,'/apb.api.quest.QuestService/StartQuest')
            story.verify(b,token,iteration,rejected)
            assert (d/'player.seed').read_bytes()==original
        finally:proc.terminate();proc.wait(timeout=6);proc.stderr.close()
        assert (save/'local-player.id').read_bytes()==canonical.encode()
        assert (save/'local-starts.bin').stat().st_size==8*(iteration+1)
    assert snapshot
    print("PASS: authenticated GetHeaderNotification legacy + nonzero snapshot, immutable quest seed")
    for bad in (original[:-1],original+b'x',original[:-4]+struct.pack('<I',2)):
        (d/'player.seed').write_bytes(bad)
        assert subprocess.run([os.environ['REIN_SERVER_HOST'],str(d),str(a),str(b),str(save)],timeout=3).returncode==3
    (d/'player.seed').write_bytes(b'RNXSEED1bad')
    assert subprocess.run([os.environ['REIN_SERVER_HOST'],str(d),str(a),str(b),str(save)],timeout=3).returncode==3
print('PASS: offline HTTP/2 projection > 2 flow-control windows, local ID across eight boots with changing client UUIDs, session rejection, table selection and bad seed.')
