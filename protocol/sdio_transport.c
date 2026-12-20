#include "sdio_transport.h"
#include <string.h>

void sdio_caps_encode(uint8_t out[SDIO_CAPS_BYTES], const sdio_caps_t* caps) {
    out[0]='S'; out[1]='D'; out[2]=1; out[3]=caps->features;
    proto_write_u16(out+4,caps->rx_buffer_size); out[6]=caps->rx_buffers;
    out[7]=0xA5;
    for(size_t i=0;i<7;++i) out[7]^=out[i];
}
bool sdio_caps_decode(const uint8_t in[SDIO_CAPS_BYTES], sdio_caps_t* caps) {
    if(!in || !caps) return false;
    uint8_t sum=0xA5; for(size_t i=0;i<7;++i) sum^=in[i];
    uint16_t size=proto_read_u16(in+4);
    if(in[0]!='S' || in[1]!='D' || in[2]!=1 || sum!=in[7] ||
       size<128 || size>4092 || size%4 || in[6]<4) return false;
    caps->rx_buffer_size=size; caps->rx_buffers=in[6]; caps->features=in[3];
    return true;
}
size_t sdio_batch_limit(const sdio_caps_t* caps) {
    if(!caps || caps->rx_buffers<4) return 0;
    size_t bytes=(size_t)(caps->rx_buffers-2)*caps->rx_buffer_size;
    return bytes<SDIO_BATCH_MAX ? bytes&~(size_t)3 : SDIO_BATCH_MAX;
}
void sdio_stream_reset(sdio_stream_t* s) { memset(s,0,sizeof(*s)); }
static size_t frame_length(const uint8_t* p) {
    if(proto_read_u16(p)!=PROTO_MAGIC || p[2]!=PROTO_VERSION) return 0;
    size_t n=proto_read_u16(p+6);
    return n<=PROTO_MAX_PAYLOAD ? PROTO_HEADER_LEN+n+PROTO_CRC_LEN : 0;
}
size_t sdio_stream_feed(sdio_stream_t* s,const uint8_t* data,size_t len,
                        sdio_frame_fn deliver,void* context) {
    if(!s || (!data && len) || !deliver) return 0;
    size_t frames=0;
    while(len || s->used>=PROTO_HEADER_LEN) {
        // Common case: dispatch complete frames directly from the DMA staging
        // buffer. Only a frame split across reads needs an assembly copy.
        if(!s->used && len>=PROTO_HEADER_LEN) {
            size_t n=frame_length(data);
            if(n && len>=n) {
                if(deliver(context,data,n)) { ++frames; data+=n; len-=n; continue; }
                ++s->rejected;
                ++data; --len; continue;
            }
            if(!n) { ++data; --len; continue; }
        }
        size_t want=s->used<PROTO_HEADER_LEN ? PROTO_HEADER_LEN : frame_length(s->frame);
        if(!want) {
            memmove(s->frame,s->frame+1,--s->used); continue;
        }
        size_t take=want>s->used ? want-s->used : 0;
        if(take>len) take=len;
        if(take) { memcpy(s->frame+s->used,data,take); s->used+=take; data+=take; len-=take; }
        if(s->used<PROTO_HEADER_LEN) break;
        want=frame_length(s->frame);
        if(!want) { memmove(s->frame,s->frame+1,--s->used); continue; }
        if(s->used<want) { if(!len) break; continue; }
        if(deliver(context,s->frame,want)) {
            ++frames; s->used-=want;
            if(s->used) memmove(s->frame,s->frame+want,s->used);
        } else {
            ++s->rejected; memmove(s->frame,s->frame+1,--s->used);
        }
    }
    return frames;
}
typedef struct { uint8_t* out; size_t cap; size_t used; } pack_t;
static bool pack_fragment(void* context,const proto_data_hdr_t* hdr,const uint8_t* data,size_t len) {
    pack_t* p=(pack_t*)context;
    size_t frame=PROTO_HEADER_LEN+PROTO_DATA_HDR_LEN+len+PROTO_CRC_LEN;
    size_t padded=(frame+3)&~(size_t)3;
    if(padded>p->cap-p->used) return false;
    size_t n=proto_encodev(p->out+p->used,p->cap-p->used,PROTO_MSG_DATA,0,
                          hdr,PROTO_DATA_HDR_LEN,data,len);
    if(!n) return false;
    memset(p->out+p->used+n,0,padded-n); p->used+=padded;
    return true;
}
size_t sdio_pack_data(uint8_t* out,size_t cap,uint16_t packet_id,const uint8_t* frame,size_t len) {
    if(!out || !frame || len<14 || len>PROTO_DATA_MAX_ETH) return 0;
    size_t fragments=len>PROTO_DATA_MAX_FRAG ? 2 : 1;
    // Each packed fragment has a 19-byte envelope and up to three pad bytes.
    size_t need=len+fragments*(PROTO_HEADER_LEN+PROTO_DATA_HDR_LEN+PROTO_CRC_LEN+3);
    // This conservative bound ensures failure cannot leave a partial packet.
    if(cap<need) {
        size_t first=len>PROTO_DATA_MAX_FRAG ? 1005 : len;
        need=(first+19+3)&~(size_t)3;
        if(first<len) need+=((len-first)+19+3)&~(size_t)3;
        if(cap<need) return 0;
    }
    pack_t p={out,cap,0};
    return proto_data_fragment(packet_id,frame,len,pack_fragment,&p) ? p.used : 0;
}
