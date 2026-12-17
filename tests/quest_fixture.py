"""Small privately generated MessagePack database. No game records."""
import ctypes as c,struct,subprocess,json
from seed import msg,fields,rpc,DATA
flow='IUserMainQuestFlowStatus'
main='IUserMainQuestMainFlowStatus'
progress='IUserMainQuestProgressStatus'
table='IUserQuest'
rows={flow:[dict(userId=42,currentQuestFlowType=1,latestVersion=1)],
      main:[dict(userId=42,currentQuestSceneId=0,headQuestSceneId=0,currentMainQuestRouteId=9,latestVersion=1)],
      progress:[],table:[dict(questId=95,userId=42)]}
inventory=['IUserCostume','IUserCharacter','IUserWeapon','IUserCostumeActiveSkill','IUserWeaponNote']
rows.update({key:[] for key in inventory})
seq='IUserGimmickSequence'
rows[seq]=[dict(userId=42,gimmickSequenceScheduleId=k,gimmickSequenceId=k,isGimmickSequenceCleared=k==90) for k in (89,90)]
def old_save(save,identity):
    data=b'RNXQ01'+b'42|'+identity.encode()+bytes(1)+struct.pack('<12Q',12345678,2,0,0,1,0,1,8,12345678,1,0,1)
    h=14695981039346656037
    for v in data:h=((h^v)*1099511628211)&((1<<64)-1)
    (save/'local-quest-0.bin').write_bytes(data+struct.pack('<Q',h))
    (save/'local-quest-1.bin').write_bytes(b'RNXQ02broken')
def master():
    def array(a):
        return (bytes([144+len(a)]) if len(a)<16 else b'\xdc'+struct.pack('>H',len(a)))+b''.join(a)
    def row(*values):
        return array([bytes([v]) for v in values])
    def compressed(data):
        lib=c.CDLL('liblz4.so.1')
        buf=c.create_string_buffer(1024)
        n=lib.LZ4_compress_default(data,buf,len(data),1024)
        assert n>0
        return b'\xc8'+struct.pack('>HBBI',n+5,99,210,len(data))+buf.raw[:n]
    q=compressed(array([row(k,*([0]*16),bg,ct) for k,bg,ct in [(8,195,194),(9,194,195)]]))
    s=array([row(2,8,0),row(4,8,1),row(3,8,2),row(7,9,3),row(6,9,4)])
    def item(name,a,b):
        return bytes([217,len(name)])+name+b'\x92\xce'+struct.pack('>I',a)+b'\xd2'+struct.pack('>I',b)
    g=compressed(array([row(2,1,11,1,194,194),row(2,2,12,1,194,194),row(3,2,19,1,194,194)]))
    costumes=array([row(11,25)])
    def schedule(k,start,end,seq,cond):
        return array([bytes([k]),b'\xd3'+struct.pack('>q',start),b'\xd3'+struct.pack('>q',end),bytes([seq]),bytes([cond])])
    future=253402300799000
    tables={b'm_quest':q,b'm_quest_scene':s,b'm_user_quest_scene_grant_possession':g,b'm_costume':costumes,
        b'm_gimmick':array([row(1,1),row(2,9)]),b'm_gimmick_group':array([row(1,1,1),row(2,1,2)]),
        b'm_gimmick_sequence':array([row(11,0,0,1),row(12,0,0,2),row(14,0,0,2)]),
        b'm_evaluate_condition':array([row(7,4,4,5)]),b'm_evaluate_condition_value_group':array([row(5,1,9)]),
        b'm_gimmick_sequence_schedule':compressed(array([schedule(1,0,100,10,0),schedule(2,100,future,10,0),
            schedule(3,0,future,11,7),schedule(4,0,future,12,0),schedule(5,future,future,13,0),schedule(6,0,future,14,7)]))}
    payload=b'';directory=bytes([128+len(tables)])
    for k,data in tables.items():
        directory+=item(k,len(payload),len(data));payload+=data
    plain=directory+payload
    return subprocess.check_output(['openssl','enc','-aes-128-cbc','-K','36436230313332314545356536624265','-iv','45666341656634434165356536446141'],input=plain)
