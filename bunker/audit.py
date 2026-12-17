"""Reconcile the client with the protobuf contract, Go implementations and C++ routes.
Run without switches for the offline report. --refresh takes the pinned Lunar Tear
server directory, original 0.4.18 zip, IL2CPP method names, a second LT checkout and the patched Bunker server tree before adaptation.
"""
import argparse, csv, hashlib, json, re, zipfile
from collections import Counter
from pathlib import Path
base=Path(__file__).resolve().parent
cache=base/'test'/'sources.json'
def inventory(folder,registry):
    method={};decl={};root=Path(folder)
    reg=set(re.findall(r'pb\.Register(\w+Service)Server\(', (root/registry).read_text()))
    for p in (root/'internal/service').glob('*.go'):
        if p.name.endswith('_test.go'):continue
        txt=p.read_text()
        for m in re.finditer(r'func \(\w+ \*(\w+Service)Server\) (\w+)\([^{]+\{\n(.*?)\n\}',txt,re.S):
            key=m[1].lower()+'/'+m[2]
            if key in method:raise ValueError(('duplicate',key))
            method[key]=[str(p.relative_to(root))+':'+str(1+txt[:m.start()].count('\n')),hashlib.sha256(m[3].encode()).hexdigest()]
    for p in sorted((root/'proto').glob('*.proto')):
        t=re.sub(r'//[^\n]*','',p.read_text())
        pkg=re.search(r'package\s+([.\w]+);',t)[1]
        for s,body in re.findall(r'service\s+(\w+)\s*\{([^}]+)\}',t):
            for name,req,resp in re.findall(r'\brpc\s+(\w+)\s*\(\s*([.\w]+)\s*\)\s*returns\s*\(\s*([.\w]+)\s*\)',body):
                k=s.lower()+'/'+name
                assert k not in decl
                decl[k]=['/'+pkg+'.'+s+'/'+name,req,resp,p.name,s in reg,*method.get(k,['',''])]
    return decl
def routes(files,keys):
    s='\n'.join(files);found={}
    for k,row in keys.items():
        path=row[0];service,name=k.split('/')
        if '"'+path+'"' in s:found[k]='path'
        for var,svc in [('user','userservice'),('data','dataservice'),('gimmick','gimmickservice')]:
            if svc==service and var+'+"'+name+'"' in s:found[k]=var
        if service=='questservice' and re.search(r'method\s*[!=]=\s*"'+name+'"',s):found[k]='storyRequest'
    return found
def refresh(args,b):
    lt,z,client,latest,upstream=args
    orig=inventory(upstream,'mobile/register.go')
    assert set(orig)==set(b),'Bunker methods changed' 
    lt=inventory(lt,'cmd/lunar-tear/grpc.go')
    latest=inventory(latest,'cmd/lunar-tear/grpc.go')
    with zipfile.ZipFile(z) as f:
        legacy=routes([f.read(p).decode() for p in f.namelist() if '/native/' in p and p.split('/')[-1] in ('server.cpp','local_player.inc','gimmick.inc','quest_local.inc')],b)
    names=sorted({s.lower()+'/'+n for s,n in re.findall(r'\.(\w+Service)Client\.(\w+)Async$',Path(client).read_text(),re.M)})
    cache.write_text(json.dumps(dict(lunar=lt,second=latest,legacy=legacy,client=names,bunker=orig,archive_sha256=hashlib.sha256(Path(z).read_bytes()).hexdigest()),sort_keys=True,indent=1)+'\n')
