#pragma once
// Only enabled by gpu-time.flag. No active query target and no waits.
// Measures elapsed GPU clock between submitted commands, including bubbles.
// One context owns the pair throughout its lifetime. Never recycle across EGL.
namespace nxgpu {
struct Span {
    static constexpr GLenum timestamp=0x8e28,disjoint=0x8fbb,bits=0x8864;
    void (*counter)(GLuint,GLenum)=nullptr;
    void (*result)(GLuint,GLenum,GLuint64*)=nullptr;
    void (*get)(GLuint,GLenum,GLuint*)=nullptr;
    EGLContext owner=EGL_NO_CONTEXT;
    GLuint q[2]{};
    unsigned frame=0,last=0;
    bool off=false,armed=false,started=false,pending=false;
    void disable(const char* why){
        off=true;armed=started=false;compatLogFmt("GPU5 unavailable=%s",why);
    }
    void init(){
        owner=eglGetCurrentContext();
        if(owner==EGL_NO_CONTEXT)return disable("context");
        GLint n=0;glGetIntegerv(GL_NUM_EXTENSIONS,&n);
        bool has=false;
        for(int i=0;i<n;++i){
            auto e=(const char*)glGetStringi(GL_EXTENSIONS,i);
            if(e && !strcmp(e,"GL_EXT_disjoint_timer_query")){has=true;break;}
        }
        if(!has)return disable("extension");
        counter=(decltype(counter))eglGetProcAddress("glQueryCounterEXT");
        result=(decltype(result))eglGetProcAddress("glGetQueryObjectui64vEXT");
        get=(decltype(get))eglGetProcAddress("glGetQueryObjectuivEXT");
        auto info=(void(*)(GLenum,GLenum,GLint*))eglGetProcAddress("glGetQueryivEXT");
        if(!counter || !result || !get || !info)return disable("entry");
        GLint width=0;info(timestamp,bits,&width);
        if(width<32)return disable("width");
        glGenQueries(2,q);
        if(!q[0] || !q[1])return disable("ids");
        compatLogFmt("GPU5 timestamps bits=%d period=30",width);
    }
    void draw(){
        if(!armed)return;
        armed=false;
        if(owner!=eglGetCurrentContext())return disable("draw_context");
        GLint previous=0;glGetIntegerv(disjoint,&previous);
        counter(q[0],timestamp);started=true;
    }
    void present(){
        if(off)return;
        if(!frame)init();
        if(off)return;
        if(owner!=eglGetCurrentContext())return disable("swap_context");
        ++frame;
        if(started){
            counter(q[1],timestamp);last=frame;pending=true;started=false;
        }else if(pending && frame-last>=5){
            GLuint a=0,b=0;
            get(q[1],GL_QUERY_RESULT_AVAILABLE,&b);
            if(b)get(q[0],GL_QUERY_RESULT_AVAILABLE,&a);
            if(a && b){
                GLuint64 from=0,to=0;
                result(q[0],GL_QUERY_RESULT,&from);result(q[1],GL_QUERY_RESULT,&to);
                GLint changed=0;glGetIntegerv(disjoint,&changed);
                if(!changed && to>=from)
                    compatLogFmt("GPU5 frame=%u span_us=%llu",last,(unsigned long long)((to-from)/1000));
                else compatLogFmt("GPU5 frame=%u discarded=1",last);
                pending=false;
            }else if(frame-last>120)return disable("timeout");
        }
        armed=!pending && (frame%30==29);
    }
};
static thread_local Span span;
}
