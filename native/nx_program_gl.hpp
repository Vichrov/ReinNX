#pragma once
#include "nx_program_cache.hpp"
#include <atomic>
namespace nxprogram {
// Program identities are valid only on the context that first created them.
// Bypass caching rather than guess across shared contexts or foreign threads.
struct Program {GLuint id;Key bindings;};
static Program active[1024]{};
static std::atomic<uintptr_t> owner{0};
static std::atomic<bool> disabled{false};
static Store store;
static EGLContext context=EGL_NO_CONTEXT;
static Key driver;
static GLint formats[16]{},numFormats;
static Byte scratch[maxBlock];
static unsigned hits=0,misses=0,writes=0,rejects=0,skips=0;
static bool supported(GLenum fmt) {
    for(int i=0;i<numFormats;i++)if(GLenum(formats[i])==fmt)return true;
    return false;
}
static void bytes(Sha256Context& ctx,const void* p,uint32_t len){
    sha256ContextUpdate(&ctx,&len,sizeof(len));
    if(len)sha256ContextUpdate(&ctx,p,len);
}
static bool init(){
    if(!access("sdmc:/rein-nx/shader-cache.off",F_OK)){compatLogFmt("GLCACHE disabled by flag");return false;}
    context=eglGetCurrentContext();
    if(context==EGL_NO_CONTEXT){compatLogFmt("GLCACHE no EGL context");return false;}
    const auto* version=(const char*)glGetString(GL_VERSION);
    // Program binaries are core in GLES 3 and desktop OpenGL 4.1.
    // The version, formats and renderer are all part of the driver key.
    int major=0,minor=0;
    bool desktop=version && std::sscanf(version,"%d.%d",&major,&minor)==2 &&
                 (major>4 || (major==4 && minor>=1));
    if(!version || (!std::strstr(version,"OpenGL ES 3.")&&!desktop)){
        compatLogFmt("GLCACHE unsupported GL version=%s",version?version:"none");return false;
    }
    glGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS,&numFormats);
    if(numFormats<1||numFormats>16){
        compatLogFmt("GLCACHE unsupported binaryFormats=%d GL=%s",numFormats,version);return false;
    }
    glGetIntegerv(GL_PROGRAM_BINARY_FORMATS,formats);
    Sha256Context sha;
    sha256ContextCreate(&sha);
    for(GLenum k : {GL_VENDOR,GL_RENDERER,GL_VERSION,GL_SHADING_LANGUAGE_VERSION}){
        auto v=(const char*)glGetString(k);
        if(!v){compatLogFmt("GLCACHE missing driver string=%x",k);return false;}
        bytes(sha,v,std::strlen(v));
    }
    bytes(sha,formats,numFormats*sizeof(GLint));
    sha256ContextGetHash(&sha,driver.bytes);
    if(!store.open("sdmc:/rein-nx/gles-v1.idx","sdmc:/rein-nx/gles-v1.bin")){
        store.close();compatLogFmt("GLCACHE SD index or data unavailable");return false;
    }
    compatLogFmt("GLCACHE GL=%s binaryFormats=%d entries=%u",version,numFormats,store.entries());
    return true;
}
static bool enabled(){
    if(disabled.load(std::memory_order_relaxed))return false;
    uintptr_t self=reinterpret_cast<uintptr_t>(threadGetSelf()),empty=0;
    if(!self)return false;
    empty=owner.load(std::memory_order_relaxed);
    if(!empty && owner.compare_exchange_strong(empty,self)){
        if(!init()){
            disabled.store(true);
            return false;
        }
    }else if(empty!=self||context!=eglGetCurrentContext()){
        disabled.store(true);
        compatLogFmt("GLCACHE changed context/thread, falling back to GLES source links");
        return false;
    }
    return true;
}
static Program* state(GLuint p){
    if(!p||!enabled())return nullptr;
    Program& a=active[p%1024];
    return a.id==p?&a:nullptr;
}
static GLuint create(){
    GLuint p=glCreateProgram();
    if(p && enabled())active[p%1024]=Program{p,{}};
    return p;
}
static void binding(GLuint p,GLuint i,const GLchar* name){
    glBindAttribLocation(p,i,name);
    if(auto* a=state(p)){
        if(!name){a->id=0;return;}
        Sha256Context sha;sha256ContextCreate(&sha);
        bytes(sha,a->bindings.bytes,sizeof(Key));bytes(sha,&i,sizeof(i));
        bytes(sha,name,std::strlen(name));sha256ContextGetHash(&sha,a->bindings.bytes);
    }
}
static void feedback(GLuint p,GLsizei n,const GLchar*const* names,GLenum mode){
    if(auto* a=state(p))a->id=0;
    glTransformFeedbackVaryings(p,n,names,mode);
}
static void param(GLuint p,GLenum key,GLint value){
    if(auto* a=state(p))a->id=0;
    glProgramParameteri(p,key,value);
}
static bool makeKey(const Program& a,Key& key){
    GLuint ids[3]{};GLsizei count=0;
    glGetAttachedShaders(a.id,3,&count,ids);
    if(count!=2)return false;
    Sha256Context sha;sha256ContextCreate(&sha);
    bytes(sha,driver.bytes,sizeof(Key));
    bytes(sha,a.bindings.bytes,sizeof(Key));
    unsigned stages=0;
    for(int k=0;k<2;k++){
        GLint type=0,size=0,ok=0;
        glGetShaderiv(ids[k],GL_SHADER_TYPE,&type);
        glGetShaderiv(ids[k],GL_COMPILE_STATUS,&ok);
        glGetShaderiv(ids[k],GL_SHADER_SOURCE_LENGTH,&size);
        if(!ok||size<2||size>int(maxBlock))return false;
        stages|=type==GL_VERTEX_SHADER?1:type==GL_FRAGMENT_SHADER?2:0;
        GLsizei n=0;glGetShaderSource(ids[k],size,&n,(GLchar*)scratch);
        if(n!=size-1)return false;
        bytes(sha,&type,sizeof(type));bytes(sha,scratch,n);
    }
    sha256ContextGetHash(&sha,key.bytes);
    return stages==3;
}
static void link(GLuint p){
    auto* a=state(p);
    Key key{};
    if(!a){glLinkProgram(p);return;}
    if(!makeKey(*a,key)){a->id=0;++skips;glLinkProgram(p);return;}
    a->id=0; // First link only. Subsequent links may use different bindings.
    int ix=store.find(key);
    if(ix>=0){
        uint32_t size=0,fmt=0;
        if(store.read(ix,scratch,size,fmt)&&supported(fmt)){
            glProgramBinary(p,fmt,scratch,size);
            GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
            if(ok==GL_TRUE){++hits;return;}
        }
        store.reject(ix);++rejects;
    }
    ++misses;
    if(!store.room()){glLinkProgram(p);return;}
    glProgramParameteri(p,GL_PROGRAM_BINARY_RETRIEVABLE_HINT,GL_TRUE);
    glLinkProgram(p);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    if(ok!=GL_TRUE)return;
    GLint capacity=0;glGetProgramiv(p,GL_PROGRAM_BINARY_LENGTH,&capacity);
    if(capacity<=0||capacity>int(maxBlock))return;
    GLsizei used=0;GLenum fmt=0;
    glGetProgramBinary(p,capacity,&used,&fmt,scratch);
    if(used>0&&used<=capacity&&supported(fmt)&&store.add(key,scratch,used,fmt))++writes;
}
static void summary(){
    if(!disabled.load()&&owner.load()==reinterpret_cast<uintptr_t>(threadGetSelf())){
        store.flush();
        compatLogFmt("GLCACHE hits=%u misses=%u writes=%u rejected=%u bypass=%u",hits,misses,writes,rejects,skips);
    }
}
}
