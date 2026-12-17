"""Loopback HTTP/1.1 + independent HTTP/2 gRPC client against the native server."""
import http.client
import re,zipfile
import os
from pathlib import Path
import socket
import struct
import subprocess
import tempfile
import time
import unittest
from h2.config import H2Configuration
from h2.connection import H2Connection
from h2.events import DataReceived,StreamEnded,TrailersReceived
from test_tools import revision,server_data

CONFIG="/apb.api.config.ConfigService/GetReviewServerConfig"
MASTER="/apb.api.data.DataService/GetLatestMasterDataVersion"
def free_port():
    with socket.socket() as s:s.bind(("127.0.0.1",0));return s.getsockname()[1]
def rpc(port,path,payload=b"\0"*5,host="127.0.0.1"):
    conn=H2Connection(config=H2Configuration(client_side=True,header_encoding="utf-8"))
    with socket.create_connection((host,port),timeout=4) as sock:
        conn.initiate_connection()
        conn.send_headers(1,[(":method","POST"),(":scheme","http"),(":authority",f"127.0.0.1:{port}"),(":path",path),("te","trailers"),("content-type","application/grpc")])
        conn.send_data(1,payload,end_stream=True);sock.sendall(conn.data_to_send())
        data=bytearray();status=None
        while True:
            buf=sock.recv(16384)
            if not buf:raise AssertionError("gRPC stream closed before trailers")
            for event in conn.receive_data(buf):
                if isinstance(event,DataReceived):data.extend(event.data)
                elif isinstance(event,TrailersReceived):status=int(dict(event.headers)["grpc-status"])
                elif isinstance(event,StreamEnded):
                    if data:
                        if data[0] or int.from_bytes(data[1:5],"big")!=len(data)-5:raise AssertionError("invalid gRPC framing")
                    return status,bytes(data[5:])
            if pending:=conn.data_to_send():sock.sendall(pending)
