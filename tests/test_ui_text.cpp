#include "../native/nx_ui_dispatch.hpp"
#include <cassert>
#include <cstdio>
#include <string>
using namespace nxui;
static std::string hexid(const char* from){
    auto src=jnitext::decode(from);char id[17];
    snprintf(id,sizeof id,"%016llx",(unsigned long long)hash(src.data(),src.size()));return id;
}
static std::string test(const char* from){
    auto data=jnitext::decode(from);Text extra;
    auto str=translate(data.data(),data.size(),extra);
    return str?jnitext::encode(str->data(),str->size()):from;
}
static Text made;
static void* newText(const uint16_t *d,int32_t n){made.assign(d,d+n);return &made;}
static int32_t sizeOf(const void *p){return ((const Text*)p)->size();}
static const uint16_t *charsOf(void *p){return ((Text*)p)->data();}
static void* self=(void*)0x1234;
static bool synced=false;
static void receive(void* object,void* text,bool sync,const void* info){
    assert(object==self&&text==&made&&sync&&info==self);synced=true;
}
int main(int argc,char** argv){
    std::string json="{\n  \"language\": \"ru-RU\",\n  \"master\": {\n    \"demo.1\": \"Test\\nLabel\"\n  }\n}\n";
    std::string tsv="RNXUI1\n"+hexid("One two")+"\t@demo.1\n"+hexid("Button")+"\tru\tOK\n";
    tsv+=hexid("in")+"\t+ru\tinside\n";
    assert(!build("RNXUI1\nbad",json,words));
    assert(!build(tsv,"{}",words));
    assert(build(tsv,json,words));
    assert(test("One\n   two")=="Test\nLabel");
    assert(test("Text: Button")=="Text: Button");
    assert(test("<link=\"Button\"><u>Button</u></link>")=="<link=\"Button\"><u>OK</u></link>");
    assert(test(" Button \n<color=blue>One two</color>")==" OK \n<color=blue>Test\nLabel</color>");
    assert(test("Button <b")=="Button <b");
    assert(test("in")=="in" && test(" in ")==" in ");
    assert(test("<b>in</b>")=="<b>inside</b>");
    assert(test("in <b>Button</b>")=="inside <b>OK</b>");
    assert(test("Button again")=="Button again");
    assert(!build(tsv+hexid("Button")+"\tru\tBad\n",json,words));
    auto input=jnitext::decode("Button");length=sizeOf;chars=charsOf;make=newText;original[0]=(uintptr_t)&receive;
    set(self,&input,true,self);assert(synced&&hits==1&&made==jnitext::decode("OK"));
    assert(localize(nullptr)==nullptr);
    if(argc==4){
        assert(build(file(argv[1],524288),file(argv[2],4*1024*1024),words));
        auto data=file(argv[3],2*1024*1024);View lines=data;unsigned ok=0;
        while(!lines.empty()){
            View row=next(lines);auto pos=row.find('\t');assert(pos!=row.npos);
            assert(test(std::string(row.substr(0,pos)).c_str())==row.substr(pos+1));++ok;
        }
        printf("PASS private text fixture, %zu entries, %u comparisons\n",words.size()+fragments.size(),ok);
    }
    puts("PASS UI by language, master key, formatting, null/malformed, exact visible spans, callback ABI");
}