def verify(port,token,iteration,rejected):
    base='/apb.api.quest.QuestService/'
    def read(key):
        reply=rpc(port,DATA+'GetUserData',msg(1,key),token)
        return json.loads(dict(fields(dict(fields(reply))[1]))[2])
    def do(method,value,extra=b''):
        answer=rpc(port,base+method,bytes([8,value])+extra,token)
        updates={}
        for tag,pair in fields(answer):
            assert tag==99
            k,v=dict(fields(pair)).values()
            update=dict(fields(v))
            assert update[2]==b'[]'
            updates[k.decode()]=json.loads(update[1])
        return updates
    first='UpdateMainFlowSceneProgress'
    start='StartMainQuest'
    if iteration>1:
        assert read(main)[0]['currentQuestSceneId']==3
        assert read(progress)[0]['headQuestSceneId']==6
        assert read(table)[-1]['questStateType']==1
    rejected(port,base+first,b'\x08\x04','expired')
    rejected(port,base+start,b'\x08\x7f',token)
    rejected(port,base+start,b'\x08',token)
    if iteration==0:
        assert not read('IUserWeapon')
        assert do(first,2)['IUserCostume'][0]['costumeId']==11
    if iteration==1:
        assert read(main)[0]['currentQuestSceneId']==2
        assert read('IUserWeapon')[0]['acquisitionDatetime']==12345678
    assert 'IUserWeapon' not in do(first,2)
    assert all(len(read(k))==1 for k in inventory)
    assert read('IUserCharacter')[0]['characterId']==25
    assert read('IUserCostume')[0]['userCostumeUuid']==read('IUserCostumeActiveSkill')[0]['userCostumeUuid']
    assert read('IUserWeapon')[0]['weaponId']==12
    if iteration:assert read('IUserWeapon')[0]['acquisitionDatetime']==12345678
    do(first,4)
    a=do(first,3)
    assert a[main][0]['currentMainQuestRouteId']==9
    assert do(first,4)[main][0]['currentQuestSceneId']==3
    assert do(start,8,b'\x10\x01')[table][0]['clearCount']==1
    assert do(start,8,b'\x10\x01')[table][0]['clearCount']==1
    assert do(start,9,b'\x10\x01\x18\x02')[table][0]['questStateType']==1
    assert dict(fields(rpc(port,base+'RestartMainQuest',b'\x08\x09',token)))[3]==2
    do('UpdateMainQuestSceneProgress',7)
    assert do('UpdateMainQuestSceneProgress',6)[progress][0]['headQuestSceneId']==6
    assert [r['questId'] for r in read(table)]==[95,8,9]
    service='/apb.api.gimmick.GimmickService/'
    init=service+'InitSequenceSchedule'
    update=service+'UpdateSequence'
    rejected(port,init,b'','expired')
    rejected(port,update,b'',token)
    def keys():return {r['gimmickSequenceScheduleId'] for r in read(seq)}
    assert keys()==({2,4,90,91} if iteration else {89,90})
    reply=rpc(port,init,b'',token)
    entry=dict(fields(dict(fields(reply))[99]))
    assert entry[1]==seq.encode()
    diff=dict(fields(entry[2]))
    assert [r['gimmickSequenceScheduleId'] for r in json.loads(diff[1])]==([] if iteration else [2,4])
    assert [r['gimmickSequenceScheduleId'] for r in json.loads(diff[2])]==([91] if iteration else [89])
    assert keys()=={2,4,90}
    assert rpc(port,init,b'',token)==b''
    assert rpc(port,update,b'\x08[\x10[',token)
    assert rpc(port,update,b'\x08[\x10[',token)==b''
    assert keys()=={2,4,90,91}
    print('PASS: story RPCs, diff field 99, order, duplicate, deck, persistent state',iteration)
