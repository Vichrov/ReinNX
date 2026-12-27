#include <functional>
#include <tuple>
// Local bootstrap services. Protocol names and Octo routes follow Lunar Tear (MIT).
#include "jni_text.hpp"
#include "server.hpp"
#include "apb_error.hpp"
#ifdef __SWITCH__
#include "diagnostics.hpp"
#endif
#include "loopback.hpp"
#include <chrono>
#include <cctype>
#include <nghttp2/nghttp2.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <poll.h>
#include <sys/stat.h>
#include <unistd.h>
#include <algorithm>
#include <atomic>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <ctime>
#include <random>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#include <string_view>
#include <charconv>
#ifdef __SWITCH__
#include <switch.h>
#elif defined(REIN_APB_LINUX)
#include <sys/random.h>
static void randomGet(void* p,size_t n){if(getrandom(p,n,0)!=(long)n)abort();}
#endif
#if defined(__SWITCH__) || defined(REIN_APB_LINUX)
#include "apb_protocol.h"
#include "apb_save.hpp"
#include "image.hpp"
#define REIN_EMBEDDED_APB 1
#endif
#include "quest_catalog.hpp"
void nxLog(const std::string&);
namespace {
struct LocalPlayer;
#ifdef REIN_EMBEDDED_APB
void apbPage(int c,LocalPlayer& player,const std::string& path,bool head,bool post,const std::string& req);
#endif
struct State {
    std::shared_ptr<LocalPlayer> player;
    std::string dir,base;
    int ports[2]{},listeners[2]{-1,-1};
    std::atomic<bool> stop{false};
    std::thread threads[2];
    unsigned requests=0,misses=0; // accessed on the single HTTP thread

};
static std::unique_ptr<State> server;
bool sendAll(int fd,const void* bytes,size_t size){
    auto p=static_cast<const char*>(bytes);
    while(size){ssize_t n=send(fd,p,size,0);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return false;
        p+=n;size-=n;
    }return true;
}
bool text(int fd,const std::string& s){return sendAll(fd,s.data(),s.size());}
void timeout(int fd){timeval t{2,0};setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,&t,sizeof(t));setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,&t,sizeof(t));}
int listenLocal(int port){
    int s=socket(AF_INET,SOCK_STREAM,0);if(s<0)return -1;
    int one=1;setsockopt(s,SOL_SOCKET,SO_REUSEADDR,&one,sizeof(one));
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    if(bind(s,(sockaddr*)&a,sizeof(a))||listen(s,8)){
        int e=errno;close(s);errno=e;return -1;
    }
    return s;
}
using File=std::unique_ptr<FILE,decltype(&fclose)>;
struct Slice {std::string path,mime;uint64_t offset=0,size=0;};
bool fileSlice(const std::string& path,const char* mime,Slice& s){
    struct stat st{};if(stat(path.c_str(),&st) || !S_ISREG(st.st_mode))return false;
    s={path,mime,0,(uint64_t)st.st_size};return true;
}
int nibble(char c){if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;if(c>='A'&&c<='F')return c-'A'+10;return -1;}
// The setup index is sorted and immutable throughout a game session.
// Cache the first 12 levels of binary search (4095 rows, under 0.5 MiB).
// Keep the full key comparison, part bounds and actual file reads intact.
constexpr size_t stride=116;
using IndexRow=std::array<uint8_t,stride>;
struct OctoIndex {
    std::mutex guard;
    char root[512]{};
    int64_t bytes=-1;
    std::array<IndexRow,4096> rows{};
    std::array<bool,4096> present{};
    unsigned hits=0,reads=0,queries=0;
    // A single sequential read replaces thousands of small random SD reads.
    std::unique_ptr<IndexRow[]> full;
    void reset(){full.reset();bytes=-1;present.fill(false);hits=reads=queries=0;}
};
static OctoIndex indexCache;
bool objectSlice(const std::string& root,const std::string& type,const std::string& encoded,Slice& result){
    std::string key=type+"|";
    for(size_t i=0;i<encoded.size();i++){
        char c=encoded[i];
        if(c=='%'){if(i+2>=encoded.size())return false;int a=nibble(encoded[i+1]),b=nibble(encoded[i+2]);if(a<0||b<0)return false;c=char(a*16+b);i+=2;}
        if(!c||key.size()>=95)return false;
        key+=c;
    }
    auto& cache=indexCache;
    std::unique_lock<std::mutex> guard(cache.guard);
    bool use=root.size()<sizeof(cache.root);
    File f(nullptr,fclose);
    int64_t length=cache.bytes;
    if(!use || !cache.full || root!=cache.root){
        f.reset(fopen((root+"/objects.idx").c_str(),"rb"));
        if(!f || fseeko(f.get(),0,SEEK_END))return false;
        length=ftello(f.get());if(length<=0 || length%stride)return false;
        if(use && (cache.bytes!=length || root!=cache.root)){
            cache.reset();cache.bytes=length;memcpy(cache.root,root.c_str(),root.size()+1);
            if(length<=24*1024*1024){
                auto rows=static_cast<size_t>(length)/stride;
                std::unique_ptr<IndexRow[]> buf(new(std::nothrow) IndexRow[rows]);
                if(buf && !fseeko(f.get(),0,SEEK_SET) && fread(buf.get(),stride,rows,f.get())==rows){
                    cache.full=std::move(buf);
                    nxLog("OCTO resident index rows="+std::to_string(rows));
                }else clearerr(f.get());
            }
        }
    }
    int64_t lo=0,hi=length/stride;
    uint64_t node=1;
    while(lo<hi){
        auto mid=(lo+hi)/2;IndexRow row;
        bool keep=use && node<cache.rows.size();
        if(use && cache.full){row=cache.full[mid];if(row[95])return false;++cache.hits;}
        else if(keep && cache.present[node]){
            row=cache.rows[node];++cache.hits;
        }else{
            if(fseeko(f.get(),mid*stride,SEEK_SET)||fread(row.data(),1,stride,f.get())!=stride||row[95])return false;
            ++cache.reads;
            if(keep){cache.rows[node]=row;cache.present[node]=true;}
        }
        int cmp=key.compare((char*)row.data());
        if(cmp<0){hi=mid;node*=2;continue;}
        if(cmp>0){lo=mid+1;node=node*2+1;continue;}
        unsigned n=++cache.queries,hits=cache.hits,reads=cache.reads;
        guard.unlock();
        if(!(n%256))nxLog("OCTO index lookups="+std::to_string(n)+" hits="+std::to_string(hits)+" rowReads="+std::to_string(reads));
        uint32_t part;uint64_t off,size;
        memcpy(&part,&row[96],4);memcpy(&off,&row[100],8);memcpy(&size,&row[108],8);
        char name[32];snprintf(name,sizeof(name),"/part-%04u.bin",part);
        if(!fileSlice(root+name,"application/octet-stream",result) || off>result.size || size>result.size-off)return false;
        result.offset=off;result.size=size;return true;
    }return false;
}
bool decimal(std::string_view s,uint64_t& n){if(s.empty())return false;auto r=std::from_chars(s.data(),s.data()+s.size(),n);return r.ec==std::errc() && r.ptr==s.data()+s.size();}
bool route(const State& st,std::string path,Slice& s) {
    auto q=path.find('?');if(q!=path.npos)path.resize(q);
    if(path.rfind("/v1/list/",0)==0 || (path.rfind("/v2/pub/a/",0)==0 && path.find("/list/")!=path.npos))return fileSlice(st.dir+"/list.bin","application/x-protobuf",s);
    auto sepName=path.rfind('/');
    auto name=path.substr(sepName==path.npos?0:sepName+1);
    if((path.find("/assets/release/")!=path.npos && (name=="database.bin.e" || name=="database.bin")) || path.rfind("/master-data/",0)==0)
        return fileSlice(st.dir+"/master.bin.e","application/octet-stream",s);
    auto at=path.find("/unso-");if(at==path.npos)return false;
    auto sep=path.find('/',at+6);if(sep==path.npos || sep+1>=path.size())return false;
    auto dash=path.rfind('-',sep);if(dash==path.npos || dash<at)return false;
    auto type=path.substr(dash+1,sep-dash-1);
    return (type=="assetbundle"||type=="resources")&&objectSlice(st.dir,type,path.substr(sep+1),s);
}
bool reply(int c,const std::string& status,const std::string& body="",bool head=false,
           const std::string& extra="",const std::string& mime="text/plain"){
    return text(c,"HTTP/1.1 "+status+"\r\nConnection: close\r\nContent-Type: "+mime+"\r\n"+extra+
                  "Content-Length: "+std::to_string(body.size())+"\r\n\r\n") && (head||text(c,body));
}
// Lunar Tear, server/internal/service/octo.go: renderStaticTermsPage,
// handleWebAPI (MIT, vendor/lunar-tear/LICENSE). Global's title screen
// requests the document version before it starts a gRPC session. Returning
// an empty 200 also fails: the client extracts the decimal text inside ###.
bool staticDocument(int c,const std::string& path,bool head){
    constexpr char prefix[]="/web/static/";
    if(path.rfind(prefix,0)!=0)return false;
    auto end=path.find('/',sizeof(prefix)-1);
    if(end==path.npos)return false;
    auto language=path.substr(sizeof(prefix)-1,end-(sizeof(prefix)-1));
    if(language.empty() || language.size()>20 ||
       language.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_")!=language.npos)
        return false;
    auto part=path.substr(end);
    if(part.size()>1 && part.back()=='/')part.pop_back();
    bool terms=part=="/terms/termsofuse";
    if(!terms && part!="/terms/privacypolicy" && part!="/terms/privacy")return false;
    std::string title=terms?"Terms of Service":"Privacy Policy";
    auto page="<html><head><title>"+title+"</title></head><body><h1>"+title+
              "</h1><p>Language: "+language+"</p><p>Version: ###123###</p></body></html>";
    bool ok=reply(c,"200 OK",page,head,terms?"Access-Control-Allow-Origin: *\r\n":"","text/html; charset=utf-8");
    nxLog(std::string("WEB ")+(head?"HEAD ":"GET ")+path+(ok?" 200 version=123":" send failed"));
    return true;
}
std::string logPath(std::string path){
    path.resize(std::min<size_t>(path.find('?'),std::min<size_t>(path.size(),160)));
    for(char& v:path)if(static_cast<unsigned char>(v)<32 || v==127)v='?';
    return path;
}
void http(int c,State& st){
    std::string req;char b[2048];
    while(req.find("\r\n\r\n")==req.npos){ssize_t n=recv(c,b,sizeof(b),0);if(n<0 && errno==EINTR)continue;
        if(n<=0){if(n<0)nxLog("HTTP recv errno="+std::to_string(errno));return;}req.append(b,n);if(req.size()>16384){reply(c,"431 Request Header Fields Too Large");return;}}
    auto a=req.find(' '),z=a==req.npos?req.npos:req.find(' ',a+1);
    if(z==req.npos){reply(c,"400 Bad Request");return;}
    std::string path=req.substr(a+1,z-a-1);bool head=req.substr(0,a)=="HEAD";
#ifdef REIN_EMBEDDED_APB
    auto resource=path.substr(0,path.find('?'));
    if(st.player && (resource.find("/panelmission/")!=path.npos || resource.find("/api/wm/panel_mission/")!=path.npos ||
        resource.find("/gacha-rate")!=path.npos || resource.find("/gacha/box")!=path.npos || resource.find("/gacha-detail")!=path.npos)){
        if(!head && req.substr(0,a)!="GET" && req.substr(0,a)!="POST"){reply(c,"405 Method Not Allowed");return;}
        apbPage(c,*st.player,path,head,req.substr(0,a)=="POST",req);return;
    }
#endif
    if(!head&&req.substr(0,a)!="GET"){reply(c,"405 Method Not Allowed");return;}
    if(path=="/nx/health"){reply(c,"200 OK","rein-nx\n",head);return;}
    if(path=="/companion/health"){reply(c,"200 OK",R"({"status":"ok","service":"lunar-tear"})",head);return;}
    // Lunar Tear handleOctoV2: /info is an empty protobuf. Unknown endpoints
    // are still reported as missing so new dependencies stay visible.
    auto endpoint=path.substr(0,path.find('?'));
    if(staticDocument(c,endpoint,head))return;
    if(endpoint.rfind("/v2/pub/a/",0)==0 && endpoint.size()>5 && endpoint.compare(endpoint.size()-5,5,"/info")==0){
        bool ok=reply(c,"200 OK","",head,"","application/x-protobuf");
        nxLog(std::string("OCTO info ")+(ok?"200":"send failed"));return;
    }
    Slice s;if(!route(st,endpoint,s)){
        reply(c,"404 Not Found","",head);
        if(++st.misses<=32 || !(st.misses%128))
            nxLog("OCTO 404 "+logPath(endpoint)+" misses="+std::to_string(st.misses));
        return;
    }
    uint64_t first=0,last=s.size?s.size-1:0;bool partial=false;
    std::string low=req;std::transform(low.begin(),low.end(),low.begin(),[](unsigned char v){return char(tolower(v));});
    auto range=low.find("\r\nrange:");
    if(range!=req.npos){
        size_t pos=low.find_first_not_of(" \t",range+8);auto end=low.find("\r\n",pos);
        auto val=std::string_view(low).substr(pos,end-pos);
        bool valid=false;
        if(s.size && val.rfind("bytes=",0)==0){val.remove_prefix(6);auto dash=val.find('-');if(dash!=val.npos){
            auto left=val.substr(0,dash),right=val.substr(dash+1);
            if(left.empty()){uint64_t suffix=0;valid=decimal(right,suffix)&&suffix>0;if(valid)first=s.size-std::min(s.size,suffix);}
            else {valid=decimal(left,first)&&(right.empty()||decimal(right,last))&&first<=last&&first<s.size;last=std::min(last,s.size-1);}
        }}
        if(!valid){reply(c,"416 Range Not Satisfiable","",head,"Content-Range: bytes */"+std::to_string(s.size)+"\r\n");return;}partial=true;
    }
    File f(fopen(s.path.c_str(),"rb"),fclose);if(!f||fseeko(f.get(),s.offset+first,SEEK_SET)){reply(c,"500 Internal Server Error");return;}
    uint64_t count=s.size?last-first+1:0;
    std::string hdr=partial?"206 Partial Content":"200 OK";
    std::string response="HTTP/1.1 "+hdr+"\r\nConnection: close\r\nAccept-Ranges: bytes\r\nContent-Type: "+s.mime+"\r\nContent-Length: "+std::to_string(count)+"\r\n";
    if(partial)response+="Content-Range: bytes "+std::to_string(first)+"-"+std::to_string(last)+"/"+std::to_string(s.size)+"\r\n";
    if(!text(c,response+"\r\n")){nxLog("OCTO header failed "+logPath(endpoint));return;}
    if(++st.requests<=24 || !(st.requests%128) || endpoint.find("/unso-")==endpoint.npos)
        nxLog(std::string("OCTO ")+(head?"HEAD ":"GET ")+logPath(endpoint)+" "+hdr+" bytes="+
              std::to_string(count)+" requests="+std::to_string(st.requests));
    if(head)return;
    std::vector<uint8_t> buf(32768);
    while(count){size_t want=std::min<uint64_t>(count,buf.size()),n=fread(buf.data(),1,want,f.get());if(n==0||!sendAll(c,buf.data(),n)){nxLog("OCTO interrupted "+logPath(endpoint));return;}count-=n;}
}
using Bytes=std::vector<uint8_t>;
void vnum(Bytes& b,uint64_t v){while(v>=128){b.push_back((v&127)|128);v>>=7;}b.push_back(v);}
void number(Bytes& b,unsigned field,uint64_t v){vnum(b,field<<3);vnum(b,v);}
void message(Bytes& b,unsigned field,const Bytes& data){vnum(b,(field<<3)|2);vnum(b,data.size());b.insert(b.end(),data.begin(),data.end());}
void stringField(Bytes& b,unsigned n,const std::string& s){message(b,n,Bytes(s.begin(),s.end()));}
Bytes config(const State& st){
    Bytes api,octo,web,master,all;
    stringField(api,1,"127.0.0.1");number(api,2,st.ports[1]);
    number(octo,1,1);number(octo,2,1);stringField(octo,3,"secret");stringField(octo,4,"aeskey");stringField(octo,5,st.base);
    stringField(web,1,st.base);stringField(master,1,st.base+"/master-data/%s");
    message(all,1,api);message(all,2,octo);message(all,3,web);message(all,4,master);return all;
}
#include "local_player.inc"
#ifdef REIN_EMBEDDED_APB
#include "apb_http.inc"
#endif
struct Rpc {std::string path,method,mime,token,updates;Bytes input,output;size_t pos=0;bool excess=false;int status=0;};
struct Connection {int fd;State& st;std::map<int32_t,Rpc> streams;};
nghttp2_nv header(const char* k,const char* v){
    return {(uint8_t*)k,(uint8_t*)v,strlen(k),strlen(v),NGHTTP2_NV_FLAG_NONE};
}
ssize_t sent(nghttp2_session*,const uint8_t* d,size_t n,int,void* u){
    return sendAll(((Connection*)u)->fd,d,n)?ssize_t(n):NGHTTP2_ERR_CALLBACK_FAILURE;
}
int beginHeaders(nghttp2_session*,const nghttp2_frame* f,void* u){
    if(f->headers.cat==NGHTTP2_HCAT_REQUEST)((Connection*)u)->streams.try_emplace(f->hd.stream_id);return 0;
}
int gotHeader(nghttp2_session*,const nghttp2_frame* f,const uint8_t* k,size_t kl,const uint8_t* v,size_t vl,uint8_t,void* u){
    if(f->headers.cat!=NGHTTP2_HCAT_REQUEST)return 0;
    auto& r=((Connection*)u)->streams.at(f->hd.stream_id);std::string_view key((char*)k,kl);
    if(vl>1024){r.excess=true;return 0;}
    if(key==":path")r.path.assign((char*)v,vl);
    if(key==":method")r.method.assign((char*)v,vl);
    if(key=="x-apb-session-key")r.token.assign((char*)v,vl);
    if(key=="content-type")r.mime.assign((char*)v,vl);return 0;
}
int data(nghttp2_session*,uint8_t,int32_t id,const uint8_t* p,size_t n,void* u){
    auto& m=((Connection*)u)->streams;auto it=m.find(id);if(it==m.end())return 0;
    auto& r=it->second;if(r.input.size()+n<=(4u<<20)+5)r.input.insert(r.input.end(),p,p+n);else r.excess=true;return 0;
}
ssize_t responseData(nghttp2_session* session,int32_t id,uint8_t* dst,size_t len,uint32_t* flags,nghttp2_data_source* source,void*){
    auto& r=*(Rpc*)source->ptr;size_t n=std::min(len,r.output.size()-r.pos);if(n)memcpy(dst,r.output.data()+r.pos,n);r.pos+=n;
    if(r.pos==r.output.size()){
        *flags|=NGHTTP2_DATA_FLAG_EOF|NGHTTP2_DATA_FLAG_NO_END_STREAM;
        std::string code=std::to_string(r.status),stamp=std::to_string(nowSeconds()*1000);
        nghttp2_nv trailers[5]={header("grpc-status",code.c_str()),header("x-apb-response-datetime",stamp.c_str())};
        bool account=r.path=="/apb.api.user.UserService/Auth"||r.path=="/apb.api.user.UserService/RegisterUser"||r.path=="/apb.api.user.UserService/TransferUser";
        size_t count=account?1:2;
        ApbErrorFields fault;
        if(!account && !r.updates.empty()){
            if(!r.status)trailers[count++]=header("x-apb-update-user-data-names",r.updates.c_str());
            else if(fault.decode(r.updates)){
                trailers[count++]=header("x-apb-screen-transition-type",fault.transition.c_str());
                trailers[count++]=header("x-apb-message-code",fault.code.c_str());
                trailers[count++]=header("x-apb-message-text-id",fault.text.c_str());
            }
        }
        if(nghttp2_submit_trailer(session,id,trailers,count))return NGHTTP2_ERR_CALLBACK_FAILURE;
    }return n;
}
int frame(nghttp2_session* session,const nghttp2_frame* f,void* u){
    if((f->hd.type!=NGHTTP2_DATA && f->hd.type!=NGHTTP2_HEADERS) || !(f->hd.flags&NGHTTP2_FLAG_END_STREAM))return 0;
    auto& conn=*(Connection*)u;auto it=conn.streams.find(f->hd.stream_id);if(it==conn.streams.end())return 0;
    auto& r=it->second;Bytes body;auto t0=std::chrono::steady_clock::now();
#ifdef __SWITCH__
    startupdiag::rpc(r.path.c_str(),-1);
#endif
    if(r.method!="POST" || r.mime.rfind("application/grpc",0)!=0 || r.excess || r.input.size()<5 || r.input[0] ||
       ((uint32_t(r.input[1])<<24)|(uint32_t(r.input[2])<<16)|(uint32_t(r.input[3])<<8)|r.input[4])!=r.input.size()-5)r.status=3;
    else if(r.path=="/grpc.health.v1.Health/Check" && r.input.size()==5)number(body,1,1);
    else if(r.path=="/apb.api.config.ConfigService/GetReviewServerConfig")body=config(conn.st);
    else if(conn.st.player)r.status=conn.st.player->call(r.path,r.input,r.token,body,&r.updates);
    else if(r.path=="/apb.api.data.DataService/GetLatestMasterDataVersion"){
        struct stat st{};
        if(stat((conn.st.dir+"/master.bin.e").c_str(),&st))r.status=9;
        else stringField(body,1,"20240404193219_"+std::to_string(int64_t(st.st_mtime)*1000));
    }else r.status=12;
    if(!r.status){r.output={0,uint8_t(body.size()>>24),uint8_t(body.size()>>16),uint8_t(body.size()>>8),uint8_t(body.size())};r.output.insert(r.output.end(),body.begin(),body.end());}
#ifdef __SWITCH__
    startupdiag::rpc(r.path.c_str(),r.status);
#endif
    nxLog("gRPC "+logPath(r.path)+" grpc-status="+std::to_string(r.status)+
          " in="+std::to_string(r.input.size())+" out="+std::to_string(r.output.size())+" ms="+std::to_string(
              std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-t0).count()));
    nghttp2_nv h[]={header(":status","200"),header("content-type","application/grpc")};
    nghttp2_data_provider dp{};dp.source.ptr=&r;dp.read_callback=responseData;
    return nghttp2_submit_response(session,f->hd.stream_id,h,2,&dp);
}
int closed(nghttp2_session*,int32_t id,uint32_t,void* u){((Connection*)u)->streams.erase(id);return 0;}
// Keep one event loop for all gRPC channels so a long-lived config channel
// cannot block the API channel. This also serializes writes to LocalPlayer.
struct Channel {
    Connection c;
    nghttp2_session* h2=nullptr;
    Channel(int client,State& state):c{client,state,{}}{}
    ~Channel(){if(h2)nghttp2_session_del(h2);close(c.fd);}
    Channel(const Channel&)=delete;
    bool start(){
        nghttp2_session_callbacks* cb=nullptr;
        if(nghttp2_session_callbacks_new(&cb))return false;
        nghttp2_session_callbacks_set_send_callback(cb,sent);
        nghttp2_session_callbacks_set_on_begin_headers_callback(cb,beginHeaders);
        nghttp2_session_callbacks_set_on_header_callback(cb,gotHeader);
        nghttp2_session_callbacks_set_on_data_chunk_recv_callback(cb,data);
        nghttp2_session_callbacks_set_on_frame_recv_callback(cb,frame);
        nghttp2_session_callbacks_set_on_stream_close_callback(cb,closed);
        int rc=nghttp2_session_server_new(&h2,cb,&c);
        nghttp2_session_callbacks_del(cb);
        if(rc)return false;
        nghttp2_settings_entry setting{NGHTTP2_SETTINGS_MAX_CONCURRENT_STREAMS,8};
        return !nghttp2_submit_settings(h2,NGHTTP2_FLAG_NONE,&setting,1) && !nghttp2_session_send(h2);
    }
    bool pump(){
        std::array<uint8_t,8192> buf;
        auto n=recv(c.fd,buf.data(),buf.size(),0);
        if(n<0 && (errno==EAGAIN||errno==EWOULDBLOCK||errno==EINTR))return true;
        if(n<=0)return false;
        auto used=nghttp2_session_mem_recv(h2,buf.data(),n);
        if(used<0){nxLog("gRPC h2 "+std::string(nghttp2_strerror(int(used))));return false;}
        return used==n && !nghttp2_session_send(h2) && nghttp2_session_want_read(h2);
    }
};
// A single owner for each listening socket. Rebinding must not discard
// the player's session or established HTTP/2 channels. Never replay a POST.
void releaseListener(State& st,int side){
    int& fd=st.listeners[side];
    if(fd<0)return;
    sockaddr_in local{};socklen_t n=sizeof(local);
    int rc=getsockname(fd,(sockaddr*)&local,&n);
    // A descriptor closed behind our back may now point to an unrelated file.
    if(rc==0 && local.sin_family==AF_INET && ntohs(local.sin_port)==st.ports[side] &&
       local.sin_addr.s_addr==htonl(INADDR_LOOPBACK))close(fd);
    loopback::slots[side].fd=-1;fd=-1;
}
void publishListener(State& st,int side){
    auto& l=loopback::slots[side];
    l.fd=st.listeners[side];l.port=st.ports[side];
    unsigned generation=++l.generation;
    nxLog("LOCAL listening port="+std::to_string(l.port.load())+" fd="+std::to_string(l.fd.load())+
          " generation="+std::to_string(generation));
}
void serve(State& st,int side){
    constexpr size_t limit=6;
    std::array<std::unique_ptr<Channel>,limit> channels;
    auto& l=loopback::slots[side];
    int& listener=st.listeners[side];
    unsigned opened=0,retries=0;
    auto reset=[&](const char* reason,int code){
        nxLog("LOCAL reset port="+std::to_string(st.ports[side])+" fd="+std::to_string(listener)+
              " reason="+reason+" code="+std::to_string(code));
        releaseListener(st,side);
    };
    while(!st.stop){
        if(l.requested.exchange(false) && listener>=0)reset("connect-refused",ECONNREFUSED);
        if(listener<0){
            listener=listenLocal(st.ports[side]);
            if(listener<0){
                int e=errno;
                if(++retries<=3 || retries%40==0)
                    nxLog("LOCAL rebind port="+std::to_string(st.ports[side])+" errno="+std::to_string(e));
                std::this_thread::sleep_for(std::chrono::milliseconds(200));
                continue;
            }
            retries=0;publishListener(st,side);
        }
        // Do not pass negative fds to older platform poll implementations.
        std::array<pollfd,limit+1> fds{};
        std::array<unsigned,limit+1> slot{};
        fds[0]={listener,POLLIN,0};size_t count=1;
        for(unsigned i=0;i<limit;++i)if(channels[i]){
            slot[count]=i;fds[count++]={channels[i]->c.fd,POLLIN,0};
        }
        int rc=poll(fds.data(),count,150);
        if(st.stop)break;
        if(rc<0){
            int e=errno;
            if(e==EINTR)continue;
            // libnx can reject the entire array when just one client is gone.
            bool dropped=false;
            for(auto& channel:channels)if(channel){
                pollfd one{channel->c.fd,POLLIN,0};
                if((poll(&one,1,0)<0 && errno!=EINTR) || (one.revents&POLLNVAL)){
                    channel.reset();dropped=true;
                }
            }
            if(!dropped)reset("poll-errno",e);
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
            continue;
        }
        if(!rc){
#ifdef __SWITCH__
            // Auth has already been flushed. Use the quiet asset-loading
            // interval before GetUserData, without a second Go worker.
            if(side==1 && st.player)st.player->warmOnIdle();
#endif
            continue;
        }
        for(size_t k=1;k<count;++k){
            auto& channel=channels[slot[k]];
            if(fds[k].revents && (!(fds[k].revents&POLLIN) || !channel->pump()))channel.reset();
        }
        if(fds[0].revents&(POLLNVAL|POLLERR|POLLHUP)){
            reset("poll-events",fds[0].revents);continue;
        }
        if(!(fds[0].revents&POLLIN))continue;
        int client=accept(listener,nullptr,nullptr);
        if(client<0){
            int e=errno;
            if(e==EINTR || e==EAGAIN || e==EWOULDBLOCK || e==ECONNABORTED)continue;
            if(e==EBADF || e==ENOTSOCK || e==EINVAL)reset("accept-errno",e);
            else nxLog("LOCAL accept errno="+std::to_string(e));
            std::this_thread::sleep_for(std::chrono::milliseconds(75));
            continue;
        }
        if(!side){timeout(client);http(client,st);close(client);continue;}
        auto it=std::find_if(channels.begin(),channels.end(),[](auto& p){return !p;});
        if(it==channels.end()){close(client);nxLog("gRPC channel limit");continue;}
        timeout(client);
        *it=std::make_unique<Channel>(client,st);
        if(!(*it)->start()){it->reset();nxLog("gRPC init error");continue;}
        if(opened++<12)nxLog("gRPC channel opened slot="+std::to_string(it-channels.begin()));
    }
}
void stopWorkers(State& st){
    st.stop=true;
    for(auto& t:st.threads)if(t.joinable())t.join();
    for(int i=0;i<2;++i){
        auto& l=loopback::slots[i];
        l.port=0;l.requested=false;
        releaseListener(st,i);
    }
}
}
bool serverStart(const std::string& root,int httpPort,int grpcPort,const std::string& saves){
    if(server)return true;
    {std::lock_guard<std::mutex> lock(indexCache.guard);indexCache.reset();}
    auto s=std::make_unique<State>();s->dir=root;s->ports[0]=httpPort;s->ports[1]=grpcPort;s->base="http://127.0.0.1:"+std::to_string(httpPort);
    if(!saves.empty()){
        s->player=std::make_shared<LocalPlayer>();
        if(!s->player->open(root,saves)){nxLog("LOCAL invalid player.seed or save folder");return false;}
    }
    for(int i=0;i<2;i++)if((s->listeners[i]=listenLocal(s->ports[i]))<0){
        nxLog("SERVER bind failed port="+std::to_string(s->ports[i])+" errno="+std::to_string(errno));
        for(auto fd:s->listeners)if(fd>=0)close(fd);return false;}
    for(int i=0;i<2;i++)publishListener(*s,i);
    try {for(int i=0;i<2;i++)s->threads[i]=std::thread(serve,std::ref(*s),i);}
    catch(...){stopWorkers(*s);nxLog("SERVER thread allocation failed");return false;}
    server=std::move(s);nxLog("SERVER loopback HTTP="+std::to_string(httpPort)+" h2c="+std::to_string(grpcPort));return true;
}
// Quiesce worker threads without tearing down APB while the guest is mapped.
void serverQuiesce(){if(server)stopWorkers(*server);}
void serverStop(){if(!server)return;stopWorkers(*server);server.reset();}
bool serverHealth(int port){
    int c=socket(AF_INET,SOCK_STREAM,0);if(c<0)return false;timeout(c);
    sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(port);a.sin_addr.s_addr=htonl(INADDR_LOOPBACK);bool ok=false;
    if(!connect(c,(sockaddr*)&a,sizeof(a)) && text(c,"GET /nx/health HTTP/1.1\r\nHost: localhost\r\n\r\n")){
        char b[512];std::string all;ssize_t n;while((n=recv(c,b,sizeof(b),0))>0 && all.size()<1024)all.append(b,n);
        ok=all.rfind("HTTP/1.1 200",0)==0 && all.find("\r\n\r\nrein-nx\n")!=all.npos;
    }close(c);return ok;
}

// Same index, offsets and URL handling as the local Bunker HTTP service.
// This never connects to a remote host, even for an original CDN URL.
bool localOctoSlice(const std::string& root,const std::string& url,std::string& file,uint64_t& offset,uint64_t& size){
    auto start=url.find("://");
    auto slash=start==url.npos?0:url.find('/',start+3);
    if(slash==url.npos)return false;
    auto endpoint=url.substr(slash);
    endpoint.resize(std::min(endpoint.size(),endpoint.find_first_of("?#")));
    State view;view.dir=root;
    Slice slice;
    if(endpoint.empty() || endpoint.front()!='/' || !route(view,endpoint,slice))return false;
    file=slice.path;offset=slice.offset;size=slice.size;return true;
}
