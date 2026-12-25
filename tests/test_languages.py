"""Private-free export, edit, rebuild, readback and restore test."""
import os,sys,struct,tempfile,json,hashlib
from pathlib import Path
from unittest.mock import patch
ROOT=Path(__file__).resolve().parents[1]
sys.path[:0]=[str(ROOT/"setup"),str(ROOT/"tools")]
import languages as L, server_data
from test_tools import revision

def status(*args):pass
def bad(fn,*args):
    try:fn(*args)
    except ValueError:return
    raise AssertionError("invalid input accepted")

with tempfile.TemporaryDirectory() as work:
    root=Path(work)
    src=revision(root/"revision")
    server=root/"rein-nx/content/server"
    server_data.stage_server(server,src,None)
    master=server/"master.bin.e"
    if "NX_FIXTURE" in os.environ:master.write_bytes(Path(os.environ["NX_FIXTURE"]).read_bytes())
    else:master.write_bytes(b"synthetic")
    starting={p.name:L.digest(p) for p in server.iterdir()}
    real=L.helper
    def helper(name,*args):
        if name!="rein-master" or "NX_FIXTURE" in os.environ:return real(name,*args)
        if args[1]=="-":L.write(args[2],{"en":{"m_gift_text.1":"Hello"}})
        else:args[2].write_bytes(b"test")
    with patch.object(L,"helper",helper):
        def run(action):L.run(action,root,"ru",status)
        run("export")
        target=root/"Translations/ru/target"
        test=target/"game/ui/0001.json"
        assert L.read(test)=={"nx.fixture":"Test {0}","nx.keep":"Preserve"}
        bad(run,"export")
        bad(run,"build")
        bad(L.run,"export",root,"../",status)
        assert L.validate(r"Hello\nthere","Hello there",True)=="Hello there"
        bad(L.validate,"<b><i>x</i></b>","<b><i>y</b></i>",True)
        bad(L.validate,"{0}","Hi",True)
        bad(L.validate,"<b>hi</b>","<b>hello",True)
        bad(L.validate,"hi","\nhi",True)
        test.write_text('{"nx.fixture":"X","nx.fixture":"Y"}')
        bad(run,"build")
        L.write(test,{"nx.fixture":"\u0422\u0435\u0441\u0442 {0}"})
        L.write(target/"master/0001.json",{"m_gift_text.1":"Hey"})
        run("build")
        dst=root/"LanguageUpdate/rein-nx/content/server"
        row=server_data.RECORD.unpack_from((dst/"objects.idx").read_bytes())
        assert row[1]==9999
        raw=(dst/"part-9999.bin").read_bytes()
        newlist=dict(server_data.fields((dst/"list.bin").read_bytes()))
        assert newlist[1]>0 and dict(server_data.fields(newlist[2]))[10].decode()==hashlib.md5(raw).hexdigest()
        def verify_stock():
            assert (dst/"master.bin.e").read_bytes()==master.read_bytes()
            assert not (dst/"language.rev").exists()
            assert L.read(root/"LanguageUpdate/report.json")["catalogue_revision"]==dict(server_data.fields((dst/"list.bin").read_bytes()))[1]
        verify_stock()
        assert L.read(dst/"language.json")["master"]["m_gift_text.1"]=="Hey"
        original=root/"LanguageUpdate/translation.json"
        assert L.read(original)["language"]=="ru"
        L.run("import",root,"it",status,original)
        assert raw==(dst/"part-9999.bin").read_bytes()
        verify_stock()
        L.write(test,{"unknown":"value"})
        bad(run,"build")
        assert raw==(dst/"part-9999.bin").read_bytes()
        run("restore")
        verify_stock()
        assert (dst/"objects.idx").read_bytes()==(server/"objects.idx").read_bytes()
        assert (dst/"master.bin.e").read_bytes()==master.read_bytes()
        assert starting=={p.name:L.digest(p) for p in server.iterdir()}
        assert dict(server_data.fields((dst/"list.bin").read_bytes()))[1]>newlist[1]
print("PASS: language workspace, JSON validation, UnityFS readback, failure rollback, English restore")
