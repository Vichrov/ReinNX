// Compile through the C bridge, with a deterministic 30 Hz clock. Only the
// Unity side is mocked. Search results deliberately include zero-length arrays.
#include <time.h>
#include <stddef.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned long long tick=10000;
static int stamp(clockid_t clock, struct timespec *v){
    v->tv_sec=tick/1000;v->tv_nsec=(tick%1000)*1000000;return 0;
}
#define clock_gettime stamp
#include "../native/pad/controller_actions.c"
#undef clock_gettime

typedef struct {uintptr_t size;void *obj[8];} Array;
static int enabled_ui=1,scene=1,block,running,start,stop,rayfail;
static int stub,dead,shown,auto_button,menu,battle;
static float dummy[4]={1,1,1,1};
static Array empty,button={1,{&auto_button}},footer={1,{&menu}},presenter={1,{&battle}};
static int child,skip_array;
static Array scene_array,views[40];
static unsigned written_views,barriers;
static void *type_of(void *o){
    if(o==&child)return "DerivedButton";
    if(o==&battle)return "BattleSystemMenuPresenter";
    if(o==&menu)return "FooterAction";
    if(o==&auto_button)return "AutoRunButtonAction";
    return o;
}
static _Bool subtype(void *k,void *base,_Bool interfaces){
    return !strcmp(base,"MonoBehaviour")||(!strcmp(base,"AutoRunButtonAction")&&!strcmp(k,"DerivedButton"));
}
static void *allocate(void *k,uintptr_t n){
    if(skip_array)return NULL;
    assert(!strcmp(k,"Object")&&n<=8&&written_views<40);
    views[written_views].size=n;
    return &views[written_views++];
}
static void setref(void *a,void **p,void *o){
    assert(p>=(void**)&((Array*)a)->obj[0]&&p<(void**)&((Array*)a)->obj[8]);
    ++barriers;*p=o;
}
static void *fake[2],*refs[40];
static unsigned retained,queries,methods,fields;
static void *domain(void){return &stub;}
static void **assemblies(void *d,size_t *n){*n=1;return fake;}
static void *same(void *p){return p;}
static void *klass_lookup(void *a,const char *ns,const char *n){return (void *)n;}
static Method *method(void *k,const char *n,int count){
    ++methods;return !strcmp(n,"missing")?NULL:(Method *)n;
}
static void *attr(void *k,const char *n){++fields;return (void*)n;}
static void read_field(void *o,void *field,void *v){
    if(!strcmp(field,"m_CachedPtr"))*(void**)v=dead?NULL:o;
    else if(!strcmp(field,"_blockState"))*(int*)v=block;
    else if(!strcmp(field,"_autoRunButton"))*(void**)v=&auto_button;
    else if(!strcmp(field,"_isIn"))*(unsigned char*)v=1;
}
static uintptr_t size(void *a){return ((Array*)a)->size;}
static uint32_t header(void){return offsetof(Array,obj);}
static uint32_t keep_array(void *p,_Bool pin){
    assert(!pin);
    for(unsigned i=1;i<40;i++)if(!refs[i]){refs[i]=p;retained++;return i;}
    assert(0);return 0;
}
static void *target(uint32_t h){assert(h<40);return refs[h];}
static void release(uint32_t h){assert(h && h<40 && refs[h]);refs[h]=NULL;--retained;}
static void *dispatch(Method *m,void *obj,void **args,void **exception){
    const char *name=(const char*)m;
    if(!strcmp(name,"get_current")||!strcmp(name,"get_SceneStatus"))return &stub;
    if(!strcmp(name,"get_CurrentSceneType"))return &scene;
    if(!strcmp(name,"get_isActiveAndEnabled"))return &enabled_ui;
    if(!strcmp(name,"IsAutoPlaying"))return &running;
    if(!strcmp(name,"EnableAutoActorPlayer")){running=1;start++;}
    if(!strcmp(name,"DisableAutoActorPlayer")){running=0;stop++;}
    if(!strcmp(name,"get_transform")||!strcmp(name,"GetComponentInParent"))return &stub;
    if(!strcmp(name,"get_rect")||!strcmp(name,"TransformPoint")||!strcmp(name,"WorldToScreenPoint"))return dummy;
    if(!strcmp(name,"get_Count"))return &empty.size;
    if(!strcmp(name,"RaycastAll")&&rayfail)*exception=&stub;
    if(!strcmp(name,"FindObjectsOfType")){
        const char *kind=args[0];
        ++queries;
        if(!strcmp(kind,"MonoBehaviour"))return &scene_array;
        if(!strcmp(kind,"AutoRunButtonAction"))return &button;
        if(shown==PAD_SCREEN_BATTLE && !strcmp(kind,"BattleSystemMenuPresenter"))return &presenter;
        if(shown==PAD_SCREEN_MENUS && !strcmp(kind,"FooterAction"))return &footer;
        return &empty;
    }
    return NULL;
}
void nxPadTrace(const char *action,int ok){}
static unsigned sample(int use){
    BunkerPadState s={0};
    bunker_pad_forget();bunker_pad_cache(use);queries=0;
    for(unsigned i=0;i<300;i++){
        tick+=33;
        void *system=bunker_pad_begin(0,&s);
        assert(system==&stub && s.screen==PAD_SCREEN_FIELD);
        bunker_pad_frame(system,0);
    }
    return queries;
}
int main(void){
    api.domain_get=domain;api.domain_get_assemblies=assemblies;
    api.assembly_get_image=same;api.class_from_name=klass_lookup;
    api.class_get_method_from_name=method;api.runtime_invoke=dispatch;
    api.object_get_class=same;api.object_unbox=same;api.class_get_type=same;
    api.type_get_object=same;api.array_length=size;api.array_object_header_size=header;
    api.class_get_field_from_name=attr;api.field_get_value=read_field;
    finds.strong=keep_array;finds.target=target;finds.release=release;finds.native_ptr="m_CachedPtr";
    prepared=1;now.direct=1;shown=PAD_SCREEN_FIELD;
    unsigned raw=sample(0),saved=sample(1);
    assert(saved*2<raw && retained && retained<=16);
    BunkerPadState s={0};shown=PAD_SCREEN_MENUS;
    assert(bunker_pad_begin(1,&s) && s.screen==PAD_SCREEN_MENUS);
    // Destruction invalidates a hit even before the expiry time.
    observing=1;const char *ns="Dark.View.HeadUpDisplay.Footer";
    unsigned before=queries;assert(instances(ns,"FooterAction")==&footer && before==queries);
    shown=PAD_SCREEN_FIELD;dead=1;
    assert(instances(ns,"FooterAction")==&empty && queries==before+1);
    dead=0;shown=PAD_SCREEN_MENUS;tick+=1001;
    assert(instances(ns,"FooterAction")==&footer && queries==before+2);
    observing=0;shown=PAD_SCREEN_FIELD;assert(instances(ns,"FooterAction")==&empty && queries==before+3);
    shown=PAD_SCREEN_BATTLE;assert(bunker_pad_begin(1,&s) && s.screen==PAD_SCREEN_BATTLE);
    bunker_pad_frame(NULL,1);assert(!retained && !now.scanned_at);
    // A real press used to do six independent scene walks even before
    // the action. Compare the exact observations, with an empty result,
    // a derived type, and an object appearing on the following poll.
    shown=PAD_SCREEN_FIELD;before=queries;
    assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_FIELD);
    unsigned old_queries=queries-before;
    bunker_pad_frame(NULL,1);assert(!retained && old_queries>1);
    api.object_get_class=type_of;
    snap.base="MonoBehaviour";snap.array_new=allocate;snap.write=setref;snap.subclass=subtype;
    scene_array=(Array){2,{&child,&auto_button}};
    bunker_pad_perf(0);bunker_pad_batch_ui();assert(!snap.enabled);
    bunker_pad_perf(1);bunker_pad_batch_ui();assert(snap.enabled);
    before=queries;
    Array *ui=bunker_pad_press_objects("Dark.View.HeadUpDisplay.Menu","AutoRunButtonAction");
    assert(ui && ui->size==2 && ui->obj[0]==&child && ui->obj[1]==&auto_button);
    ui=bunker_pad_press_objects(ns,"FooterAction");assert(ui && !ui->size);
    assert(queries==before+1);
    bunker_pad_end_poll();assert(!retained);
    written_views=barriers=0;
    before=queries;assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_FIELD);
    Array *r=instances("Dark.View.HeadUpDisplay.Menu","AutoRunButtonAction");
    assert(r && r->size==2 && r->obj[0]==&child && r->obj[1]==&auto_button);
    assert(bunker_pad_press_objects("Dark.View.HeadUpDisplay.Menu","AutoRunButtonAction")==r);
    assert(barriers==2 && queries==before+1);
    bunker_pad_end_poll();bunker_pad_frame(NULL,1);assert(!retained);
    scene_array=(Array){1,{&battle}};
    assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_BATTLE);
    assert(queries==before+2);bunker_pad_frame(NULL,1);assert(!retained);
    scene_array=(Array){1,{&menu}};
    assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_MENUS);
    bunker_pad_end_poll();bunker_pad_end_poll();bunker_pad_frame(NULL,1);assert(!retained);
    // A movement restart after idle has no button edge. Only the full
    // observation should use the snapshot. Verify both modes and cleanup.
    for(int mode=0;mode<2;mode++){
        bunker_pad_perf(mode);
        shown=PAD_SCREEN_FIELD;scene_array.size=0;
        written_views=0;tick+=600;before=queries;
        assert(bunker_pad_begin(0,&s) && s.screen==PAD_SCREEN_FIELD);
        assert(queries-before==(mode?1:old_queries));
        bunker_pad_end_poll();
        tick+=90;
        assert(bunker_pad_begin(0,&s) && !snap.attempted);
        bunker_pad_frame(NULL,1);assert(!retained);
    }
    puts("PASS idle movement restart and normal phased poll");
    written_views=0;
    skip_array=1;shown=PAD_SCREEN_FIELD;
    assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_FIELD);
    bunker_pad_frame(NULL,1);assert(!retained);skip_array=0;
    scene_array.size=SNAP_OBJECTS+1;
    assert(bunker_pad_begin(1,&s)&&s.screen==PAD_SCREEN_FIELD && snap.oversize);
    bunker_pad_frame(NULL,1);assert(!retained && !snap.oversize);
    snap.base=NULL;api.object_get_class=same;
    printf("PASS button edge field look: typed searches=%u batched=1, subclass order, barriers, new screens, bounds, release\n",old_queries);
    // The fallback needs valid native handles. No unresolved API is invoked.
    finds.strong=NULL;observing=1;before=queries;
    instances(ns,"FooterAction");instances(ns,"FooterAction");assert(queries==before+2 && !retained);
    observing=0;now.screen=PAD_SCREEN_FIELD;
    Touch tap={&stub,&stub,&stub};
    assert(field_auto_run(&tap) && start==1 && running);
    block=1;assert(!field_auto_run(&tap));block=0;
    scene=4;assert(!field_auto_run(&tap));scene=1;
    rayfail=1;assert(!field_auto_run(&tap));rayfail=0;
    assert(field_auto_run(&tap) && stop==1 && !running);
    unsigned x=methods;
    assert(!find_method(&stub,"missing",0) && !find_method(&stub,"missing",0) && methods==x+2);
    char mutable_name[]="alpha";
    find_method(&stub,mutable_name,0);find_method(&stub,"alpha",0);assert(methods==x+3);
    mutable_name[0]='A';find_method(&stub,mutable_name,0);assert(methods==x+4);
    find_method(&stub,mutable_name,1);assert(methods==x+5);
    x=fields;find_field(&stub,"test");find_field(&stub,"test");assert(fields==x+1);
    printf("PASS pad observations 300 frames: scans off=%u on=%u. Fresh actions, destroyed objects, expiry, release, auto-run, metadata.\n",raw,saved);
}
