"""Reproduce the 0.6.4 server comparison. See README for the pinned inputs."""
import argparse, csv, hashlib, json, re, struct
from collections import Counter
from pathlib import Path
from audit import inventory, routes, cpp, offline, base

pins = dict(rc1="eaa62c40dcbfc464ff6f5d1b9139463c3b21071c",
            bunker="8bc81415e47fbb34c0e51c0426d3068046604dfe",
            lunar="9e88aebf39a9c0969582cc24043d7c0d004905a0")
manifest=base/"test/server-baseline.json"
report=base.parent/"docs/ReinNX-0.6.4-rc2-API.csv"
def digest(b):
    return hashlib.sha256(b).hexdigest()
def schemas(folder):
    return {f.name:digest(f.read_bytes()) for f in sorted((Path(folder)/"proto").glob("*.proto"))}
def clients(path):
    # Global 3.7.1, metadata v27 layout. Only names and method counts leave the file.
    data=Path(path).read_bytes()
    def u(pos,kind="I"):return struct.unpack_from("<"+kind,data,pos)[0]
    def rows(i,stride):
        p,n=struct.unpack_from("<II",data,8+8*i)
        assert not n%stride and p+n<=len(data)
        return range(p,p+n,stride)
    strings=u(8+8*2)
    def name(at):
        start=strings+u(at)
        return data[start:data.index(b"\0",start)].decode()
    methods=rows(5,32)
    result=Counter()
    for t in rows(19,92):
        cls=name(t)
        if not cls.endswith("ServiceClient"):continue
        pos=u(t+40)
        for m in methods[pos:pos+u(t+68,"H")]:
            n=name(m)
            if n.endswith("Async"):result[cls[:-6].lower()+"/"+n[:-5]]+=1
    return dict(result),digest(data)
def capture(paths):
    old,bun,lt,client=paths
    b=dict(pins=pins,schemas=schemas(base))
    for label,folder,registry in [('rc1',old,'cmd/nx/register.go'),('bunker',bun,'mobile/register.go'),('lunar',lt,'cmd/lunar-tear/grpc.go')]:
        inv=inventory(folder,registry)
        b[label]=inv
        b[label+'_schemas']=schemas(folder)
    b['clients'],b['metadata_sha256']=clients(client)
    manifest.write_text(json.dumps(b,sort_keys=True,indent=1)+'\n')
# Labels are a source review, independent of successful client play. Side
# effects with an empty protobuf are operations, not empty implementations.
constant={'GetFriendRequestList','GetUnreadPop','GetCesaLimit','CheckTransferSetting'}
special={'ReceiveStamp':'Conditional event cards without a condition table are omitted',
         'FinishExplore':'Score and stamina are tracked, item distribution is reconstructed',
         'OmikujiDraw':'Local fortune artwork, no item reward table',
         'ReceiveReward':'Cage catalogue rewards once, unmapped birds record access only',
         'RewardDraw':'Local gem roulette and daily cap, no ad provider',
         'Draw':'Offline pools and reconstructed rates for some banners',
         'CreatePurchaseTransaction':'Offline catalogue grant and local transaction',
         'PurchaseGooglePlayStoreProduct':'Local confirmation only',
         'GetUserProfile':'Single player and local rivals',
         'SetPvpDefenseDeck':'rc1 offline ladder',
         'ReceivePvpReward':'rc1 offline ladder',
         'GetUserData':'Requested table projection, compatibility depends on imported seed',
         'CheckBeforeGamePlay':'Offline badges without remote notices',
         'GetHeaderNotification':'Local gift and notification counts',
         'UpdateGimmickProgress':'Reconstructed Cage loot and release rules',
         'GetDropItem':'Working stock and grant with reconstructed fruit odds',
         'GetUserGamePlayNote':'Local play history counters',
         'GetMamaBanner':'Locally available banners',
         'GetChargeMoney':'No external payments'}
def classify(k,row,legacy,connected):
    svc,n=k.split('/')
    if n in offline:return 'offline-excluded','External identity or incoming friend request'
    if not connected:return 'missing','No registered implementation'
    if n in constant or (legacy and n=='GetDropItem'):return 'empty','Fixed empty list or default response'
    if n in cpp:return 'partial','Single local profile or static setup configuration'
    if svc in ('friendservice','pvpservice'):return 'partial','rc1 local bots and ladder'
    if n in special:return 'partial',special[n]
    return 'handler','Nonconstant server logic, no end-to-end guarantee'
def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--refresh',nargs=4,metavar=('RC1','BUNKER_SERVER','LUNAR_SERVER','METADATA'))
    args=parser.parse_args()
    if args.refresh:capture(args.refresh)
    record=json.loads(manifest.read_text())
    assert record['pins']==pins
    local=inventory(base,'cmd/nx/register.go')
    native=routes([(base.parent/'native'/p).read_text() for p in ('local_player.inc','server.cpp')],local)
    generated='\n'.join(f.read_text() for f in (base/'gen/proto').glob('*_grpc.pb.go'))
    assert set(local)==set(record['clients'])
    for k in pins:
        assert set(record[k])==set(local)
        expected=schemas(base)
        if k=='lunar':
            raw=(base/"proto/individualpop.proto").read_bytes()
            expected["individualpop.proto"]=digest(raw.replace(b"service IndividualPopService",b"service IndividualpopService"))
        assert record[k+'_schemas']==expected,(k,'schema drift')
    counts=[Counter(),Counter()]
    changed=equal=0
    with report.open("w",encoding="utf-8-sig",newline="") as stream:
        writer=csv.writer(stream,delimiter=';',lineterminator='\n')
        writer.writerow(['RPC','Proto','Request','Response','Client Async overloads','Lunar source','Bunker source','rc1','rc2','Route','rc2 source','Go body vs rc1','Go body vs Bunker','Scope'])
        for key,row in sorted(local.items()):
            path,req,resp,proto,reg,loc,signature=row
            old,bun,lt=(record[label][key] for label in ('rc1','bunker','lunar'))
            assert all(x[:4]==row[:4] for x in (old,bun))
            assert lt[1:4]==row[1:4] and lt[0]==path.replace(".IndividualPopService/",".IndividualpopService/")
            svc,n=key.split('/')
            nativeRoute=n in cpp
            connected=key in native if nativeRoute else reg and loc and '"'+path+'"' in generated
            before,_=classify(key,old,True,(nativeRoute and key in native) or old[4] and old[5])
            after,scope=classify(key,row,False,connected)
            counts[0][before]+=1
            counts[1][after]+=1
            via='excluded' if n in offline else 'C++' if nativeRoute else 'Go'
            where=loc
            if nativeRoute:where='native/server.cpp' if n=='GetReviewServerConfig' else 'native/local_player.inc'
            if via=='Go':
                changed+=signature!=old[6]
                equal+=signature==bun[6]
            def cmp(item):
                if via!='Go':return '-'
                return 'same' if item[6]==signature else 'different'
            writer.writerow([path,proto,req,resp,record['clients'][key],lt[5],bun[5],before,after,via,where,cmp(old),cmp(bun),scope])
    print('Services',len({k.split('/')[0] for k in local}),'RPC',len(local),'proto files',len(schemas(base)))
    print('rc1',dict(counts[0]),'rc2',dict(counts[1]),'Go bodies changed',changed,'identical to Bunker',equal)
    assert counts[1]['missing']==0
if __name__=='__main__':main()
