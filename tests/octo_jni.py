"""Call actual NRO JNI on a packed slice in the test Horizon filesystem."""
import hashlib,struct
def verify(lab,call,text,args,lookup):
    folder=lab.fs.root/'rein-nx/content/server'
    folder.mkdir(exist_ok=True,parents=True)
    data=b'\x00REAL OCTO SLICE\xff'*18000
    (folder/'objects.idx').write_bytes(struct.pack('<96sIQQ',b'resources|test object',7,5,len(data)))
    (folder/'part-0007.bin').write_bytes(b'abcde'+data+b'ZZ')
    cls=call(6,text('jp/qualiarts/octo/lib/Http'))
    m=lookup(cls,'downloadFile','(Ljava/lang/String;Ljava/lang/String;ZLjava/lang/Object;)Ljava/lang/Object;',1)
    assert m
    path='/data/user/0/com.square_enix.android_googleplay.nierspww/octo/d/file.tmp'
    target=lab.fs.root/'rein-nx/save/octo/d/file.tmp'
    url='http://127.0.0.1:8080/unso-test-resources/test%20object?q=1'
    def start(src,dst,var=False):
        vals=[text(src),text(dst),1,0]
        task=call(114,cls,m,*vals) if var else call(116,cls,m,args(*vals))
        assert task
        tc=call(31,task)
        get=lookup(tc,'getResult','()Ljava/lang/Object;')
        assert get
        res=call(36,task,get,0)
        assert res
        return task,res
    task,res=start(url,path)
    rc=call(31,res)
    def field(name,sig):
        return call(94,rc,text(name),text(sig))
    done=field('isComplete','Z')
    size=field('contentLength','I')
    written=field('writtenLength','I')
    status=field('statusCode','I')
    md5=field('md5','Ljava/lang/String;')
    io=field('isIoError','Z')
    err=lookup(rc,'isError','()Z')
    assert err and call(100,res,size)==len(data)
    assert not call(96,res,done) and not target.exists()
    assert call(100,res,written)==262144
    assert call(96,res,done) and call(96,res,done)
    assert call(100,res,status)==200 and not call(39,res,err,0)
    assert target.read_bytes()==data
    assert bytes(lab.cpu.mem_read(call(95,res,md5),32))==hashlib.md5(data).hexdigest().encode()
    task,res=start(url,path,True)
    assert not call(96,res,done)
    call(63,task,lookup(call(31,task),'abort','()V'),0)
    assert call(96,res,done) and call(39,res,err,0) and target.read_bytes()==data
    assert not list(target.parent.glob('*.nxpart-*'))
    task,res=start(url.replace('test%20object','missing'),path)
    assert call(96,res,done) and call(100,res,status)==404 and call(39,res,err,0)
    task,res=start(url,path+'/../../bad')
    assert call(96,res,done) and call(96,res,io) and call(39,res,err,0)
    print('PASS: Octo JNI A/V, packed offset, partial reads, real MD5, atomic completion, abort, 404, traversal rejection.')
    # Promote the cached file through the actual NRO ABI and read it back
    # through the URI constructed by the Global Octo coroutine.
    def sym(name):
        pc=lab.call(lab.nro+lab.symbols['_Z11shimResolvePKc'],text(name))
        assert pc and not lab.failure
        return pc
    dest=path.replace('/d/file.tmp','/v1/301/7/523131514B7A47/file')
    final=lab.fs.root/'rein-nx/save/octo/v1/301/7/523131514B7A47/file'
    final.parent.mkdir(parents=True,exist_ok=True)
    assert lab.call(sym('rename'),text(path),text(dest))==0
    assert not target.exists() and final.read_bytes()==data
    from octo_share import verify as check_share
    check_share(lab,sym,text,dest,final)
    uri='file://'+dest
    from urllib.parse import urlsplit
    assert not urlsplit(uri).netloc and urlsplit(uri).path==dest
    for alias in (uri,dest,'/sdmc:/rein-nx/save/octo/v1/301/7/523131514B7A47/file'):
        fd=lab.call(sym('open'),text(alias),0)
        assert fd<0x10000,(alias,fd)
        assert lab.call(sym('read'),fd,0x1001d100,64)==64
        assert bytes(lab.cpu.mem_read(0x1001d100,64))==data[:64]
        assert lab.call(sym('close'),fd)==0
    assert lab.call(sym('rename'),text(dest),text('sdmc:/rein-nx/content/out'))&0xffffffff==0xffffffff
    assert final.exists()
    assert lab.call(sym('unlink'),text(dest))==0 and not final.exists()
    print('PASS: NRO Octo rename, readback by file URI / Android / legacy aliases, write boundary and unlink.')