class Server(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.folder=tempfile.TemporaryDirectory();cls.addClassCleanup(cls.folder.cleanup)
        root=Path(cls.folder.name);cls.data=root/"server"
        server_data.stage_server(cls.data,revision(root/"rev"),None)
        cls.http,cls.grpc=free_port(),free_port()
        while cls.grpc==cls.http:cls.grpc=free_port()
        cls.proc=subprocess.Popen([os.environ["REIN_SERVER_HOST"],str(cls.data),str(cls.http),str(cls.grpc)])
        def stop():
            cls.proc.terminate();cls.proc.wait(timeout=6)
        cls.addClassCleanup(stop)
        for _ in range(60):
            try:
                with socket.create_connection(("127.0.0.1",cls.http),timeout=.1):return
            except OSError:time.sleep(.03)
        raise AssertionError("server did not start")
    def http_get(self,method,path,**headers):
        conn=http.client.HTTPConnection("127.0.0.1",self.http,timeout=3)
        try:
            conn.request(method,path,headers=headers)
            r=conn.getresponse();return r.status,dict(r.getheaders()),r.read()
        finally:conn.close()
    def test_title(self):
        for bad in ("/web/static/en/terms/unknown","/web/static/../terms/termsofuse",
                    "/web/static//terms/termsofuse","/web/static/en/terms/termsofuse-invalid"):
            self.assertEqual(self.http_get("GET",bad)[0],404)
        for lang in ("en","ja","zh-TW","en"):
            for name in ("termsofuse","privacypolicy"):
                url=f"/web/static/{lang}/terms/{name}?revision=1"
                rc,h,b=self.http_get("GET",url)
                self.assertEqual(rc,200)
                self.assertEqual(h["Content-Type"],"text/html; charset=utf-8")
                self.assertEqual(int(re.sub(rb"[^0-9]",b"",re.search(rb"###.*?###",b).group())),123)
                self.assertEqual(self.http_get("HEAD",url),(200,h,b""))
        self.assertEqual(self.http_get("POST",url)[0],405)
    @unittest.skipUnless(os.environ.get("REIN_TEST_APK"),"provide the user's APK to check the client literals")
    def test_apk_contract(self):
        with zipfile.ZipFile(os.environ["REIN_TEST_APK"]) as z:
            meta=z.read("assets/bin/Data/Managed/Metadata/global-metadata.dat")
        start,size,blob,limit=struct.unpack_from("<4I",meta,8)
        literals=set()
        for i in range(start,start+size,8):
            length,off=struct.unpack_from("<II",meta,i)
            assert off+length<=limit
            literals.add(meta[blob+off:blob+off+length])
        def literal(s):
            self.assertIn(s,literals)
            return s
        for suffix in (b"/terms/termsofuse",b"/terms/privacypolicy"):
            url=literal(b"/web/static")+b"/en"+literal(suffix)
            rc,_,body=self.http_get("GET",url.decode())
            self.assertEqual(rc,200)
            matched=re.search(literal(b"###.*?###"),body).group()
            self.assertEqual(int(re.sub(literal(b"[^0-9]"),b"",matched)),123)
        self.assertTrue(any(x.endswith(b"/assets/release/{0}/database.bin") for x in literals))
    def test_octolist_and_ranges(self):
        for path in ("/v1/list/1/0","/v2/pub/a/1/v/1/list/0"):
            self.assertEqual(self.http_get("GET",path)[2],(self.data/"list.bin").read_bytes())
        path="/unso-test-resources/sample-ID"
        self.assertEqual(self.http_get("GET","/nx/health")[2],b"rein-nx\n")
        self.assertEqual(self.http_get("GET",path)[2],b"0123456789")
        s,h,b=self.http_get("GET",path,Range="bytes=2-5");self.assertEqual((s,h["Content-Range"],b),(206,"bytes 2-5/10",b"2345"))
        self.assertEqual(self.http_get("GET",path,Range="bytes=-3")[2],b"789")
        self.assertEqual(self.http_get("HEAD",path)[1]["Content-Length"],"10")
        for value in ("bytes=25-","bytes=5-3","garbage",""):
            self.assertEqual(self.http_get("GET",path,Range=value)[0],416)
        self.assertEqual(self.http_get("GET",path+"missing")[0],404)
        self.assertEqual(self.http_get("POST",path)[0],405)
    def test_octoinfo(self):
        rc,headers,body=self.http_get('GET','/v2/pub/a/1/v/1/info?revision=0')
        self.assertEqual((rc,headers["Content-Type"],body),(200,"application/x-protobuf",b""))
    def test_idle_channel(self):
        # Unity can keep the config channel alive while opening the API channel.
        with socket.create_connection(("127.0.0.1",self.grpc),timeout=3) as first:
            config=H2Connection();config.initiate_connection()
            first.sendall(config.data_to_send())
            self.assertTrue(first.recv(4096))
            self.assertEqual(rpc(self.grpc,CONFIG)[0],0)
            self.assertEqual(rpc(self.grpc,"/grpc.health.v1.Health/Check"),(0,b"\x08\x01"))
            config.ping(b"ReinNX04");first.sendall(config.data_to_send())
            from h2.events import PingAckReceived
            while True:
                buf=first.recv(4096);self.assertTrue(buf)
                if any(isinstance(ev,PingAckReceived) for ev in config.receive_data(buf)):break
    def test_config(self):
        status,body=rpc(self.grpc,CONFIG);self.assertEqual(status,0)
        cfg=dict(server_data.fields(body));api=dict(server_data.fields(cfg[1]))
        self.assertEqual(api,{1:b"127.0.0.1",2:self.grpc})
        base=f"http://127.0.0.1:{self.http}".encode()
        self.assertEqual(dict(server_data.fields(cfg[2]))[5],base)
        self.assertEqual(dict(server_data.fields(cfg[4]))[1],base+b"/master-data/%s")
    def test_master_and_errors(self):
        self.assertEqual(rpc(self.grpc,MASTER)[0],9)
        (self.data/"master.bin.e").write_bytes(b"synthetic master")
        self.addCleanup((self.data/"master.bin.e").unlink)
        status,body=rpc(self.grpc,MASTER);self.assertEqual(status,0)
        self.assertTrue(dict(server_data.fields(body))[1].startswith(b"20240404193219_"))
        for path in ("/master-data/test","/assets/release/test/database.bin.e","/assets/release/20240404193219/database.bin?x=3"):
            self.assertEqual(self.http_get("GET",path)[2],b"synthetic master")
        self.assertEqual(rpc(self.grpc,"/apb.api.quest.QuestService/StartQuest")[0],12)
        self.assertEqual(rpc(self.grpc,CONFIG,b"invalid")[0],3)
if __name__=="__main__":unittest.main(verbosity=2)
