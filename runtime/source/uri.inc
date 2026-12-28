// Called only for the android.net.Uri class. V and A take different ABI
// arguments. Validate the entire method ID before reading either.
static char uriClass;
namespace urijni {
enum class Op { Unknown, Encode, Decode };
static Op operation(const MethodEntry* e){
    if(!e || !e->stat || e->owner!=&uriClass || strcmp(e->sig,nxuri::signature))
        return Op::Unknown;
    if(!strcmp(e->name,"encode"))return Op::Encode;
    if(!strcmp(e->name,"decode"))return Op::Decode;
    return Op::Unknown;
}
static jstring transform(Op op,jstring input){
    if(!input || op==Op::Unknown)return nullptr;
    const auto* text=static_cast<const char*>(input);
    if(op==Op::Encode){
        nxuri::encodes.fetch_add(1,std::memory_order_relaxed);
        return jdup(nxuri::encode(text).c_str());
    }
    nxuri::decodes.fetch_add(1,std::memory_order_relaxed);
    return jdup(nxuri::decode(text).c_str());
}
static jobject variadic(const MethodEntry* e,va_list args){
    auto op=operation(e);
    return op==Op::Unknown?nullptr:transform(op,va_arg(args,jstring));
}
static jobject array(const MethodEntry* e,const jvalue* args){
    auto op=operation(e);
    return op==Op::Unknown || !args?nullptr:transform(op,args[0].l);
}
}
