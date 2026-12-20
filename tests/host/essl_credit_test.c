// Compile the actual vendored driver against a deterministic register model.
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "../../vendor/essl/essl_sdio.c"
#include <stdio.h>
static uint32_t token;
static unsigned reads,writes,fail_write;
static esp_err_t read_error;
static size_t transferred;
esp_err_t sdmmc_io_read_byte(sdmmc_card_t*c,uint32_t f,uint32_t a,uint8_t*v){*v=2;return ESP_OK;}
esp_err_t sdmmc_io_write_byte(sdmmc_card_t*c,uint32_t f,uint32_t a,uint8_t v,uint8_t*o){if(o)*o=v;return ESP_OK;}
esp_err_t sdmmc_io_read_bytes(sdmmc_card_t*c,uint32_t f,uint32_t a,void*v,size_t n){
    ++reads; if(read_error)return read_error;
    assert(a==HOST_SLC0HOST_TOKEN_RDATA_REG && n==4);
    uint32_t raw=token<<16; memcpy(v,&raw,4); return ESP_OK;
}
esp_err_t sdmmc_io_write_bytes(sdmmc_card_t*c,uint32_t f,uint32_t a,const void*v,size_t n){
    ++writes; if(writes==fail_write)return ESP_ERR_TIMEOUT;
    assert(n%4==0 && a>=ESSL_CMD53_END_ADDR-8192 && a<ESSL_CMD53_END_ADDR);
    transferred+=n; return ESP_OK;
}
esp_err_t sdmmc_io_write_blocks(sdmmc_card_t*c,uint32_t f,uint32_t a,const void*v,size_t n){
    assert(n%512==0);return sdmmc_io_write_bytes(c,f,a,v,n);
}
esp_err_t sdmmc_io_read_blocks(sdmmc_card_t*c,uint32_t f,uint32_t a,void*v,size_t n){return ESP_FAIL;}
esp_err_t sdmmc_io_wait_int(sdmmc_card_t*c,uint32_t w){return ESP_OK;}
#define CHECK(e) do{++checks;if(!(e)){fprintf(stderr,"FAIL line %d: %s\n",__LINE__,#e);return 1;}}while(0)
int main(void){
    unsigned checks=0;
    sdmmc_card_t card={0}; essl_handle_t h=NULL;
    essl_sdio_config_t cfg={.card=&card,.recv_buffer_size=512};
    CHECK(essl_sdio_init_dev(&h,&cfg)==ESP_OK);
    essl_sdio_context_t* ctx=h->args;
    uint8_t data[4096]={0};
    token=16;
    CHECK(essl_sdio_send_packet_reserved(h,data,4096,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==8 && reads==1 && writes==1);
    CHECK(essl_sdio_send_packet_reserved(h,data,3072,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==14 && reads==1); // no redundant token read
    unsigned before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,data,4,2)==ESP_ERR_NOT_FOUND);
    CHECK(writes==before && ctx->tx_sent_buffers==14 && reads==2);
    CHECK(essl_sdio_send_packet(ctx,data,12,0)==ESP_OK); // reserved control credit
    CHECK(ctx->tx_sent_buffers==15);
    token=18; // slave returns two descriptors
    CHECK(essl_sdio_send_packet_reserved(h,data,512,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==16 && reads==3);
    // Cumulative hardware token wraps every 4096 descriptors.
    ctx->tx_sent_buffers=4094;ctx->tx_sent_buffers_latest=4094;token=8;
    CHECK(essl_sdio_send_packet_reserved(h,data,4096,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==4102);
    before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,data,512,2)==ESP_ERR_NOT_FOUND);
    CHECK(writes==before);
    // A register error must not touch the packet FIFO.
    read_error=ESP_ERR_TIMEOUT;
    CHECK(essl_sdio_send_packet_reserved(h,data,512,2)==ESP_ERR_TIMEOUT);
    CHECK(writes==before);read_error=ESP_OK;
    // Full-size Ethernet packet: blocks followed by the padded tail.
    token=32;before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,data,1556,2)==ESP_OK);
    CHECK(writes==before+2);
    // Mid-packet failure propagates; caller must reset before another write.
    size_t sent=ctx->tx_sent_buffers;fail_write=writes+2;token=48;
    CHECK(essl_sdio_send_packet_reserved(h,data,1556,2)==ESP_ERR_TIMEOUT);
    CHECK(ctx->tx_sent_buffers==sent);fail_write=0;
    before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,NULL,4,2)==ESP_ERR_INVALID_ARG);
    CHECK(essl_sdio_send_packet_reserved(h,data,0,2)==ESP_ERR_INVALID_ARG);
    CHECK(essl_sdio_send_packet_reserved(NULL,data,4,2)==ESP_ERR_INVALID_ARG);
    CHECK(writes==before);
    CHECK(essl_sdio_deinit_dev(h)==ESP_OK);
    // New peer: one MTU packet consumes ONE RX descriptor, not four. The
    // credit ring remains measured in negotiated buffers, never 512B blocks.
    cfg.recv_buffer_size=2048;
    CHECK(essl_sdio_init_dev(&h,&cfg)==ESP_OK);ctx=h->args;
    uint8_t burst[8192]={0}; token=16;before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,burst,sizeof burst,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==4 && writes==before+1);
    CHECK(essl_sdio_send_packet_reserved(h,burst,1556,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==5);
    CHECK(essl_sdio_send_packet_reserved(h,burst,sizeof burst,2)==ESP_OK);
    CHECK(essl_sdio_send_packet_reserved(h,burst,sizeof burst,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==13);
    CHECK(essl_sdio_send_packet_reserved(h,burst,1556,2)==ESP_OK);
    CHECK(ctx->tx_sent_buffers==14);before=writes;
    CHECK(essl_sdio_send_packet_reserved(h,burst,4,2)==ESP_ERR_NOT_FOUND);
    CHECK(writes==before && ctx->tx_sent_buffers==14);
    CHECK(essl_sdio_send_packet(ctx,burst,12,0)==ESP_OK);
    token=20;
    CHECK(essl_sdio_send_packet_reserved(h,burst,1556,2)==ESP_OK);
    CHECK(essl_sdio_deinit_dev(h)==ESP_OK);
    printf("PASS essl_credit (%u checks, actual ESSL driver, reserve/backpressure/wrap/errors)\n",checks);
    return 0;
}
