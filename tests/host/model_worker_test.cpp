#include "model_worker.h"
#include "model_worker_stubs.h"
#include <cstdio>
#include <cerrno>
#include <sys/socket.h>

static esp_partition_t partition;
static uint8_t bytes[32];
static std::thread::id owner;
static void check(const esp_partition_t* p, size_t off, size_t n) {
    assert(!modelThread && std::this_thread::get_id() == owner);
    assert(p == &partition && off == 7 && n == 4);
}
extern "C" {
int __wrap_lwip_connect(int, const sockaddr*, socklen_t);
int __real_lwip_connect(int fd, const sockaddr* peer, socklen_t len) {
    assert(!modelThread && std::this_thread::get_id()==owner);
    assert(peer && len==sizeof(*peer) && peer->sa_family==AF_INET);
    if (fd==7) return 0;
    errno = fd==8 ? EINPROGRESS : ECONNREFUSED;
    return -1;
}
int __wrap_esp_partition_read(const esp_partition_t*,size_t,void*,size_t);
int __wrap_esp_partition_read_raw(const esp_partition_t*,size_t,void*,size_t);
int __wrap_esp_partition_write(const esp_partition_t*,size_t,const void*,size_t);
int __wrap_esp_partition_write_raw(const esp_partition_t*,size_t,const void*,size_t);
int __wrap_esp_partition_erase_range(const esp_partition_t*,size_t,size_t);
int __real_esp_partition_read(const esp_partition_t* p,size_t off,void* dst,size_t n) {
    check(p,off,n); memcpy(dst,bytes+off,n); return 0;
}
int __real_esp_partition_read_raw(const esp_partition_t* p,size_t off,void* dst,size_t n) {
    check(p,off,n); memcpy(dst,bytes+off,n); return 11;
}
int __real_esp_partition_write(const esp_partition_t* p,size_t off,const void* src,size_t n) {
    check(p,off,n); memcpy(bytes+off,src,n); return 0;
}
int __real_esp_partition_write_raw(const esp_partition_t* p,size_t off,const void*,size_t n) {
    check(p,off,n); return -7;
}
int __real_esp_partition_erase_range(const esp_partition_t* p,size_t off,size_t n) {
    check(p,off,n); memset(bytes+off,0xff,n); return 0;
}
}

int main() {
    owner = std::this_thread::get_id();
    sockaddr peer{};
    peer.sa_family = AF_INET;
    assert(__wrap_lwip_connect(7,&peer,sizeof peer)==0);
    auto process = [](void* ptr) {
        assert(modelThread);
        sockaddr target{};
        target.sa_family = AF_INET;
        errno = 0;
        assert(__wrap_lwip_connect(8,&target,sizeof target)==-1 && errno==EINPROGRESS);
        assert(__wrap_lwip_connect(9,&target,sizeof target)==-1 && errno==ECONNREFUSED);
        assert(__wrap_lwip_connect(7,&target,sizeof target)==0);
        for (uint32_t i=0; i<256; ++i) {
            uint32_t got = 0;
            assert(__wrap_esp_partition_write(&partition,7,&i,4)==0);
            assert(__wrap_esp_partition_write_raw(&partition,7,&i,4)==-7);
            assert(__wrap_esp_partition_read(&partition,7,&got,4)==0 && got==i);
            assert(__wrap_esp_partition_erase_range(&partition,7,4)==0);
            assert(__wrap_esp_partition_read_raw(&partition,7,&got,4)==11 && got==UINT32_MAX);
        }
        ++*static_cast<unsigned*>(ptr);
    };
    unsigned completed = 0;
    ModelWorker::Stats failed;
    failCreate = true;
    assert(!ModelWorker::run(process,&completed,failed) && completed==0 && failed.flashCalls==0);
    failCreate = false;
    for (unsigned round=1; round<=4; ++round) {
        ModelWorker::Stats stats;
        assert(ModelWorker::run(process,&completed,stats) && completed==round);
        assert(stats.flashCalls==1280 && stats.modelStackFree==12000 && stats.flashStackFree==3000);
        assert(__wrap_esp_partition_erase_range(&partition,7,4)==0);
    }
    ModelWorker::Stats early;
    assert(ModelWorker::run([](void*){},nullptr,early) && early.flashCalls==0);
    puts("PASS model_worker");
}
