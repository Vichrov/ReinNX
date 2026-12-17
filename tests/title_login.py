"""Loopback test only. Drive pre-auth RPCs on a single HTTP/2 channel."""
from h2.config import H2Configuration
from h2.connection import H2Connection
from h2.events import DataReceived, StreamEnded, TrailersReceived
import socket
from seed import msg,fields,USER

def login(port, returning, signature, uuid='u'+'0'*32+'42'):
    h=H2Connection(config=H2Configuration(client_side=True,header_encoding='utf-8'))
    h.initiate_connection()
    with socket.create_connection(('127.0.0.1',port),timeout=4) as sock:
        def call(method,body,expected=0):
            stream=h.get_next_available_stream_id()
            h.send_headers(stream,[(':method','POST'),(':scheme','http'),(':authority',f'127.0.0.1:{port}'),
                                   (':path',USER+method),('te','trailers'),('content-type','application/grpc')])
            h.send_data(stream,b'\0'+len(body).to_bytes(4,'big')+body,end_stream=True)
            data=bytearray()
            trailers={}
            while True:
                pending=h.data_to_send()
                if pending:sock.sendall(pending)
                chunk=sock.recv(16384)
                assert chunk,'channel closed'
                for event in h.receive_data(chunk):
                    if isinstance(event,DataReceived):
                        assert event.stream_id==stream
                        data.extend(event.data)
                        h.acknowledge_received_data(event.flow_controlled_length,stream)
                    elif isinstance(event,TrailersReceived):
                        trailers=dict(event.headers)
                    elif isinstance(event,StreamEnded):
                        assert event.stream_id==stream
                        assert trailers.get('grpc-status')==str(expected),(method,trailers)
                        if expected:
                            assert not data
                            return
                        assert data[:5]==b'\0'+(len(data)-5).to_bytes(4,'big')
                        if method=='GetAndroidArgs':
                            assert int(trailers['x-apb-response-datetime'])>0
                        return bytes(data[5:])
        if not returning:
            # Same message shape and frame length as the failing console run.
            registration=msg(1,uuid)+msg(2,b't'*36)+msg(3,b's'*45)
            assert len(registration)+5==127
            reg=dict(fields(call('RegisterUser',registration)))
            assert reg[1]==42
            signature=reg[2]
        package='com.square_enix.android_googleplay.nierspww'
        args=msg(1,uuid)+msg(2,signature)+msg(4,package)
        # Match the 106-byte request from the console using synthetic data.
        assert len(args)+5==106,len(args)+5
        for _ in range(2):
            assert call('GetAndroidArgs',args)==msg(1,'Mama')+msg(2,'1234567890')
        call('GetAndroidArgs',b'\x0a\x06x',3)
        call('GetAndroidArgsExtra',args,12)
        call('Auth',msg(1,'different'),7)
        auth=dict(fields(call('Auth',msg(1,uuid)+msg(2,signature))))
        assert auth[4]==42 and auth[1] and auth[3]==signature
        return uuid,signature,auth[1].decode()
