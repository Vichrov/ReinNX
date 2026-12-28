static char editorClass,prefsClass;
static char billClient,billBuilder,billState,billUpdates,billResult;
static char httpClass,httpTaskClass,httpResultClass;
static constexpr char downloadSig[]="(Ljava/lang/String;Ljava/lang/String;ZLjp/qualiarts/octo/lib/IHttpCallback;)Ljp/qualiarts/octo/lib/HttpAsyncTask;";
// JNI handles are stable for the lifetime of the loaded guest. Only resolve
// implemented operations. A reflected member and a jmethodID are distinct.
static char liliumClass,attestClass,listenerBase;
static constexpr char attestSig[]="(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Lcom/nekolaboratory/Lilium/DefaultAttestCallback;)V";
static constexpr char attestObfuscated[]="(Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Lcom/nekolaboratory/Lilium/a;)V";
static char fileClass, audioClass, audioService, deviceClass, builtinOutput, focusClass;
static char objectClass, integerClass, statClass, ctorClass, methodClass, fieldClass;
static char adjustClass, configClass, adjustEventClass, packageManagerClass, assetsClass;
struct JavaClassInfo { jclass handle; const char* binary; };
static const JavaClassInfo knownClasses[]={
    {&uriClass,"android/net/Uri"},
    {&prefsClass,"android/content/SharedPreferences"},
    {&editorClass,"android/content/SharedPreferences$Editor"},
    {&billResult,"com/android/billingclient/api/BillingResult"},
    {&billUpdates,"com/android/billingclient/api/PurchasesUpdatedListener"},
    {&billState,"com/android/billingclient/api/BillingClientStateListener"},
    {&billBuilder,"com/android/billingclient/api/BillingClient$Builder"},
    {&billClient,"com/android/billingclient/api/BillingClient"},
    {&httpClass,"jp/qualiarts/octo/lib/Http"},
    {&httpTaskClass,"jp/qualiarts/octo/lib/HttpAsyncTask"},
    {&httpResultClass,"jp/qualiarts/octo/lib/HttpResult"},
    {&liliumClass,"com/nekolaboratory/Lilium/Lilium"},
    {&attestClass,"com/nekolaboratory/Lilium/DefaultAttestCallback"},
    {&listenerBase,"com/nekolaboratory/Lilium/a"},
    {&classClass,"java/lang/Class"},{&objectClass,"java/lang/Object"},
    {&javaStringClass,"java/lang/String"},{&integerClass,"java/lang/Integer"},
    {&fileClass,"java/io/File"},{&statClass,"android/os/StatFs"},
    {&audioClass,"android/media/AudioManager"},{&deviceClass,"android/media/AudioDeviceInfo"},
    {&focusClass,"android/media/AudioManager$OnAudioFocusChangeListener"},
    {&activityClass,"android/app/Activity"},{&contextClass,"android/content/Context"},
    {&unityClass,"com/unity3d/player/UnityPlayer"},{&environmentClass,"android/os/Environment"},
    {&adjustClass,"com/adjust/sdk/Adjust"},{&configClass,"com/adjust/sdk/AdjustConfig"},
    {&adjustEventClass,"com/adjust/sdk/AdjustEvent"},{&ctorClass,"java/lang/reflect/Constructor"},
    {&methodClass,"java/lang/reflect/Method"},{&fieldClass,"java/lang/reflect/Field"},
    {&packageManagerClass,"android/content/pm/PackageManager"},{&infoClass,"android/content/pm/PackageInfo"},
    {&appInfoClass,"android/content/pm/ApplicationInfo"},{&assetsClass,"android/content/res/AssetManager"},
    {&zoneClass,"java/util/TimeZone"},{&localeClass,"java/util/Locale"},{&buildClass,"android/os/Build"},{&versionClass,"android/os/Build$VERSION"}
};
static const char* binaryName(jclass owner){
    for(auto& c:knownClasses)if(owner==c.handle)return c.binary;
    return nullptr;
}
struct Member {jclass owner;const char* name;const char* sig;bool stat=false;};
static Member members[]={
    {&uriClass,"encode",nxuri::signature,true},
    {&uriClass,"decode",nxuri::signature,true},
    {&billClient,"newBuilder","(Landroid/content/Context;)Lcom/android/billingclient/api/BillingClient$Builder;",true},
    {&billBuilder,"setListener","(Lcom/android/billingclient/api/PurchasesUpdatedListener;)Lcom/android/billingclient/api/BillingClient$Builder;"},
    {&billBuilder,"enablePendingPurchases","()Lcom/android/billingclient/api/BillingClient$Builder;"},
    {&billBuilder,"build","()Lcom/android/billingclient/api/BillingClient;"},
    {&billClient,"startConnection","(Lcom/android/billingclient/api/BillingClientStateListener;)V"},
    {&billClient,"endConnection","()V"},
    {&billClient,"getConnectionState","()I"},
    {&billClient,"isReady","()Z"},
    {&billResult,"getResponseCode","()I"},
    {&billResult,"getDebugMessage","()Ljava/lang/String;"},
    {&httpClass,"downloadFile",downloadSig,true},
    {&httpTaskClass,"getResult","()Ljp/qualiarts/octo/lib/HttpResult;"},
    {&httpTaskClass,"abort","()V"},
    {&httpResultClass,"isError","()Z"},
    {&liliumClass,"<init>","()V"},
    {&liliumClass,"attest",attestSig},
    {&liliumClass,"attest",attestObfuscated},
    {&contextClass,"getFilesDir","()Ljava/io/File;"},
    {&contextClass,"getExternalFilesDir","(Ljava/lang/String;)Ljava/io/File;"},
    {&contextClass,"getExternalCacheDir","()Ljava/io/File;"},
    {&contextClass,"getCacheDir","()Ljava/io/File;"},
    {&contextClass,"getDataDir","()Ljava/io/File;"},
    {&contextClass,"getPackageName","()Ljava/lang/String;"},
    {&contextClass,"getPackageManager","()Landroid/content/pm/PackageManager;"},
    {&contextClass,"getApplicationInfo","()Landroid/content/pm/ApplicationInfo;"},
    {&contextClass,"getApplicationContext","()Landroid/content/Context;"},
    {&contextClass,"getBaseContext","()Landroid/content/Context;"},
    {&contextClass,"getSystemService","(Ljava/lang/String;)Ljava/lang/Object;"},
    {&contextClass,"getAssets","()Landroid/content/res/AssetManager;"},
    {&packageManagerClass,"getPackageInfo","(Ljava/lang/String;I)Landroid/content/pm/PackageInfo;"},
    {&fileClass,"<init>","(Ljava/lang/String;)V"},
    {&fileClass,"getAbsolutePath","()Ljava/lang/String;"},
    {&fileClass,"getCanonicalPath","()Ljava/lang/String;"},
    {&fileClass,"getPath","()Ljava/lang/String;"},
    {&objectClass,"getClass","()Ljava/lang/Class;"},
    {&classClass,"getName","()Ljava/lang/String;"},
    {&environmentClass,"getExternalStorageState","()Ljava/lang/String;",true},
    {&environmentClass,"getExternalStorageDirectory","()Ljava/io/File;",true},
    {&statClass,"<init>","(Ljava/lang/String;)V"},
    {&statClass,"getBlockSizeLong","()J"},{&statClass,"getAvailableBlocksLong","()J"},
    {&statClass,"getBlockCountLong","()J"},{&statClass,"getAvailableBytes","()J"},
    {&statClass,"getTotalBytes","()J"},{&statClass,"getAvailableBlocks","()I"},
    {&statClass,"getBlockSize","()I"},{&statClass,"getBlockCount","()I"},
    {&audioClass,"getProperty","(Ljava/lang/String;)Ljava/lang/String;"},
    {&audioClass,"getDevices","(I)[Landroid/media/AudioDeviceInfo;"},
    {&audioClass,"requestAudioFocus","(Landroid/media/AudioManager$OnAudioFocusChangeListener;II)I"},
    {&audioClass,"abandonAudioFocus","(Landroid/media/AudioManager$OnAudioFocusChangeListener;)I"},
    {&deviceClass,"getType","()I"},{&deviceClass,"getId","()I"},
    {&deviceClass,"isSink","()Z"},{&deviceClass,"isSource","()Z"},
    {&integerClass,"parseInt","(Ljava/lang/String;)I",true},
    {&zoneClass,"getDefault","()Ljava/util/TimeZone;",true},
    {&zoneClass,"getID","()Ljava/lang/String;"},
    {&localeClass,"getDefault","()Ljava/util/Locale;",true},
    {&localeClass,"getLanguage","()Ljava/lang/String;"},{&localeClass,"getCountry","()Ljava/lang/String;"},
    {&configClass,"<init>","(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;)V"},
    {&configClass,"<init>","(Landroid/content/Context;Ljava/lang/String;Ljava/lang/String;Z)V"},
    {&adjustEventClass,"<init>","(Ljava/lang/String;)V"},
    {&configClass,"setSdkPrefix","(Ljava/lang/String;)V"},
    {&configClass,"setAppSecret","(JJJJJ)V"},
    {&configClass,"setSendInBackground","(Z)V"},
    {&configClass,"setEventBufferingEnabled","(Z)V"},
    {&configClass,"setDelayStart","(D)V"},
    {&adjustEventClass,"addCallbackParameter","(Ljava/lang/String;Ljava/lang/String;)V"},
    {&adjustEventClass,"addPartnerParameter","(Ljava/lang/String;Ljava/lang/String;)V"},
    {&adjustEventClass,"setOrderId","(Ljava/lang/String;)V"},
    {&adjustEventClass,"setCallbackId","(Ljava/lang/String;)V"},
    {&adjustClass,"onCreate","(Lcom/adjust/sdk/AdjustConfig;)V",true},
    {&adjustClass,"onResume","()V",true},{&adjustClass,"onPause","()V",true},
    {&adjustClass,"trackEvent","(Lcom/adjust/sdk/AdjustEvent;)V",true}
};
static bool inherited(jclass c,jclass base){
    return c==base || (base==&contextClass && c==&activityClass) ||
           (base==&objectClass && binaryName(c));
}
// Unity uses Object in descriptors for null arguments and calls returning
// AndroidJavaObject. Compare one complete descriptor at a time, never by arity.
static bool typePart(const char*& p,std::string_view& out){
    const char* a=p;
    while(*p=='[')++p;
    if(*p=='L'){
        auto end=strchr(p,';');if(!end || end==p+1)return false;
        p=end+1;
    }else if(*p && strchr("BCDFIJSZV",*p))++p;
    else return false;
    out={a,size_t(p-a)};return true;
}
static bool compatible(const char* actual,const char* request){
    if(!request || *request!='(' || *actual!='(')return false;
    ++request;++actual;
    bool result=false;
    for(;;){
        if(!result && (*actual==')' || *request==')')){
            if(*actual!=*request)return false;
            result=true;++actual;++request;
        }
        std::string_view a,b;
        if(!typePart(actual,a) || !typePart(request,b))return false;
        if(a!=b && !(b=="Ljava/lang/Object;" && (a.front()=='L'||a.front()=='[')) &&
           !(a=="Landroid/content/Context;" && b=="Landroid/app/Activity;" && !result))return false;
        if(result)return !*actual && !*request;
    }
}
static Member* asMember(jobject o){
    auto p=(uintptr_t)o,lo=(uintptr_t)members;
    return p>=lo && p-lo<sizeof members && (p-lo)%sizeof(Member)==0 ? (Member*)o:nullptr;
}
static jobject reflectMember(jclass owner,const char* name,const char* sig,bool stat){
    if(!owner || !name || !sig)return nullptr;
    // Unity reflection sometimes sends Class.getName() in descriptors.
    std::string descriptor(sig);
    for(char& c:descriptor)if(c=='.')c='/';
    if(!stat && inherited(owner,&contextClass) && !strcmp(name,"getExternalFilesDir") &&
       (descriptor=="()Ljava/lang/Object;" || descriptor=="()Ljava/io/File;"))
        descriptor="(Ljava/lang/String;)Ljava/io/File;"; // omitted null type
    Member* found=nullptr;
    for(auto& m:members)if(m.stat==stat && inherited(owner,m.owner) && !strcmp(m.name,name) &&
            (owner==m.owner || strcmp(name,"<init>")) && compatible(m.sig,descriptor.c_str())){
        found=&m;break;
    }
    const char* cls=binaryName(owner);
    if(logOnce(cls?cls:"unknown",name,sig))
        compatLogFmt("REFLECT %s.%s%s static=%d -> %s",cls?cls:"?",name,sig,int(stat),found?found->sig:"unavailable");
    return found;
}
static jmethodID fromReflectedMethod(JNIEnv*,jobject o){
    auto m=asMember(o);
    return m?lookupOrCreateMethod(m->name,m->sig,m->owner,m->stat):nullptr;
}
static jobject toReflectedMethod(JNIEnv*,jclass owner,jmethodID id,jboolean stat){
    auto v=(uintptr_t)id,base=(uintptr_t)g_method_pool;
    if(v<base || v-base>=sizeof g_method_pool || (v-base)%sizeof(MethodEntry))return nullptr;
    auto e=(MethodEntry*)id;
    if(e->owner && (!inherited(owner,e->owner) || e->stat!=bool(stat)))return nullptr;
    return reflectMember(owner,e->name,e->sig,stat);
}
static jclass objectType(jobject);

