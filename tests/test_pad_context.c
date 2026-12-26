// Feed a tiny EventSystem into the real Bunker dispatch path. No queued button
// may run before connection, after cancellation or on a previous screen.
#include <assert.h>
#include <stdio.h>
#include "../native/pad/controller_actions.c"

static int shown=PAD_SCREEN_BATTLE, backs;
static void *object, *single[1];
static int yes=1;
static void *domain(void){return &object;}
static void **assemblies(void *d, size_t *n){*n=1;return single;}
static void *same(void *obj){return obj;}
static void *lookup(void *img,const char *ns,const char *name){return (void *)name;}
static Method *method(void *k,const char *name,int n){return (Method*)name;}
static void *get_field(void *k,const char *name){return !strcmp(name,"_isIn")?(void *)name:NULL;}
static void field_value(void *o,void *f,void *v){*(unsigned char*)v=1;}
static uintptr_t size(void *a){assert(a==single);return 1;}
static uint32_t header(void){return 0;}
static void *dispatch(Method *m,void *instance,void **args,void **error){
    const char *name=(const char*)m;
    if(!strcmp(name,"get_current"))return &object;
    if(!strcmp(name,"get_isActiveAndEnabled"))return &yes;
    if(!strcmp(name,"OnBackKeyClicked"))++backs;
    if(!strcmp(name,"FindObjectsOfType")){
        const char *kind=args[0];
        if((shown==PAD_SCREEN_BATTLE && !strcmp(kind,"BattleSystemMenuPresenter")) ||
           (shown==PAD_SCREEN_MENUS && !strcmp(kind,"FooterAction")) ||
           !strcmp(kind,"OutGameAndroidBackKey")){
            single[0]=(void*)kind;
            return single;
        }
    }
    return NULL;
}
void nxPadTrace(const char *action,int ok){}
int main(void){
    api.domain_get=domain;api.domain_get_assemblies=assemblies;
    api.assembly_get_image=same;api.class_from_name=lookup;
    api.class_get_method_from_name=method;api.runtime_invoke=dispatch;
    api.object_get_class=same;api.object_unbox=same;api.class_get_type=same;
    api.type_get_object=same;api.array_length=size;api.array_object_header_size=header;
    api.class_get_field_from_name=get_field;api.field_get_value=field_value;
    prepared=1;
    BunkerPadState s={0};
    bunker_pad_request(PAD_BTN_B);
    void *sys=bunker_pad_begin(1,&s);
    assert(sys && s.screen==PAD_SCREEN_BATTLE);
    bunker_pad_frame(sys,0);assert(backs==0);
    shown=PAD_SCREEN_MENUS;
    assert(bunker_pad_begin(1,&s)==sys && s.screen==PAD_SCREEN_MENUS);
    bunker_pad_request(PAD_BTN_B);bunker_pad_frame(sys,0);
    assert(backs==1);
    bunker_pad_request(PAD_BTN_B);bunker_pad_request(BUNKER_PAD_CLEAR);
    bunker_pad_frame(NULL,1);bunker_pad_frame(sys,0);assert(backs==1);
    shown=PAD_SCREEN_FIELD;
    assert(bunker_pad_begin(1,&s)==sys && s.screen==PAD_SCREEN_FIELD);
    puts("PASS Bunker dispatch: first-frame battle, menu, back, cancellation, field");
}
