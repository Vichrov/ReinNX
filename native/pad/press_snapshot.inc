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
static unsigned lookup_ms;
static int perf_on=1;
void bunker_pad_perf(int on){perf_on=on;}
unsigned bunker_pad_lookup_ms(void){return lookup_ms;}

// One type table per poll. The common scene contains many instances of
// the same MonoBehaviour class. Classify each distinct class once per
// requested view. Preserve Unity's original order and all subclass tests.
enum { TYPE_SLOTS=4096, TYPE_PROBES=16, SPILL=TYPE_SLOTS };
static struct {
    void *klass[TYPE_SLOTS];
    unsigned short key[SNAP_OBJECTS];
    unsigned short tag[TYPE_SLOTS];
    unsigned char result[TYPE_SLOTS];
} projection;
static void project_begin(void){
    memset(projection.klass,0,sizeof projection.klass);
    memset(projection.tag,0,sizeof projection.tag);
}
static unsigned short project_index(void *k){
    uintptr_t h=(uintptr_t)k>>4;
    unsigned b=(unsigned)(h^(h>>11)^(h>>23));
    for(unsigned n=0;n<TYPE_PROBES;n++){
        unsigned i=(b+n)&(TYPE_SLOTS-1);
        if(!projection.klass[i])projection.klass[i]=k;
        if(projection.klass[i]==k)return (unsigned short)i;
    }
    return SPILL; // Too many collisions. Ask the actual class directly.
}
static unsigned short view_id;
static int accepts_type(unsigned i,void *k,void *wanted){
    if(k==wanted)return 1;
    unsigned slot=projection.key[i];
    if(slot==SPILL)return snap.subclass(k,wanted,0);
    if(projection.tag[slot]!=view_id){
        projection.result[slot]=(unsigned char)snap.subclass(k,wanted,0);
        projection.tag[slot]=view_id;
    }
    return projection.result[slot];
}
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
void bunker_pad_batch_ui(void){
    // A gather, even without a button edge, always needs several types.
    // Avoid re-running a failed, oversized or explicitly disabled batch.
    if(perf_on && !snap.enabled && !snap.attempted)snapshot_begin(1);
}
void bunker_pad_snapshot_counts(unsigned *walks,unsigned *views,unsigned *largest,unsigned *reject){
    *walks=batch_scans;*views=batch_views;*largest=batch_largest;*reject=batch_reject;
}
static int snapshot_start(void){
    snap.attempted=1;
    void *array=NULL,*type=as_type(snap.base);
    if(!type)return 0;
    ++searches;++batch_scans;
    const uint64_t before=milliseconds();
    int ok=invoke(klass("UnityEngine","Object"),NULL,"FindObjectsOfType",1,(void *[]){type},&array);
    lookup_ms+=(unsigned)(milliseconds()-before);
    if(!ok||!array)return 0;
    uintptr_t n=api.array_length(array);
    if(n>batch_largest)batch_largest=(unsigned)n;
    if(n>SNAP_OBJECTS){snap.oversize=1;return 0;}
    snap.root=finds.strong(array,0);
    if(!snap.root)return 0;
    snap.count=(unsigned)n;
    if(perf_on){project_begin();view_id=0;}
    for(unsigned i=0;i<n;++i){
        void *object=item(array,i);
        snap.classes[i]=object?api.object_get_class(object):NULL;
        if(perf_on && snap.classes[i])projection.key[i]=project_index(snap.classes[i]);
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
    if(perf_on && !++view_id){memset(projection.tag,0,sizeof projection.tag);++view_id;}
    for(unsigned i=0;i<snap.count;++i){
        void *c=snap.classes[i];if(!c)continue;
        if(perf_on){
            if(!accepts_type(i,c,wanted))continue;
        }else{
            struct Match *slot=&recent[((uintptr_t)c>>6)&127];
            if(slot->type!=c){
                slot->type=c;slot->ok=c==wanted||snap.subclass(c,wanted,0);
            }
            if(!slot->ok)continue;
        }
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
