#include "sdio_transport.h"
#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>
static unsigned checks;
#define CHECK(x) do { ++checks; if(!(x)) { std::fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#x); return 1; } } while(0)
struct Sink {
    proto_data_reasm_t reasm{};
    std::vector<std::vector<uint8_t>> packets;
    unsigned frames=0,controls=0;
};
static bool receive(void* context,const uint8_t* data,size_t len) {
    auto& sink=*static_cast<Sink*>(context);
    uint8_t type=0; const uint8_t* payload=nullptr; size_t size=0;
    if(!proto_decode(data,len,&type,nullptr,&payload,&size)) return false;
    ++sink.frames;
    if(type!=PROTO_MSG_DATA) { ++sink.controls; return true; }
    if(size<PROTO_DATA_HDR_LEN) return false;
    proto_data_hdr_t hdr; std::memcpy(&hdr,payload,sizeof hdr);
    const uint8_t* out=nullptr; size_t n=0;
    if(proto_data_reasm_feed(&sink.reasm,&hdr,payload+sizeof hdr,size-sizeof hdr,100,&out,&n))
        sink.packets.emplace_back(out,out+n);
    return true;
}
static std::vector<uint8_t> ethernet(size_t n,unsigned seed) {
    std::vector<uint8_t> data(n); std::mt19937 random(seed);
    for(auto& b:data) b=static_cast<uint8_t>(random());
    return data;
}
int main() {
    for(unsigned size=128;size<=4092;size+=4) {
        sdio_caps_t caps{static_cast<uint16_t>(size),16,SDIO_FEATURE_BATCH},decoded{};
        uint8_t bytes[8]; sdio_caps_encode(bytes,&caps);
        CHECK(sdio_caps_decode(bytes,&decoded)); CHECK(decoded.rx_buffer_size==size);
        CHECK(sdio_batch_limit(&decoded)<=SDIO_BATCH_MAX);
        CHECK(sdio_batch_limit(&decoded)<=14*size);
        for(unsigned bit=0;bit<64;++bit) {
            bytes[bit/8]^=1<<(bit%8); CHECK(!sdio_caps_decode(bytes,&decoded)); bytes[bit/8]^=1<<(bit%8);
        }
    }
    for(unsigned size: {0,1,127,129,4093,65535}) {
        sdio_caps_t caps{static_cast<uint16_t>(size),16,1},decoded{};
        uint8_t bytes[8]; sdio_caps_encode(bytes,&caps); CHECK(!sdio_caps_decode(bytes,&decoded));
    }
    for(unsigned size: {512u,2048u}) {
        sdio_caps_t caps{static_cast<uint16_t>(size),16,SDIO_FEATURE_BATCH|SDIO_FEATURE_STREAM};
        const size_t limit=sdio_batch_limit(&caps);
        CHECK(limit==(size==512 ? 7168u : 8192u));
        // DMA credit reservation remains valid for every boundary length.
        for(size_t n=4;n<=limit;n+=4) CHECK((n+size-1)/size+2<=caps.rx_buffers);
        std::vector<uint8_t> batch(limit,0xA7);
        std::vector<std::vector<uint8_t>> expected;
        size_t used=0;
        for(unsigned id=1;;++id) {
            auto packet=ethernet(1518,id);
            const auto before=batch;
            const size_t n=sdio_pack_data(batch.data()+used,limit-used,id,packet.data(),packet.size());
            if(!n) { CHECK(batch==before); break; }
            used+=n; expected.push_back(packet);
        }
        CHECK(expected.size()==(size==512 ? 4u : 5u));
        CHECK(used>4096 && used<=limit);
        for(size_t chunk: {512u,2048u,4096u,8192u}) {
            Sink sink; sdio_stream_t stream{};
            for(size_t i=0;i<used;i+=chunk)
                sdio_stream_feed(&stream,batch.data()+i,std::min(chunk,used-i),receive,&sink);
            CHECK(sink.packets==expected && stream.rejected==0);
        }
    }
    // Every Ethernet size: preserve MTU, bytes and ID across two existing
    // protocol frames, without allocating an MTU-sized stack scratch buffer.
    for(size_t size=14;size<=1518;++size) {
        auto expected=ethernet(size,static_cast<unsigned>(size));
        std::array<uint8_t,SDIO_DATA_PACKET_MAX> packed{};
        size_t n=sdio_pack_data(packed.data(),packed.size(),1,expected.data(),size);
        CHECK(n && n<=packed.size() && n%4==0);
        Sink sink; sdio_stream_t stream{};
        sdio_stream_feed(&stream,packed.data(),n,receive,&sink);
        CHECK(sink.packets.size()==1 && sink.packets[0]==expected);
        CHECK(sink.frames==(size>PROTO_DATA_MAX_FRAG ? 2u : 1u));
        CHECK(stream.rejected==0);
        auto canary=packed;
        CHECK(sdio_pack_data(packed.data(),n-1,1,expected.data(),size)==0);
        CHECK(packed==canary);
    }
    // Real ESSL reads can split ANYWHERE, including inside the header or CRC.
    for(size_t size: {14,54,509,510,1005,1015,1016,1500,1518}) {
        auto expected=ethernet(size,3);
        std::array<uint8_t,SDIO_DATA_PACKET_MAX> packed{};
        size_t n=sdio_pack_data(packed.data(),packed.size(),7,expected.data(),size);
        for(size_t split=0;split<=n;++split) {
            Sink sink; sdio_stream_t stream{};
            sdio_stream_feed(&stream,packed.data(),split,receive,&sink);
            sdio_stream_feed(&stream,packed.data()+split,n-split,receive,&sink);
            CHECK(sink.packets.size()==1 && sink.packets[0]==expected);
            CHECK(stream.rejected==0);
        }
    }
    std::vector<uint8_t> train;
    for(unsigned i=1;i<=200;++i) {
        auto bytes=ethernet(1518,i);
        std::array<uint8_t,SDIO_DATA_PACKET_MAX> packed{};
        size_t n=sdio_pack_data(packed.data(),packed.size(),static_cast<uint16_t>(i),bytes.data(),bytes.size());
        train.insert(train.end(),packed.begin(),packed.begin()+n);
        if(i%8==0) {
            uint8_t heartbeat[16]{};
            size_t m=proto_encode(heartbeat,sizeof heartbeat,PROTO_MSG_HEARTBEAT,i,nullptr,0);
            train.insert(train.end(),heartbeat,heartbeat+((m+3)&~size_t(3)));
        }
    }
    // Several SDIO packets per read, and ESSL NOT_FINISHED across long bursts.
    for(size_t chunk: {1,4,128,512,1024,1036,1556,2048,4096,8192}) {
        Sink sink; sdio_stream_t stream{};
        for(size_t offset=0;offset<train.size();offset+=chunk)
            sdio_stream_feed(&stream,train.data()+offset,std::min(chunk,train.size()-offset),receive,&sink);
        CHECK(sink.packets.size()==200 && sink.controls==25);
        CHECK(stream.rejected==0);
        for(unsigned i=0;i<200;++i) CHECK(sink.packets[i]==ethernet(1518,i+1));
    }
    // A corrupt frame and bogus oversized header must resynchronize to the
    // next valid frame instead of retaining an unbounded incomplete packet.
    uint8_t good[16]{},bad[16]{};
    size_t n=proto_encode(good,sizeof good,PROTO_MSG_HEARTBEAT,5,nullptr,0);
    std::memcpy(bad,good,n); bad[n-1]^=0x80;
    std::vector<uint8_t> corrupt(13,0x37);
    corrupt.insert(corrupt.end(),bad,bad+n);
    uint8_t oversized[8]={0xD1,0xE5,PROTO_VERSION,0,0,0,0xFF,0xFF};
    corrupt.insert(corrupt.end(),oversized,oversized+8);
    corrupt.insert(corrupt.end(),good,good+n);
    Sink sink; sdio_stream_t stream{};
    for(uint8_t byte:corrupt) sdio_stream_feed(&stream,&byte,1,receive,&sink);
    CHECK(sink.controls==1 && stream.rejected==1);
    sdio_stream_reset(&stream); CHECK(stream.used==0 && stream.rejected==0);
    // Scatter encoding must remain byte-for-byte compatible with old peers.
    uint8_t a[64]{},b[64]{}; const char text[]="hello SDIO";
    CHECK(proto_encode(a,sizeof a,PROTO_MSG_EVT_LOG,9,text,10)==20);
    CHECK(proto_encodev(b,sizeof b,PROTO_MSG_EVT_LOG,9,text,4,text+4,6)==20);
    CHECK(std::memcmp(a,b,20)==0);
    CHECK(proto_encodev(b,sizeof b,0,0,nullptr,1,text,6)==0);
    std::printf("PASS sdio_transport (%u checks, all MTU sizes/splits, legacy framing, burst integrity, resync)\n",checks);
    return 0;
}
