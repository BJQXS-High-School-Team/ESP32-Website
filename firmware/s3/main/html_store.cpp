#include "html_store.h"
#include "UserService.h"
#include "StorageService.h"
#include "PortalRoutes.h"
#include "esp_littlefs.h"
#include "esp_rom_crc.h"
#include <mutex>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace {
// A single small rename commits both pointers. The third bank is expendable
// even after a power cut. Never truncate either published version on upload.
struct Version {
    char bank=0;
    bool gzip=false;
    uint32_t size=0,crc=0;
};
struct Index {
    Version live,previous;
    char label[128]{};
    uint8_t icon=0;
};
// IDF embeds the gzip bytes in flash. Never persist this fallback as a bank.
extern const uint8_t blackmiStart[] asm("_binary_blackmi_html_gz_start");
extern const uint8_t blackmiEnd[] asm("_binary_blackmi_html_gz_end");
constexpr unsigned slots=8;
std::mutex writer;
std::mutex metadata;
unsigned readers[slots][3]{};
struct Lease {
    unsigned* count=nullptr;
    ~Lease(){if(count){std::lock_guard lock(metadata);--*count;}}
};
bool save(const char* path,const Index& index){
    const char* tmp="/littlefs/.html-index.tmp";
    FILE* f=fopen(tmp,"wb");
    if(!f)return false;
    bool ok=fwrite(&index,1,sizeof index,f)==sizeof index && !fflush(f) && !fsync(fileno(f));
    if(fclose(f)||!ok)return false;
    return rename(tmp,path)==0;
}
}

