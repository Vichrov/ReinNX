// Only Bunker's data-driven web handlers share this player. Keep file serving,
// health checks and the title-screen documents independent of the Go task.
void apbPage(int c,LocalPlayer& player,const std::string& path,bool head,bool post,const std::string& req){
    if(path.size()>4096 || path.find(char(0))!=path.npos){reply(c,"400 Bad Request");return;}
    std::string body;
    if(post){
        auto pos=req.find("\r\n\r\n");
        auto hdr=req.substr(0,pos+2);
        for(char& v:hdr)v=char(tolower((unsigned char)v));
        auto size=hdr.find("\r\ncontent-length:");
        if(size==hdr.npos || hdr.find("\r\ntransfer-encoding:")!=hdr.npos ||
           hdr.find("\r\ncontent-length:",size+1)!=hdr.npos){reply(c,"400 Bad Request");return;}
        auto begin=hdr.find_first_not_of(" \t",size+17);
        uint64_t len=0;
        if(begin==hdr.npos||!decimal(std::string_view(hdr).substr(begin,hdr.find("\r\n",begin)-begin),len)||len>65536){
            reply(c,"400 Bad Request");return;
        }
        body=req.substr(pos+4);
        if(body.size()>len){reply(c,"400 Bad Request");return;}
        while(body.size()<len){
            char chunk[2048];
            ssize_t n=recv(c,chunk,std::min<size_t>(sizeof chunk,len-body.size()),0);
            if(n<0 && errno==EINTR)continue;
            if(n<=0)return;
            body.append(chunk,n);
        }
    }
    Bytes data(5,0),out;
    auto field=[&](const std::string& v){data.insert(data.end(),v.begin(),v.end());data.push_back(0);};
    field(post?"POST":"GET");field(path);data.insert(data.end(),body.begin(),body.end());
    std::string meta;
    int rc;
    {
        auto& e=player.embedded;
        std::lock_guard<std::mutex> lock(e.guard);
        rc=e.ready?e.call("@web",data,out,meta):14;
    }
    auto a=meta.find('\n'),b=meta.find('\n',a+1);
    if(rc||a!=3||b==meta.npos||meta.find('\r')!=meta.npos||meta.find('\n',b+1)!=meta.npos){
        reply(c,"503 Service Unavailable");return;
    }
    auto code=meta.substr(0,3),type=meta.substr(a+1,b-a-1),loc=meta.substr(b+1);
    std::string extra="Cache-Control: no-store\r\n";
    if(!loc.empty())extra+="Location: "+loc+"\r\n";
    nxLog("WEB APB "+logPath(path)+" "+code);
    reply(c,code+(code=="200"?" OK":code=="303"?" See Other":" Error"),std::string(out.begin(),out.end()),head,extra,type);
}
