"""Replay HTTP/2 against official Bunker and the actual embedded AArch64 code."""
import http.client,contextlib,json,struct,shutil,socket,subprocess,sys,tempfile,time
from pathlib import Path
from unittest.mock import patch
src=Path(__file__).resolve().parents[2]
sys.path[:0]=[str(src/n) for n in ('setup','tools','tests')]
from test_tools import revision
import seed
from seed import msg,fields,rpc,USER,DATA
qemu,nx,master,bunker=[str(Path(x).resolve()) for x in sys.argv[1:5]]
def sample(port,path,key):
    try:return True,rpc(port,path,b'',key)
    except ValueError as exc:
        # Only a well-formed gRPC error from this method counts as a rejection.
        if not str(exc).startswith('Bunker '+path+' '):raise
        return False,None
def wait(p,port):
    for _ in range(250):
        if p.poll() is not None:raise RuntimeError(('startup exit',p.returncode))
        try:
            with socket.create_connection(('127.0.0.1',port),timeout=.2):return
        except OSError:time.sleep(.1)
    raise RuntimeError('timeout')
@contextlib.contextmanager
def process(args,port,name):
    with (d/name).open('ab') as log:
        proc=subprocess.Popen(args,cwd=d,stdin=subprocess.PIPE,stdout=log,stderr=subprocess.STDOUT)
        try:
            wait(proc,port)
            yield proc
        finally:
            proc.stdin.close()
            if name=='nx':proc.terminate()
            try:proc.wait(6)
            except subprocess.TimeoutExpired:proc.kill();proc.wait()
def nxauth():
    uuid='u'+'0'*32+'42'
    reg=dict(fields(rpc(42803,USER+'RegisterUser',msg(1,uuid)+msg(2,'ReinNX'))))
    return dict(fields(rpc(42803,USER+'Auth',msg(1,uuid)+msg(2,reg[2]))))[1].decode()
def query(key):return DATA+'GetUserData',msg(1,key)
def rows(b):
    return {dict(fields(v))[1].decode():json.loads(dict(fields(v))[2]) for k,v in fields(b) if k==1}
def stable(x):
    if isinstance(x,list):return sorted([stable(v) for v in x],key=lambda v:json.dumps(v,sort_keys=True))
    if isinstance(x,dict):return {k:stable(v) for k,v in x.items() if not k.lower().endswith(('datetime','latestversion','timestamp'))}
    return x
def checked(data):
    h=14695981039346656037
    for v in data:h=((h^v)*1099511628211)&((1<<64)-1)
    return data+struct.pack('<Q',h)
def legacy_fixture(save):
    identity=b'legacy-0418'
    key=b'1|'+identity+b'\0'
    stamp=1700000000000
    data=b'RNXQ02'+key+struct.pack('<13Q',stamp,3,3,3,1,1,stamp,1,1,stamp,1,0,0)
    files={'local-player.id':identity,'local-quest-0.bin':checked(data),'local-quest-1.bin':b'broken',
           'local-name.bin':key+struct.pack('<Q',stamp)+'\u0401\u0436'.encode(),
           'local-gimmick-1.bin':checked(b'RNXG01'+key+struct.pack('<QQ',1,(7<<32)+11))}
    for name,value in files.items():(save/name).write_bytes(value)
    return files
def compare_wire(path,answer):
    # The game transports SQL-table deltas as JSON inside protobuf field 99.
    if path==DATA+'GetUserData':return stable(rows(answer))
    result=[]
    for tag,v in fields(answer):
        if tag==99:
            item=dict(fields(v))
            delta=dict(fields(item[2]))
            entry={i:stable(json.loads(payload)) for i,payload in delta.items() if payload}
            result.append((tag,item[1].decode(),entry))
        else:result.append((tag,v))
    return sorted(result,key=lambda p:(p[0],repr(p[1])))