static Member fields[]={
    {&unityClass,"currentActivity","Landroid/app/Activity;",true},
    {&httpResultClass,"contentLength","I"},
    {&httpResultClass,"writtenLength","I"},
    {&httpResultClass,"statusCode","I"},
    {&httpResultClass,"isComplete","Z"},
    {&httpResultClass,"isIoError","Z"},
    {&httpResultClass,"md5","Ljava/lang/String;"},
    {&httpResultClass,"errorMessage","Ljava/lang/String;"},
    {&httpResultClass,"errorCode","Ljava/lang/String;"},
    {&contextClass,"AUDIO_SERVICE","Ljava/lang/String;",true},
    {&contextClass,"WINDOW_SERVICE","Ljava/lang/String;",true},
    {&contextClass,"DISPLAY_SERVICE","Ljava/lang/String;",true},
    {&environmentClass,"MEDIA_MOUNTED","Ljava/lang/String;",true},
    {&versionClass,"SDK_INT","I",true},
    {&buildClass,"MODEL","Ljava/lang/String;",true},
    {&buildClass,"MANUFACTURER","Ljava/lang/String;",true},
    {&audioClass,"PROPERTY_OUTPUT_SAMPLE_RATE","Ljava/lang/String;",true},
    {&audioClass,"PROPERTY_OUTPUT_FRAMES_PER_BUFFER","Ljava/lang/String;",true},
    {&audioClass,"AUDIOFOCUS_GAIN","I",true},
    {&audioClass,"AUDIOFOCUS_REQUEST_GRANTED","I",true},
    {&audioClass,"STREAM_MUSIC","I",true},
    {&infoClass,"versionName","Ljava/lang/String;"},
    {&appInfoClass,"dataDir","Ljava/lang/String;"},
    {&appInfoClass,"nativeLibraryDir","Ljava/lang/String;"},
    {&appInfoClass,"sourceDir","Ljava/lang/String;"}
};
static Member* asField(jobject o){
    auto p=(uintptr_t)o,lo=(uintptr_t)fields;
    return p>=lo && p-lo<sizeof fields && (p-lo)%sizeof(Member)==0 ? (Member*)o:nullptr;
}
static Member* reflectField(jclass owner,const char* name,const char* sig,bool stat){
    if(!name || !sig)return nullptr;
    for(auto& f:fields)if(f.stat==stat && inherited(owner,f.owner) && !strcmp(f.name,name) &&
        (!*sig || !strcmp(f.sig,sig) || (*f.sig=='L' && !strcmp(sig,"Ljava/lang/Object;"))))return &f;
    return nullptr;
}
static jfieldID fromReflectedField(JNIEnv*,jobject o){
    auto f=asField(o);
    if(!f)return nullptr;
    if(f==fields)return &currentActivityField;
    return lookupOrCreateMethod(f->name,f->sig);
}