FULL='implemented';PART='partial';ABS='missing';NA='not required offline'
offline=set('SetFacebookAccount UnsetFacebookAccount SetAppleAccount TransferUserByFacebook TransferUserByApple GetBackupToken AcceptFriendRequest DeclineFriendRequest'.split())
partial={
'RegisterUser':'One local player and device binding',
'Auth':'Single local session',
'TransferUser':'Resume the same local profile',
'GetAndroidArgs':'Fixed Bunker offline parameters',
'GetUserData':'Bunker state. Only fields supported by ReinNX migrate from the previous profile.',
'CheckTransferSetting':'No external account links',
'GetFriendRequestList':'Local rivals have no incoming friend requests',
'GetUnreadPop':'Empty list in Bunker',
'GetDropItem':'Empty list in Bunker',
'GetCesaLimit':'Empty list in Bunker',
'PurchaseGooglePlayStoreProduct':'Local Bunker transaction with real payments disabled',
'CreatePurchaseTransaction':'In-game grant from the Bunker catalogue without external payment'}
cpp=set('GetReviewServerConfig GetLatestMasterDataVersion GetUserDataNameV2 GetAndroidArgs RegisterUser Auth TransferUser'.split())
legacy_full=set('GetReviewServerConfig GetLatestMasterDataVersion GetUserDataNameV2 SetUserName UpdateSequence'.split())
def audit(refresh_args):
    b=inventory(base,'cmd/nx/register.go')
    if refresh_args:refresh(refresh_args,b)
    db=json.loads(cache.read_text())
    lt,latest,old=db['lunar'],db['second'],db['legacy']
    for label,inv in [('Lunar Tear',lt),('LT second',latest),('Bunker mobile',db['bunker']),('ReinNX Go',b)]:
        print(label,len(inv),'declarations',len(set(k.split('/')[0] for k in inv)),'services',sum(bool(v[5]) for v in inv.values()),'handlers',sum(bool(v[5] and v[4]) for v in inv.values()),'registered handlers')
    print('Legacy:',len(old),'routes',', '.join(k.split('/')[1] for k in sorted(old)))
    assert set(b)==set(db['bunker'])==set(lt)==set(latest)==set(db['client']),'contract drift, examine sources.json'
    newcpp=routes([(base.parent/'native'/p).read_text() for p in ('local_player.inc','server.cpp')],b)
    engine=(base/'cmd/nx/engine.go').read_text()
    assert 'm.desc.Handler(' in engine and 'registerServices(e,' in engine
    assert 'embedded.call(' in (base.parent/'native/local_player.inc').read_text()
    generated='\n'.join(p.read_text() for p in (base/'gen/proto').glob('*_grpc.pb.go'))
    matrix=json.loads((base/'test/matrix.json').read_text())
    replay=(base.parent/'docs/tests/0.5.0-replay.txt').read_text()
    scenario_counts=Counter(re.findall(r'^(/apb[.][^ ]+) wire_equal ',replay,re.M))
    assert set(scenario_counts)=={p for p,v in matrix.items() if v[3]}
    a=Counter();z=Counter();paths=[]
    report=base.parent/'docs/ReinNX-0.5.0-API.csv'
    with report.open('w',encoding='utf-8-sig',newline='') as f:
        w=csv.writer(f,delimiter=';')
        w.writerow(['RPC Global 3.7.1','Schema','Request','Response','Lunar Tear 63df7d7','LT registered','LT b611783','Bunker 2.0.1','Bunker handler body vs LT 63df7d7','0.4.18','0.5.0','Dispatch','Limitations','Check','Empty Bunker request','Empty ARM64 request','Empty request responses byte-identical','Pairs in replay','ReinNX handler body matches Bunker','ReinNX source'])
        for k,r in sorted(b.items()):
            path,req,resp,proto,reg,handler,sha=r
            original=db['bunker'][k]
            assert original[:4]==r[:4],('Bunker signature changed',k)
            svc,n=k.split('/')
            before=NA if n in offline else ABS if k not in old else FULL if n in legacy_full else PART
            route='C++' if n in cpp else 'Go'
            connected=k in newcpp if n in cpp else reg and handler and '"'+path+'"' in generated
            note=partial.get(n,'')
            if n in offline:after=NA;route='—';note='External account or incoming request rejected'
            elif not connected:after=ABS
            elif note:after=PART
            else:
                after=FULL
                if svc in ('friendservice','pvpservice'):note='Local Bunker opponents'
            smoke=['—']*3
            if path in matrix:
                a1,b1,equal,scenario=matrix[path]
                test='HTTP/2 replay and empty request' if scenario else 'HTTP/2 empty request'
                if not scenario and svc=='weaponservice' and n in ('Protect','Unprotect') and 'PASS migrated weapon protection' in replay:
                    test='ARM64 profile migration and weapon protection plus empty request'
                if svc=='pvpservice' and n=='GetAttackLogList':
                    test='Locked arena rejection plus empty request'
                smoke=['accepted' if v else 'rejected' for v in (a1,b1)]+[('yes' if equal else 'no') if a1 and b1 else '—']
            elif n in offline:test='rejection checked'
            elif n in cpp:test='HTTP/2 login and configuration'
            else:test='static audit'
            if n not in cpp and n not in offline and connected:paths.append(path)
            a[before]+=1;z[after]+=1
            w.writerow([path,proto,req,resp,lt[k][5] or '—','yes' if lt[k][4] else 'no',latest[k][5] or '—',original[5] or '—',
                        'added' if original[5] and not lt[k][5] else 'changed' if original[6]!=lt[k][6] else 'identical' if original[5] else '—',
                        before,after,route,note,test,*smoke,scenario_counts[path],
                        ('yes' if original[6]==sha else 'no') if route=='Go' and handler else '—',
                        ('bunker/'+handler if handler and route=='Go' else 'native/server.cpp' if n=='GetReviewServerConfig' else 'native/local_player.inc' if n in cpp else '—')])
    assert set(paths)==set(matrix),'test matrix drift'
    print(a,z,'Go',len(paths))
    (base/'test/routes.txt').write_text('\n'.join(paths)+'\n')
    assert all(v[4] for v in b.values()) and len(b)==174 and z[ABS]==0
if __name__=='__main__':
    ap=argparse.ArgumentParser(description=__doc__);ap.add_argument('--refresh',nargs=5);audit(ap.parse_args().refresh)
