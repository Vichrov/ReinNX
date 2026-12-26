// Linux integration test. g++ -std=c++17 -Inative tests/test_program_cache_egl.cpp -lGLESv2 -lEGL -lcrypto -lz
// EGL_PLATFORM=surfaceless LIBGL_ALWAYS_SOFTWARE=1 ./a.out
#define OPENSSL_SUPPRESS_DEPRECATED
#define EGL_NO_X11
#include <GLES3/gl32.h>
#include <EGL/egl.h>
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#include <sys/stat.h>
#include <openssl/sha.h>
using Sha256Context=SHA256_CTX;
static void sha256ContextCreate(Sha256Context* ctx){assert(SHA256_Init(ctx));}
static void sha256ContextUpdate(Sha256Context* ctx,const void* p,size_t n){assert(SHA256_Update(ctx,p,n));}
static void sha256ContextGetHash(Sha256Context* ctx,unsigned char* out){assert(SHA256_Final(out,ctx));}
static void* threadGetSelf(){static thread_local int tid;return &tid;}
#define compatLogFmt(...) do {std::printf(__VA_ARGS__);std::puts("");}while(0)
#include "nx_program_gl.hpp"

static void probe(unsigned index,const char* fragment){
    GLuint vs=glCreateShader(GL_VERTEX_SHADER),fs=glCreateShader(GL_FRAGMENT_SHADER);
    const char* vertex="#version 300 es\nin vec4 pos;void main(){gl_Position=pos;}";
    glShaderSource(vs,1,&vertex,nullptr);glCompileShader(vs);
    glShaderSource(fs,1,&fragment,nullptr);glCompileShader(fs);
    GLuint p=nxprogram::create();
    glAttachShader(p,vs);glAttachShader(p,fs);
    nxprogram::binding(p,index,"pos");
    nxprogram::link(p);
    GLint ok=0;glGetProgramiv(p,GL_LINK_STATUS,&ok);
    assert(ok==GL_TRUE && glGetAttribLocation(p,"pos")==GLint(index));
    glUseProgram(p);glUseProgram(0);
    glDeleteProgram(p);glDeleteShader(vs);glDeleteShader(fs);
    assert(glGetError()==GL_NO_ERROR);
}

int main(){
    char path[]="/tmp/nx-gles-XXXXXX";
    assert(mkdtemp(path)&&!chdir(path)&&!mkdir("sdmc:",0700)&&!mkdir("sdmc:/rein-nx",0700));
    EGLDisplay d=eglGetDisplay(EGL_DEFAULT_DISPLAY);
    assert(d!=EGL_NO_DISPLAY&&eglInitialize(d,nullptr,nullptr));
    const EGLint attr[]={EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT,EGL_NONE};
    EGLConfig cfg{};EGLint count=0;
    assert(eglChooseConfig(d,attr,&cfg,1,&count)&&count==1);
    const EGLint version[]={EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    auto ctx=eglCreateContext(d,cfg,EGL_NO_CONTEXT,version);
    assert(ctx!=EGL_NO_CONTEXT&&eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,ctx));
    auto white="#version 300 es\nprecision highp float;out vec4 c;void main(){c=vec4(1.0);}";
    auto black="#version 300 es\nprecision highp float;out vec4 c;void main(){c=vec4(0.0);}";
    probe(0,white);probe(0,white);probe(1,white);probe(1,black);
    using namespace nxprogram;
    assert(hits==1&&misses==3&&writes==3);
    store.close();
    assert(store.open("sdmc:/rein-nx/gles-v1.idx","sdmc:/rein-nx/gles-v1.bin"));
    probe(1,black);probe(1,white);
    summary();assert(hits==3&&misses==3&&rejects==0);
    store.close();
    assert(eglMakeCurrent(d,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT));
    assert(eglDestroyContext(d,ctx)&&eglTerminate(d));
    assert(!remove("sdmc:/rein-nx/gles-v1.idx")&&!remove("sdmc:/rein-nx/gles-v1.bin"));
    assert(!rmdir("sdmc:/rein-nx")&&!rmdir("sdmc:")&&!chdir("/")&&!rmdir(path));
}