def extra_calls():
    """Branch into event/extra quests, side stories, deck and preset editing."""
    def num(*values):
        return b''.join(seed.enc(i*8)+seed.enc(x) for i,x in enumerate(values,1))
    deck='deck.DeckService/'
    parts='parts.PartsService/'
    quest='quest.QuestService/'
    cage='cageornament.CageOrnamentService/'
    side='sidestoryquest.SideStoryQuestService/'
    return [
        (USER+'SetUserSetting',num(1)),query('IUserSetting'),
        (USER+'SetUserFavoriteCostumeId',num(7)),query('IUserProfile'),
        (USER+'GetUserGamePlayNote',num(1)),
        ('dokan.DokanService/RegisterDokanConfirmed',msg(1,b'\x05\x06')),query('IUserDokan'),
        ('characterviewer.CharacterViewerService/CharacterViewerTop',b''),
        ('banner.BannerService/GetMamaBanner',b''),
        (cage+'RecordAccess',num(16)),query('IUserCageOrnamentReward'),
        (cage+'ReceiveReward',num(16)),query('IUserCageOrnamentReward'),query('IUserGem'),
        ('tutorial.TutorialService/SetTutorialProgressAndReplaceDeck',num(1,3,1,1)+msg(5,b'')),
        query('IUserTutorialProgress'),(deck+'ReplaceDeck',num(1,1)+msg(3,b'')),
        (deck+'UpdateName',num(1,1)+msg(3,'\u041e\u0442\u0440\u044f\u0434')),
        (deck+'RefreshDeckPower',num(1,1)+msg(3,num(777))),query('IUserDeck'),
        (deck+'CopyDeck',num(1,1,1,2)),query('IUserDeck'),
        (deck+'RefreshMultiDeckPower',msg(1,num(1,2)+msg(3,num(888)))),query('IUserDeck'),
        (deck+'RemoveDeck',num(1,2)),query('IUserDeck'),
        (parts+'UpdatePresetName',num(1)+msg(2,'Preset A')),
        (parts+'UpdatePresetTagName',num(2)+msg(2,'Attack')),
        (parts+'UpdatePresetTagNumber',num(1,2)),query('IUserPartsPresetTag'),
        (parts+'CopyPreset',num(1,2)),query('IUserPartsPreset'),
        (parts+'RemovePreset',num(2)),query('IUserPartsPreset'),
        (quest+'StartExtraQuest',num(3,1)),(quest+'RestartExtraQuest',num(3)),
        (quest+'UpdateExtraQuestSceneProgress',num(7)),query('IUserExtraQuestProgressStatus'),
        (quest+'FinishExtraQuest',num(3,1)),query('IUserExtraQuestProgressStatus'),
        (quest+'StartEventQuest',num(1,4,1)),(quest+'RestartEventQuest',num(1,4)),
        (quest+'UpdateEventQuestSceneProgress',num(9)),query('IUserEventQuestProgressStatus'),
        (quest+'FinishEventQuest',num(1,4,1)),query('IUserEventQuestProgressStatus'),
        (quest+'SetRoute',num(1)),(quest+'UpdateReplayFlowSceneProgress',num(4)),
        query('IUserMainQuestReplayFlowStatus'),
        (side+'MoveSideStoryQuestProgress',num(2)),query('IUserSideStoryQuestSceneProgressStatus'),(side+'UpdateSideStoryQuestSceneProgress',num(2,5)),
        query('IUserSideStoryQuestSceneProgressStatus'),
        ('portalcage.PortalCageService/UpdatePortalCageSceneProgress',num(1)),query('IUserPortalCageStatus'),
        query('IUserMainQuestFlowStatus'),query('IUserSideStoryQuestSceneProgressStatus'),
        ('shop.ShopService/Buy',num(1)+msg(2,num(8,2))),query('IUserGem'),
        query('IUserShopItem'),query('IUserConsumableItem'),
        ('explore.ExploreService/StartExplore',num(3,23)),query('IUserExplore'),query('IUserConsumableItem'),
        ('explore.ExploreService/FinishExplore',num(3,1234)),query('IUserExploreScore'),
        ('explore.ExploreService/StartExplore',num(3,23)),('explore.ExploreService/RetireExplore',num(3)),
        query('IUserExplore'),query('IUserExploreScore'),query('IUserConsumableItem'),
    ]

def deterministic(v):
    # Only the two random slab IDs and their matching material deltas may vary.
    out=[]
    for row in v:
        if row[0]==1 and dict(fields(row[1])).get(2) in (401001,401002):continue
        if row[:2]==(99,'IUserMaterial'):
            keep=[r for r in row[2].get(1,[]) if r.get('materialId') not in (401001,401002)]
            if not keep and not row[2].get(2):continue
            row=(99,'IUserMaterial',{1:keep,2:row[2].get(2,[])})
        out.append(row)
    return out