int serveHtml(httpd_req_t* r,const String& q){
    auto arg=[&](const char* key){return PortalRoutes::formValue(q,key);};
    auto reply=[&](int code,const char* data="{}"){
        char status[32];
        snprintf(status,sizeof status,"%d %s",code,code==200?"OK":"Error");
        httpd_resp_set_status(r,status);
        httpd_resp_set_type(r,"application/json");
        httpd_resp_set_hdr(r,"Cache-Control","no-store");
        if(httpd_resp_sendstr(r,data)!=ESP_OK)return 500;
        return code;
    };
    const bool read=r->method==HTTP_GET;
    std::unique_lock write(writer,std::defer_lock);
    if(!read&&!write.try_lock())return reply(409);
    struct Refresh {
        bool modified;
        ~Refresh(){if(modified)StorageService::instance().invalidateUsage();}
    } refresh{!read};
    if(read&&arg("action")=="list"){
        String list="[";
        std::unique_lock lock(metadata);
        for(unsigned i=1;i<slots;++i){
            char path[40];
            snprintf(path,sizeof path,"/littlefs/.html-%u",i);
            FILE* f=fopen(path,"rb");
            if(!f)continue;
            Index item;
            bool valid=fread(&item,1,sizeof item,f)==sizeof item;
            fclose(f);
            if(!valid||item.label[127]||!item.live.bank)continue;
            if(list.length()>1)list+=",";
            list+="["+String(i)+",\""+item.label+"\","+String(item.icon)+"]";
        }
        lock.unlock();
        list+="]";
        return reply(200,list.c_str());
    }
    String id=arg("id");
    if(id.length()!=1||id[0]<'0'||id[0]>='0'+slots)return reply(400);
    unsigned slot=id[0]-'0';
    char path[40],file[44];
    snprintf(path,sizeof path,"/littlefs/.html-%u",slot);
    Lease lease;
    std::unique_lock lock(metadata);
    Index idx;
    if(FILE* f=fopen(path,"rb")){
        bool ok=fread(&idx,1,sizeof idx,f)==sizeof idx;
        fclose(f);
        if(!ok||idx.live.bank<'a'||idx.live.bank>'c'||(idx.previous.bank&&
           (idx.previous.bank<'a'||idx.previous.bank>'c'))||idx.label[127])return reply(500);
    }else if(errno!=ENOENT)return reply(500);
    auto& v=idx.live;
    const bool builtin=read && slot==0 && !v.bank;
    if(builtin){
        static const uint32_t size=uint32_t(blackmiEnd-blackmiStart);
        static const uint32_t crc=esp_rom_crc32_le(0,blackmiStart,size);
        v={0,true,size,crc};
        strcpy(idx.label,"Blackmi%20OS");
    }
    String action=arg("action");
    if(read&&action=="info"){
        char result[256];
        snprintf(result,sizeof result,R"({"builtin":%s,"size":%lu,"crc":%lu,"rollback":%s,"label":"%s","icon":%u,"admin":%s})",
            builtin?"true":"false",(unsigned long)v.size,(unsigned long)v.crc,idx.previous.bank?"true":"false",idx.label,unsigned(idx.icon),
            UserService::role(UserService::currentUser())==AUTH_ROLE_ADMIN?"true":"false");
        lock.unlock();
        return reply(200,result);
    }
    if(!v.bank&&!builtin&&r->method!=HTTP_PUT)return reply(404);
    if(r->method==HTTP_DELETE){
        for(auto n:readers[slot])if(n)return reply(409);
        if(unlink(path))return reply(500);
        for(char b='a';b<='c';++b){snprintf(file,sizeof file,"%s-%c",path,b);unlink(file);}
        return reply(200);
    }
    if(r->method==HTTP_POST&&action=="rollback"){
        if(!idx.previous.bank)return reply(409);
        std::swap(v,idx.previous);
        return reply(save(path,idx)?200:507);
    }
    if(!read){
        String label=arg("label");
        if(label.length()>=sizeof idx.label||strspn(label.c_str(),"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789%_.~-")!=label.length())return reply(400);
        auto icon=arg("icon");
        if(icon.length()==1&&icon[0]>='0'&&icon[0]<='3')idx.icon=icon[0]-'0';
        if(label.length())strcpy(idx.label,label.c_str());
        if(r->method==HTTP_POST&&action=="rename")return reply(save(path,idx)?200:507);
        if(r->method!=HTTP_PUT||!r->content_len)return reply(400);
    }
    std::unique_ptr<uint8_t,decltype(&free)> buf(builtin?nullptr:static_cast<uint8_t*>(ps_malloc(4096)),free);
    if(!builtin&&!buf)return reply(503);
    if(read){
        if(!builtin){
            lease.count=&readers[slot][v.bank-'a'];
            ++*lease.count;
        }
        lock.unlock();
        char tag[40],match[40]{};
        snprintf(tag,sizeof tag,"\"%08lx-%lu\"",(unsigned long)v.crc,(unsigned long)v.size);
        httpd_resp_set_hdr(r,"ETag",tag);
        httpd_resp_set_hdr(r,"Cache-Control","private, no-cache");
        httpd_resp_set_hdr(r,"X-Content-Type-Options","nosniff");
        if(httpd_req_get_hdr_value_str(r,"If-None-Match",match,sizeof match)==ESP_OK&&!strcmp(tag,match)){
            httpd_resp_set_status(r,"304 Not Modified");
            return httpd_resp_send(r,nullptr,0)==ESP_OK?304:500;
        }
        FILE* f=nullptr;
        if(!builtin){
            snprintf(file,sizeof file,"%s-%c",path,v.bank);
            f=fopen(file,"rb");
            if(!f)return reply(500);
        }
        httpd_resp_set_type(r,"text/plain; charset=utf-8");
        httpd_resp_set_hdr(r,"Content-Security-Policy","sandbox; default-src 'none'");
        if(v.gzip)httpd_resp_set_hdr(r,"Content-Encoding","gzip");
        size_t left=v.size;
        while(left){
            size_t n=std::min<size_t>(4096,left);
            if(f)n=fread(buf.get(),1,n,f);
            const uint8_t* data=builtin?blackmiStart+(v.size-left):buf.get();
            if(!n||httpd_resp_send_chunk(r,reinterpret_cast<const char*>(data),n)!=ESP_OK)break;
            left-=n;
        }
        if(f)fclose(f);
        return !left&&httpd_resp_send_chunk(r,nullptr,0)==ESP_OK?200:500;
    }
    char bank='a';
    while(bank==v.bank||bank==idx.previous.bank)++bank;
    if(readers[slot][bank-'a'])return reply(409);
    lock.unlock();
    snprintf(file,sizeof file,"%s-%c",path,bank);
    unlink(file);
    size_t total=0,used=0;
    if(esp_littlefs_info("littlefs",&total,&used)!=ESP_OK||used+r->content_len+131072>total)return reply(507);
    FILE* f=fopen(file,"wb");
    if(!f)return reply(507);
    uint32_t crc=0,start=millis();
    size_t left=r->content_len;
    while(left&&millis()-start<120000){
        int n=httpd_req_recv(r,(char*)buf.get(),std::min<size_t>(4096,left));
        if(n<=0||fwrite(buf.get(),1,n,f)!=size_t(n))break;
        crc=esp_rom_crc32_le(crc,buf.get(),n);
        left-=n;
    }
    bool ok=!left&&arg("crc")==String(crc)&&!fflush(f)&&!fsync(fileno(f));
    if(fclose(f)||!ok){unlink(file);return reply(left?507:422);}
    idx.previous=v;
    v={bank,arg("gzip")=="1",uint32_t(r->content_len),crc};
    lock.lock();
    ok=save(path,idx);
    lock.unlock();
    return reply(ok?200:507);
}