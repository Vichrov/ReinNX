// Take a copy before Unity releases the local reference. Applets must
// run outside the render callback, on the main application thread.
static Mutex inputLock;
static std::atomic<unsigned> inputSession{0};
static std::atomic<bool> inputPending{false};
static char initialInput[64];
static unsigned maxInput;
static bool isShow(MethodEntry* m){
    return m && !strcmp(m->name,"showSoftInput") && !strcmp(m->sig,"(Ljava/lang/String;IZZZZLjava/lang/String;IZ)V");
}
static bool otherInput(MethodEntry* m){
    if(!m)return false;
    if(!strcmp(m->name,"hideSoftInput") && !strcmp(m->sig,"()V")){
        mutexLock(&inputLock);++inputSession;inputPending=false;initialInput[0]=0;mutexUnlock(&inputLock);
        return true;
    }
    // The full-screen applet already covers the Android input field.
    return !strcmp(m->name,"setHideInputField") && !strcmp(m->sig,"(Z)V");
}
static void queueInput(jobject initial,int limit){
    auto units=jnitext::decode((const char*)initial);
    units.push_back(0);
    mutexLock(&inputLock);
    maxInput=limit>0 && limit<10?limit:10;
    memset(initialInput,0,sizeof(initialInput));
    if(units.size()<=maxInput+1 && utf16_to_utf8((uint8_t*)initialInput,units.data(),63)<0)initialInput[0]=0;
    ++inputSession;inputPending=true;
    mutexUnlock(&inputLock);
    compatLogFmt("KEYBOARD queued requestedLimit=%d",limit);
}

static std::atomic<bool> keyboardPointerDown{false};
static bool isEdit(MethodEntry* m){
    return m && !strcmp(m->name,"setSoftInputStr") && !strcmp(m->sig,"(Ljava/lang/String;)V");
}
// The app can change the initial value between touch-down and release.
// An edit from Unity is not another user submission.
static void syncEdit(jobject value){
    auto units=jnitext::decode((const char*)value);
    unsigned count=units.size();
    units.push_back(0);
    mutexLock(&inputLock);
    bool queued=inputPending.load();
    if(count<=maxInput){
        memset(initialInput,0,sizeof initialInput);
        if(utf16_to_utf8((uint8_t*)initialInput,units.data(),63)<0)initialInput[0]=0;
    }
    mutexUnlock(&inputLock);
    compatLogFmt("KEYBOARD Unity edit units=%u pending=%d",count,int(queued));
}
