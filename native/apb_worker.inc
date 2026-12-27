// One APB instance per LocalPlayer, serialized across h2 and local web pages.
struct Embedded {
    std::mutex guard;
    ApbServer server{};
    ApbSave slots;
    nxelf::Mapping image;
    bool attempted=false,ready=false,blocked=false;
    void stop(){
        ready=false;
        if(server.master)fclose(server.master);
        server.master=nullptr;
        apb_close(&server.vm);
        if(image.write)nxelf::release(image);
    }
    ~Embedded(){stop();}
    bool load(const std::string& base,const Bytes& initial,uint64_t id){
        auto started=std::chrono::steady_clock::now();
        File file(fopen("romfs:/rnx.apb","rb"),fclose);
        uint32_t h[8];
        if(!file||fread(h,4,8,file.get())!=8||h[0]!=0x31425041||!h[1]||h[1]>48*1024*1024)return false;
        std::string why;
        if(!nxelf::reserve(image,h[1],why)){nxLog("APB reserve "+why);return false;}
        if(!apb_load(file.get(),h,image.write,(uintptr_t)image.run,&server.vm))return false;
        if(!nxelf::publish(image,{{0,h[3],5},{h[3],h[4]-h[3],4},{h[4],h[5]-h[4],6},{h[5],h[1]-h[5],5}},why)){
            nxLog("APB publish "+why);return false;
        }
        server.master=fopen((base+"/master.bin.e").c_str(),"rb");
        if(!server.master)return false;
        server.opaque=&slots;
        server.commit=[](void* state,const void* data,size_t n)->int{
            return static_cast<ApbSave*>(state)->write(data,n);
        };
        auto& a=server.vm;
        a.random=[](void* p,size_t n){randomGet(p,n);};
        a.log=[](const char* p,size_t n){if(n>5)nxLog("APB "+std::string(p,std::min<size_t>(n,1400)));};
        if(!apb_init(&a,(uintptr_t)image.run+h[2]))return false;
        auto mapped=std::chrono::steady_clock::now();
        nxLog("APB mapped image="+std::to_string(h[1])+" ms="+std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(mapped-started).count()));
        int r=apb_run(&a);
        if(r==1000)r=apb_open(&server,id,initial.data(),initial.size(),slots.gen!=0);
        if(!r){
            File pack(fopen((base+"/language.json").c_str(),"rb"),fclose);
            if(pack && !fseek(pack.get(),0,SEEK_END)){
                long size=ftell(pack.get());
                if(size>0 && size<=4*1024*1024 && !fseek(pack.get(),0,SEEK_SET)){
                    Bytes data(size);
                    if(fread(data.data(),1,size,pack.get())==size){
                        int rc=apb_request(&server,"@language",data.data(),size);
                        nxLog("APB language rc="+std::to_string(rc));
                        if(rc<0)r=rc;
                    }
                }
            }
        }
        nxLog("APB timer poll="+std::to_string(a.poll_open)+" wake="+std::to_string(a.wake_open)+" registered="+std::to_string(a.watching));
        nxLog("APB boot rc="+std::to_string(r)+" gen="+std::to_string(slots.gen)+
          " memory="+std::to_string(a.allocated)+" gate="+std::to_string(a.x[8])+" runtime_ms="+std::to_string(
            std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-mapped).count()));
        return ready=r==0;
    }
    int call(const std::string& path,const Bytes& input,Bytes& out,std::string& trailer){
        if(path.find('\0')!=path.npos||input.size()<5)return 3;
        uint64_t prev=slots.gen;
        int rc=apb_request(&server,path.c_str(),input.data()+5,input.size()-5);
        auto& a=server.vm;
        if(rc<0){
            nxLog("APB stopped at gate="+std::to_string(a.x[8])+" memory="+std::to_string(a.allocated));
            blocked=true;stop();return 13;
        }
        if(prev!=slots.gen)nxLog("APB saved gen="+std::to_string(slots.gen)+" memory="+std::to_string(a.allocated));
        if(rc && a.x[5] && a.x[4]==a.x[5] && a.x[5]<=23){
            trailer.assign((const char*)a.x[3],a.x[5]);
        }else if(!rc && a.x[4]){
            auto p=(uint8_t*)a.x[3];
            trailer.assign((const char*)p,a.x[5]);out.assign(p+a.x[5],p+a.x[4]);
        }
        return rc;
    }
} embedded;
