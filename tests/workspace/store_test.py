"""Exercise native HTML store on a disposable POSIX volume with fake HTTP/space."""
import pathlib,subprocess,tempfile
root=pathlib.Path(__file__).resolve().parents[2]
source=(root/'firmware/s3/main/html_store.cpp').read_text()
stub=r'''
#define NATIVE_TEXT_HOST_TEST
#include "NativeText.h"
#include <cassert>
#include <chrono>
#include <cstdio>
enum {HTTP_GET,HTTP_POST,HTTP_PUT,HTTP_DELETE,ESP_OK=0,AUTH_ROLE_ADMIN};
struct httpd_req_t{
 int method; size_t content_len;std::string input,output; size_t offset=0;
};
int httpd_req_recv(httpd_req_t*r,char*b,int n){
 size_t k=std::min<size_t>({r->input.size()-r->offset,(size_t)n,733});
 memcpy(b,r->input.data()+r->offset,k);r->offset+=k;return k;
}
int httpd_resp_send_chunk(httpd_req_t*r,const char*b,int n){
 if(n)r->output.append(b,n);return ESP_OK;
}
int httpd_resp_sendstr(httpd_req_t*r,const char*b){r->output=b;return ESP_OK;}
#define httpd_resp_send httpd_resp_send_chunk
#define httpd_resp_set_type(...) (void)0
#define httpd_resp_set_status(...) (void)0
#define httpd_resp_set_hdr(...) (void)0
#define httpd_req_get_hdr_value_str(...) (-1)
#define ps_malloc malloc
struct StorageService{static StorageService instance(){return {};}void invalidateUsage(){}};
namespace UserService{int currentUser(){return 0;}int role(int){return AUTH_ROLE_ADMIN;}}
namespace PortalRoutes{
String formValue(String q,String k){
 int i=q.indexOf(k+"=");
 if(i<0)return "";
 i+=k.length()+1;return q.substring(i,q.indexOf('&',i));
}}
uint32_t millis(){return 0;}
uint32_t esp_rom_crc32_le(uint32_t v,const uint8_t*b,size_t n){
 v=~v;while(n--){v^=*b++;for(int i=0;i<8;i++)v=(v>>1)^((v&1)?0xedb88320u:0);}return ~v;
}
size_t capacity=9000000;
int esp_littlefs_info(const char*,size_t*t,size_t*u){*t=capacity;*u=0;return 0;}
'''
test=r'''
int main(){
 auto put=[](std::string s,int delta=0,bool cut=false){
  uint32_t crc=esp_rom_crc32_le(0,(uint8_t*)s.data(),s.size());
  httpd_req_t r{HTTP_PUT,s.size(),cut?s.substr(0,5000):s};
  return serveHtml(&r,String("id=1&crc=")+String(crc+delta));
 };
 auto read=[](){httpd_req_t r{HTTP_GET};assert(serveHtml(&r,"id=1")==200);return r.output;};
 httpd_req_t post{HTTP_POST},del{HTTP_DELETE};
 std::string a(1024*1024,'A'),b(2*1024*1024,'B');
 assert(put(a)==200&&read()==a);
 assert(put(b)==200&&read()==b);
 assert(put(a,1)==422&&read()==b);
 assert(put(b,0,true)!=200&&read()==b);
 capacity=1000;assert(put(a)==507&&read()==b);capacity=9000000;
 assert(serveHtml(&post,"id=1&action=rollback")==200&&read()==a);
 assert(serveHtml(&post,"id=1&action=rename&label=Test")==200);
 assert(serveHtml(&post,"id=1&action=rollback")==200&&read()==b);
 assert(serveHtml(&del,"id=1")==200);
 httpd_req_t get{HTTP_GET};assert(serveHtml(&get,"id=1")==404);
 puts("PASS store 1/2 MiB update, CRC, interruption, space, rollback, rename, delete");
}
'''
with tempfile.TemporaryDirectory() as d:
    body='\n'.join(s for s in source.splitlines() if not s.startswith('#include "'))
    path=pathlib.Path(d)/'test.cpp'
    path.write_text(stub+body.replace('/littlefs/','./')+test)
    subprocess.run(['g++','-std=c++20','-I'+str(root/'include'),str(path),'-o','test'],cwd=d,check=True)
    subprocess.run(['./test'],cwd=d,check=True)
