// FindObjectsOfType performs a global, sorted scene walk. On one button
// edge, query the common MonoBehaviour base once and project its ordered
// result by runtime class. This is only a single poll's snapshot: no
// negative result, object address or hierarchy survives into the next poll.
// Fallback uses the original typed query for any unsupported case.
enum { SNAP_OBJECTS=24576, SNAP_HITS=2048, SNAP_VIEWS=40 };
static struct {
    void *(*array_new)(void *,uintptr_t);
    void (*write)(void *,void **,void *);
    _Bool (*subclass)(void *,void *,_Bool);
    void *base;
    uint32_t root;
    unsigned count,used;
    int enabled,attempted,oversize;
    void *classes[SNAP_OBJECTS];
    unsigned short hit[SNAP_HITS];
    struct {void *type;uint32_t handle;} views[SNAP_VIEWS];
} snap;
static unsigned batch_scans,batch_views,batch_largest,batch_reject;
static void snapshot_end(void){
    while(snap.used)finds.release(snap.views[--snap.used].handle);
    if(snap.root)finds.release(snap.root);
    snap.root=0;snap.count=0;snap.enabled=snap.attempted=0;
}
static void snapshot_begin(int pressed){
    snapshot_end();
    snap.enabled=pressed && !cache_off && !snap.oversize && snap.base &&
        snap.array_new && snap.subclass && snap.write && finds.strong && finds.target && finds.release;
}
void bunker_pad_end_poll(void){snapshot_end();}
void bunker_pad_snapshot_counts(unsigned *walks,unsigned *views,unsigned *largest,unsigned *reject){
    *walks=batch_scans;*views=batch_views;*largest=batch_largest;*reject=batch_reject;
}
static int snapshot_start(void){
    snap.attempted=1;
    void *array=NULL,*type=as_type(snap.base);
    if(!type)return 0;
    ++searches;++batch_scans;
    if(!invoke(klass("UnityEngine","Object"),NULL,"FindObjectsOfType",1,(void *[]){type},&array)||!array)return 0;
    uintptr_t n=api.array_length(array);
    if(n>batch_largest)batch_largest=(unsigned)n;
    if(n>SNAP_OBJECTS){snap.oversize=1;return 0;}
    snap.root=finds.strong(array,0);
    if(!snap.root)return 0;
    snap.count=(unsigned)n;
    for(unsigned i=0;i<n;++i){
        void *object=item(array,i);
        snap.classes[i]=object?api.object_get_class(object):NULL;
    }
    return 1;
}
static void *snapshot_view(void *wanted){
    if(!snap.enabled||!wanted || !snap.subclass(wanted,snap.base,0))return NULL;
    if(!snap.attempted&&!snapshot_start()){++batch_reject;snap.enabled=0;return NULL;}
    if(!snap.root)return NULL;
    for(unsigned i=0;i<snap.used;++i)if(snap.views[i].type==wanted){
        void *p=finds.target(snap.views[i].handle);
        if(p)++reuses;
        return p;
    }
    if(snap.used>=SNAP_VIEWS)return NULL;
    // Memoize the class test, including negative answers, for this filter.
    struct Match { void *type; int ok; } recent[128]={{0}};
    unsigned matches=0;
    for(unsigned i=0;i<snap.count;++i){
        void *c=snap.classes[i];if(!c)continue;
        struct Match *slot=&recent[((uintptr_t)c>>6)&127];
        if(slot->type!=c){
            slot->type=c;slot->ok=c==wanted||snap.subclass(c,wanted,0);
        }
        if(!slot->ok)continue;
        if(matches>=SNAP_HITS)return NULL;
        snap.hit[matches++]=(unsigned short)i;
    }
    // Real managed arrays are also consumed by desktop-focus and can be
    // retained by it after this poll. Populate through the IL2CPP barrier.
    void *objectClass=klass("UnityEngine","Object");
    if(!objectClass)return NULL;
    void *array=snap.array_new(objectClass,matches);
    if(!array)return NULL;
    uint32_t h=finds.strong(array,0);
    if(!h)return NULL;
    void *source=finds.target(snap.root);
    if(!source){finds.release(h);return NULL;}
    void **data=(void**)((uint8_t*)array+api.array_object_header_size());
    for(unsigned j=0;j<matches;++j)snap.write(array,&data[j],item(source,snap.hit[j]));
    snap.views[snap.used].type=wanted;
    snap.views[snap.used++].handle=h;
    ++batch_views;
    return array;
}
void *bunker_pad_press_objects(const char *ns,const char *name){
    return snap.enabled?snapshot_view(klass(ns,name)):NULL;
}