def web(path,body=None):
    con=http.client.HTTPConnection('127.0.0.1',42880,timeout=10)
    con.request('GET' if body is None else 'POST',path,body=body)
    res=con.getresponse();data=res.read();con.close()
    return res.status,data
with tempfile.TemporaryDirectory() as work:
    d=Path(work)
    s=d/'sd';s.mkdir();save=d/'save';save.mkdir()
    (d/'romfs:').symlink_to(src/'romfs')
    asset=d/'assetsroot';release=asset/'assets/release';release.mkdir(parents=True)
    (asset/'assets/revisions/0').mkdir(parents=True)
    revision(asset/'assets/revisions/0/android')
    shutil.copyfile(master,release/'20240404193219.bin.e');shutil.copyfile(master,s/'master.bin.e')
    nxargs=[qemu,'-R','512G',nx,str(s),'42880','42803',str(save)]
    try:
        with process([bunker,'-data',str(d/'db'),'-assets',str(asset),'-port-offset','31000','-stdin','-self-test'],39003,'ref'):
            captured=[]
            def wrap(port,path,request=b'',session=''):
                v=rpc(port,path,request,session)
                if path==USER+'Auth':captured.append(dict(fields(v))[1].decode())
                return v
            with patch.object(seed,'rpc',wrap):
                assert seed.project(39003,s)==104
            ref=captured[0]
            N=0;matches=0;tables=0;semantic=0;paths=set();gems=[]
            with process(nxargs,42803,'nx'):
                token=nxauth()
                calls=[(USER+'GameStart',b''),(USER+'SetUserName',msg(1,'\u041a\u043e\u0442')),query('IUserProfile'),(USER+'SetUserMessage',msg(1,'hello')),query('IUserProfile'),
                       (USER+'SetBirthYearMonth',bytes([8,208,15,16,6])),(USER+'GetBirthYearMonth',b''),(USER+'GetChargeMoney',b''),
                       ('gameplay.GamePlayService/CheckBeforeGamePlay',b''),('notification.NotificationService/GetHeaderNotification',b''),
                       ('gimmick.GimmickService/InitSequenceSchedule',b''),('gimmick.GimmickService/UpdateSequence',b'\x08\x07\x10\x0c'),query('IUserGimmickSequence'),
                       ('gimmick.GimmickService/Unlock',msg(1,bytes([8,7,16,12,24,3]))),query('IUserGimmickUnlock'),
                       ('gimmick.GimmickService/UpdateGimmickProgress',bytes([8,7,16,12,24,3,32,1,40,1,48,1])),
                       query('IUserGimmick'),query('IUserGimmickOrnamentProgress'),
                       ('movie.MovieService/SaveViewedMovie',msg(1,bytes([1,2]))),query('IUserMovie'),
                       ('navicutin.NaviCutInService/RegisterPlayed',bytes([8,1])),query('IUserNaviCutIn'),
                       ('contentsstory.ContentsStoryService/RegisterPlayed',bytes([8,2])),query('IUserContentsStory'),
                       ('gacha.GachaService/GetGachaList',b''),('gacha.GachaService/GetRewardGacha',b''),
                       ('gift.GiftService/GetGiftList',b''),('gift.GiftService/GetGiftReceiveHistoryList',b''),
                       ('friend.FriendService/GetFriendList',b''),
                       ('quest.QuestService/SetQuestSceneChoice',bytes([8,4,16,1,24,1])),
                       ('quest.QuestService/UpdateMainFlowSceneProgress',b'\x08\x04'),
                       ('tutorial.TutorialService/SetTutorialProgress',b'\x08\x01\x10\x02'),query('IUserTutorialProgress')]
                for quest in (2,3,4,2):
                    calls.extend([('quest.QuestService/StartMainQuest',bytes([8,quest,16,1])),
                        ('quest.QuestService/RestartMainQuest',bytes([8,quest,16,1])),
                        ('quest.QuestService/UpdateMainQuestSceneProgress',bytes([8,quest*2+1])),
                        ('battle.BattleService/StartWave',msg(1,bytes([8,1]))+msg(2,b'')),
                        ('battle.BattleService/FinishWave',msg(1,b'battle')+msg(2,bytes([16,100,56,4]))+bytes([40,90])),
                        ('quest.QuestService/FinishMainQuest',bytes([8,quest,24,1])),
                        query('IUserQuest'),query('IUserGem'),query('IUserMainQuestMainFlowStatus')])
                calls.extend(extra_calls())
                tickets=[];scenes=[]
                for path,body in calls:
                    if not path.startswith('/'):path='/apb.api.'+path
                    a=rpc(39003,path,body,ref)
                    b=rpc(42803,path,body,token)
                    N+=1;matches+=a==b;paths.add(path)
                    ca,cb=compare_wire(path,a),compare_wire(path,b)
                    if ca==cb:semantic+=1
                    else:
                        assert path.endswith('/FinishMainQuest') and deterministic(ca)==deterministic(cb),(path,ca,cb)
                        print('Random slab drops differ at',path)
                    if body==msg(1,'IUserGem'):gems.append(ca['IUserGem'][0]['freeGem'])
                    if body==msg(1,'IUserConsumableItem'):
                        tickets.append(sum(row['count'] for row in ca['IUserConsumableItem'] if row['consumableItemId']==23))
                    if body==msg(1,'IUserExploreScore'):
                        assert any(row['exploreId']==3 and row['maxScore']==1234 for row in ca['IUserExploreScore'])
                    if body==msg(1,'IUserSideStoryQuestSceneProgressStatus'):
                        scenes.append(ca['IUserSideStoryQuestSceneProgressStatus'][0]['currentSideStoryQuestSceneId'])
                    if path.endswith('/FinishMainQuest'):
                        for data in (a,b):
                            loot=[dict(fields(v)) for n,v in fields(data) if n==1]
                            assert 1<=len(loot)<=2 and all(r[1]==5 and r[2] in (401001,401002) for r in loot)
                            counts={r[2]:r[3] for r in loot}
                            assert 1<=counts[401001]<=3 and counts.get(401002,1)==1
                        # Evaluate first-clear rewards independently of the random slab drops.
                        assert [v for k,v in fields(a) if k==2]==[v for k,v in fields(b) if k==2]
                    if path==DATA+'GetUserData':
                        x,y=stable(rows(a)),stable(rows(b))
                        assert x==y,(x,y)
                        tables+=1
                    print(path,'wire_equal',a==b,len(a),len(b))
                assert 'APB boot rc=0' in (d/'nx').read_text()
                assert gems==[20,50,90,90,95,85],gems
                assert scenes==[4,5,0],scenes
                assert tickets==[4,3,2],tickets
                print('PASS gems',gems,'tickets',tickets,'side story scenes',scenes)
                code,page=web('/web/en/gacha-rate')
                assert code==200 and b'<table' in page,(code,page[:250])
                code,page=web('/web/en/panelmission/999?userId=1')
                assert code==200 and b'<html' in page,(code,page[:250])
                code,page=web('/nx-web/api/wm/panel_mission/pages',json.dumps({'commonRequest':{'userIdString':'1'},'webviewMissionId':'999'}))
                assert code==400 and json.loads(page)['commonResponse']['messageCode']==199999,(code,page[:250])
                assert web('/web/en/panelmission/999/claim?userId=2','page=1&panel=1')[0]==403
                print('PASS HTTP rates, panel page, inactive panel API, owner protection')
                # With no arena in the test master, even official Bunker rejects the call.
                for port,key in ((39003,ref),(42803,token)):
                    try:rpc(port,'/apb.api.pvp.PvpService/GetAttackLogList',b'',key)
                    except ValueError as exc:
                        assert ('Arena is not available' in str(exc)) if port==39003 else 'GetAttackLogList' in str(exc)
                    else:raise AssertionError('arena unavailable expected')
            with process(nxargs,42803,'nx'):
                token=nxauth()
                for k in ('IUserProfile','IUserQuest','IUserMainQuestMainFlowStatus','IUserGimmickSequence','IUserTutorialProgress','IUserMovie','IUserNaviCutIn','IUserContentsStory','IUserGem','IUserGimmickUnlock','IUserSetting','IUserDeck','IUserCageOrnamentReward','IUserDokan','IUserPartsPresetTag','IUserPartsPreset','IUserPortalCageStatus','IUserMainQuestReplayFlowStatus','IUserExploreScore','IUserShopItem','IUserConsumableItem','IUserSideStoryQuest'):
                    path,body=query(k)
                    assert stable(rows(rpc(39003,path,body,ref)))==stable(rows(rpc(42803,path,body,token)))
                assert (d/'nx').read_text().count('APB boot rc=0')==2
                if len(sys.argv)>5:
                    # In this disposable profile ONLY, compare empty protobuf
                    # messages. These check dispatch and refusal, not gameplay.
                    matrix={}
                    for path in (src/'bunker/test/routes.txt').read_text().splitlines():
                        a,aa=sample(39003,path,ref)
                        b,bb=sample(42803,path,token)
                        matrix[path]=[a,b,a and b and aa==bb,path in paths]
                    assert len(matrix)==159
                    logs=(d/'nx').read_text()
                    assert 'APB stopped' not in logs and 'PANIC:' not in logs and 'grpc-status=12 ' not in logs
                    for key in ('GetBackupToken','SetAppleAccount','TransferUserByApple','SetFacebookAccount','UnsetFacebookAccount','TransferUserByFacebook'):
                        assert not sample(42803,USER+key,token)[0]
                    for key in ('AcceptFriendRequest','DeclineFriendRequest'):
                        assert not sample(42803,'/apb.api.friend.FriendService/'+key,token)[0]
                    assert rpc(42803,'/apb.api.config.ConfigService/GetReviewServerConfig')
                    assert rpc(42803,DATA+'GetLatestMasterDataVersion')
                    assert rpc(42803,DATA+'GetUserDataNameV2',b'',token)
                    assert rpc(42803,USER+'GetAndroidArgs')
                    assert rpc(42803,USER+'TransferUser',msg(1,'u'+'0'*32+'42'))
                    Path(sys.argv[5]).write_text(json.dumps(matrix,sort_keys=True,indent=1)+'\n')
                    print('MATRIX empty messages, same decision',sum(a==b for a,b,_,_ in matrix.values()),'of',len(matrix),'plus 8 blocked and 7 bootstrap RPCs')
            print('PASS HTTP2',N,'pairs',matches,'wire_equal',tables,'state + 22 after restart',semantic,'normalized',len(paths),'distinct')
            print([l for l in (d/'nx').read_text().splitlines() if 'APB boot' in l or 'APB NX loaded' in l])
            save=d/'legacy';save.mkdir()
            nxargs[-1]=str(save)
            legacy=legacy_fixture(save)
            def read(name):return rows(rpc(42803,*query(name),token))[name]
            for boot in range(2):
                with process(nxargs,42803,'nx'):
                    token=nxauth()
                    assert read('IUserProfile')[0]['name']=='\u0401\u0436'
                    assert read('IUserMainQuestMainFlowStatus')[0]['currentQuestSceneId']==3
                    assert any(r['weaponId']==77 for r in read('IUserWeapon'))
                    assert any(r['weaponId']==77 for r in read('IUserWeaponNote'))
                    assert any(r['gimmickSequenceId']==11 for r in read('IUserGimmickSequence'))
                    assert any(r['questId']==1 for r in read('IUserQuest'))
                    if boot==0:
                        w=next(v for v in read('IUserWeapon') if v['weaponId']==77)
                        for action,protected in [('Protect',True),('Unprotect',False),('Protect',True)]:
                            rpc(42803,'/apb.api.weapon.WeaponService/'+action,msg(1,w['userWeaponUuid']),token)
                            assert bool(next(v for v in read('IUserWeapon') if v['weaponId']==77)['isProtected'])==protected
                        rpc(42803,USER+'SetUserMessage',msg(1,'after'),token)
                        for i in range(80):
                            rpc(42803,'/apb.api.gimmick.GimmickService/UpdateSequence',bytes([8,7,16,11]),token)
                    else:
                        assert read('IUserProfile')[0]['message']=='after'
                        assert next(v for v in read('IUserWeapon') if v['weaponId']==77)['isProtected']
                        print('PASS migrated weapon protection on/off and persistence')
                    for name,v in legacy.items():assert (save/name).read_bytes()==v
            logs=(d/'nx').read_text()
            assert logs.count('APB boot rc=0')==4 and 'APB unavailable' not in logs
            print('PASS 0.4.18 scene 3, profile, starter, repeated sequences, legacy preservation and cold boot')
    except BaseException:
        for name in ('ref','nx'):
            if (d/name).exists():print((d/name).read_text(errors='replace')[-1600:])
        raise
