// Actual IDF ip4_input/ip4_forward/NAPT, not a model of address translation.
#include "lwip/init.h"
#include "lwip/ip4.h"
#include "lwip/inet_chksum.h"
#include "lwip/lwip_napt.h"
#include "lwip/prot/ip.h"
#include "lwip/prot/tcp.h"
#include "lwip/prot/udp.h"
#include "lwip/prot/icmp.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static unsigned checks;
#define CHECK(x) do { ++checks; if(!(x)){fprintf(stderr,"line %d: %s\n",__LINE__,#x);abort();} } while(0)
static uint32_t clock_ms;
u32_t sys_now(void) {return clock_ms;}
struct wire { uint8_t data[1600]; uint16_t size; unsigned count; };
struct node { struct netif inside,outside; struct wire to_inside,to_outside; };
static struct node s3,c5;
static int peer;
// Each chip has a separate process: lwIP routes, NAT tables and timers are
// independent, as on the physical S3/C5 pair. Only IP packets cross the wire.
struct transfer { int inbound; uint16_t len; uint8_t data[1600]; };
static uint32_t addr(const char* text){ip4_addr_t a;CHECK(ip4addr_aton(text,&a));return a.addr;}
static err_t capture(struct netif* n,struct pbuf* p,const ip4_addr_t* dest){
    (void)dest;struct wire* w=n->state;CHECK(p->tot_len<=sizeof w->data);
    w->size=p->tot_len;CHECK(pbuf_copy_partial(p,w->data,p->tot_len,0)==p->tot_len);++w->count;return ERR_OK;
}
static err_t init(struct netif* n){n->output=capture;n->mtu=1500;n->flags=NETIF_FLAG_UP|NETIF_FLAG_LINK_UP;n->name[0]='t';n->name[1]='s';return ERR_OK;}
static void make_netif(struct netif* n,struct wire* w,const char* address,const char* mask){
    ip4_addr_t a={addr(address)},m={addr(mask)},gw={0};CHECK(netif_add(n,&a,&m,&gw,w,init,ip4_input)==n);netif_set_up(n);netif_set_link_up(n);
}
static void activate(struct node* n){netif_list=&n->inside;n->inside.next=&n->outside;n->outside.next=NULL;netif_set_default(&n->outside);}
static void inject(struct node* n,struct netif* input,const uint8_t* packet,size_t len){
    activate(n);struct pbuf* p=pbuf_alloc(PBUF_RAW,len,PBUF_RAM);CHECK(p!=NULL);CHECK(pbuf_take(p,packet,len)==ERR_OK);CHECK(ip4_input(p,input)==ERR_OK);
}
static void c5_inject(int inbound,const uint8_t* packet,size_t len){
    struct transfer t={0};t.inbound=inbound;t.len=len;CHECK(len<=sizeof t.data);memcpy(t.data,packet,len);
    CHECK(send(peer,&t,sizeof t,0)==sizeof t);
    struct wire* w=inbound?&c5.to_outside:&c5.to_inside;
    CHECK(recv(peer,w,sizeof *w,0)==sizeof *w);
}
static void c5_process(void){
    activate(&c5);CHECK(ip_napt_enable_netif(&c5.inside,1));
    struct transfer t;
    for(;;){
        ssize_t got=recv(peer,&t,sizeof t,0);if(got==0)break;CHECK(got==sizeof t);
        inject(&c5,t.inbound?&c5.inside:&c5.outside,t.data,t.len);
        struct wire* w=t.inbound?&c5.to_outside:&c5.to_inside;CHECK(send(peer,w,sizeof *w,0)==sizeof *w);
    }
    CHECK(ip_napt_enable_netif(&c5.inside,0));close(peer);_exit(0);
}
static void ip_checksum(uint8_t* data){struct ip_hdr* h=(void*)data;IPH_CHKSUM_SET(h,0);IPH_CHKSUM_SET(h,inet_chksum(h,20));}
static void transport_checksum(uint8_t* data){
    struct ip_hdr* h=(void*)data;uint16_t len=lwip_ntohs(IPH_LEN(h))-20;
    struct pbuf* p=pbuf_alloc(PBUF_RAW,len,PBUF_RAM);CHECK(p);
    uint16_t* sum=(void*)(data+20+(IPH_PROTO(h)==IP_PROTO_TCP?16:6));*sum=0;
    CHECK(pbuf_take(p,data+20,len)==ERR_OK);
    ip4_addr_t src={h->src.addr},dst={h->dest.addr};*sum=inet_chksum_pseudo(p,IPH_PROTO(h),len,&src,&dst);pbuf_free(p);
}
static void validate(const struct wire* w){
    CHECK(w->size>=20);struct ip_hdr* h=(void*)w->data;CHECK(inet_chksum(h,20)==0);
    if(IPH_PROTO(h)==IP_PROTO_UDP || IPH_PROTO(h)==IP_PROTO_TCP){
        struct pbuf* p=pbuf_alloc(PBUF_RAW,w->size-20,PBUF_RAM);CHECK(p);CHECK(pbuf_take(p,w->data+20,w->size-20)==ERR_OK);
        ip4_addr_t src={h->src.addr},dst={h->dest.addr};CHECK(inet_chksum_pseudo(p,IPH_PROTO(h),w->size-20,&src,&dst)==0);pbuf_free(p);
    }else CHECK(inet_chksum(w->data+20,w->size-20)==0);
}
static size_t make(uint8_t* data,int proto,uint32_t source,uint32_t dest,uint16_t sport,uint16_t dport,int flags){
    memset(data,0,128);struct ip_hdr* h=(void*)data;size_t len=proto==IP_PROTO_TCP?40:32;
    IPH_VHL_SET(h,4,5);IPH_LEN_SET(h,lwip_htons(len));IPH_TTL_SET(h,64);IPH_PROTO_SET(h,proto);h->src.addr=source;h->dest.addr=dest;
    if(proto==IP_PROTO_TCP){struct tcp_hdr* t=(void*)(data+20);t->src=sport;t->dest=dport;t->seqno=lwip_htonl(100);TCPH_HDRLEN_FLAGS_SET(t,5,flags);t->wnd=lwip_htons(4096);transport_checksum(data);}
    else if(proto==IP_PROTO_UDP){struct udp_hdr* u=(void*)(data+20);u->src=sport;u->dest=dport;u->len=lwip_htons(len-20);memcpy(data+28,"DNS!",4);transport_checksum(data);}
    else {struct icmp_echo_hdr* e=(void*)(data+20);e->type=flags;e->id=sport;e->seqno=lwip_htons(1);memcpy(data+28,"PING",4);e->chksum=inet_chksum(e,len-20);}
    ip_checksum(data);return len;
}
static void roundtrip(int proto,uint16_t port){
    uint8_t data[128];uint32_t client=addr("192.168.4.2"),remote=addr("9.9.9.9");
    uint16_t source=lwip_htons(port),target=lwip_htons(proto==IP_PROTO_TCP?443:53);
    size_t len=make(data,proto,client,remote,source,target,proto==IP_PROTO_TCP?TCP_SYN:ICMP_ECHO);
    unsigned before=s3.to_outside.count;inject(&s3,&s3.inside,data,len);CHECK(s3.to_outside.count==before+1);validate(&s3.to_outside);
    struct ip_hdr* h=(void*)s3.to_outside.data;CHECK(h->src.addr==addr("10.7.0.2"));CHECK(h->dest.addr==remote);CHECK(IPH_TTL(h)==63);
    before=c5.to_outside.count;c5_inject(1,s3.to_outside.data,s3.to_outside.size);CHECK(c5.to_outside.count==before+1);validate(&c5.to_outside);
    h=(void*)c5.to_outside.data;CHECK(h->src.addr==addr("192.168.1.10"));CHECK(IPH_TTL(h)==62);
    uint16_t mapped=*(uint16_t*)(c5.to_outside.data+20+(proto==IP_PROTO_ICMP?4:0));
    len=make(data,proto,remote,addr("192.168.1.10"),proto==IP_PROTO_ICMP?mapped:target,mapped,proto==IP_PROTO_TCP?(TCP_SYN|TCP_ACK):ICMP_ER);
    before=c5.to_inside.count;c5_inject(0,data,len);CHECK(c5.to_inside.count==before+1);validate(&c5.to_inside);
    CHECK(((struct ip_hdr*)c5.to_inside.data)->dest.addr==addr("10.7.0.2"));
    before=s3.to_inside.count;inject(&s3,&s3.outside,c5.to_inside.data,c5.to_inside.size);CHECK(s3.to_inside.count==before+1);validate(&s3.to_inside);
    h=(void*)s3.to_inside.data;CHECK(h->src.addr==remote);CHECK(h->dest.addr==client);CHECK(IPH_TTL(h)==62);
    CHECK(*(uint16_t*)(s3.to_inside.data+20+(proto==IP_PROTO_ICMP?4:2))==source);
    if(proto==IP_PROTO_UDP)CHECK(!memcmp(s3.to_inside.data+28,"DNS!",4));
    if(proto==IP_PROTO_ICMP)CHECK(!memcmp(s3.to_inside.data+28,"PING",4));
}
int main(void){
    lwip_init();make_netif(&s3.inside,&s3.to_inside,"192.168.4.1","255.255.255.0");make_netif(&s3.outside,&s3.to_outside,"10.7.0.2","255.255.255.252");
    make_netif(&c5.inside,&c5.to_inside,"10.7.0.1","255.255.255.252");make_netif(&c5.outside,&c5.to_outside,"192.168.1.10","255.255.255.0");
    int channel[2];CHECK(socketpair(AF_UNIX,SOCK_SEQPACKET,0,channel)==0);
    pid_t child=fork();CHECK(child>=0);
    if(child==0){close(channel[0]);peer=channel[1];c5_process();}
    close(channel[1]);peer=channel[0];
    activate(&s3);CHECK(ip_napt_enable_netif(&s3.inside,1));
    roundtrip(IP_PROTO_TCP,41001);roundtrip(IP_PROTO_UDP,41002);roundtrip(IP_PROTO_ICMP,41);
    activate(&s3);ip4_addr_t client={addr("192.168.4.2")};CHECK(ip4_route(&client)==&s3.inside);
    uint8_t data[128];size_t len=make(data,IP_PROTO_TCP,addr("9.9.9.9"),addr("10.7.0.2"),lwip_htons(443),lwip_htons(59999),TCP_SYN|TCP_ACK);
    unsigned before=s3.to_inside.count;inject(&s3,&s3.outside,data,len);CHECK(s3.to_inside.count==before); // no unsolicited inbound forwarding
    activate(&s3);CHECK(ip_napt_enable_netif(&s3.inside,0));CHECK(!s3.inside.napt);
    CHECK(ip_napt_enable_netif(&s3.inside,1));roundtrip(IP_PROTO_TCP,42001);roundtrip(IP_PROTO_UDP,42002);
    activate(&s3);CHECK(ip_napt_enable_netif(&s3.inside,0));
    close(peer);int status;CHECK(waitpid(child,&status,0)==child);CHECK(WIFEXITED(status) && WEXITSTATUS(status)==0);
    printf("ap_lwip: %u checks passed (real IDF IPv4 + two-hop TCP/UDP/ICMP NAPT)\n",checks);
    return 0;
}
