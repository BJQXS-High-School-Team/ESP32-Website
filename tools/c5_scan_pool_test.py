"""Exercise the production C5 transmit pool with a deterministic SDIO consumer."""
from pathlib import Path
import re
import subprocess
import tempfile

root = Path(__file__).resolve().parents[1]
source = (root / "firmware/c5/main/sdio_link.c").read_text(encoding="utf8")
start = source.index("// --- transmit")
end = source.index("// --- receive", start)
slots = int(re.search(r"#define LINK_TX_SLOTS\s+(\d+)", source)[1])
# A burst of 32 scan events followed by the completion ACK. Model one freed
# slot per tick, then stop the consumer entirely and verify the wait bound.
prefix = r"""
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <assert.h>
#include "proto_codec.h"
typedef int esp_err_t;
typedef unsigned TickType_t;
typedef int portMUX_TYPE;
#define portMUX_INITIALIZER_UNLOCKED 0
#define portENTER_CRITICAL(x) ((void)x)
#define portEXIT_CRITICAL(x) ((void)x)
#define LINK_TX_SLOTS SLOT_COUNT
#define ESP_OK 0
#define ESP_ERR_NO_MEM 1
#define ESP_ERR_INVALID_ARG 2
#define ESP_ERR_INVALID_SIZE 3
#define pdMS_TO_TICKS(ms) (ms)
#define counters_bump(a,b) ((void)0)
typedef struct {uint8_t data[PROTO_MAX_FRAME];bool in_use;} link_tx_slot_t;
static link_tx_slot_t s_tx_slots[LINK_TX_SLOTS];
static unsigned ticks,rd,wr,drain;
static void* fifo[64];
static TickType_t xTaskGetTickCount(void){return ticks;}
static void vTaskDelay(int n){ticks+=n;}
static int sdio_slave_send_get_finished(void **out,int wait){
 if(!drain || rd==wr || rd>=ticks) return 1;
 *out=fifo[rd++];return 0;
}
static int sdio_slave_send_queue(void *buf,size_t n,void* slot,unsigned wait){
 assert(wr-rd<16);fifo[wr++]=slot;return 0;
}
"""
main = r"""
int main(void){
 uint8_t buf[PROTO_MAX_FRAME+4]={0};
 proto_scan_entry_t entry={0};proto_ack_t ack={0};
 drain=1;
 int ok=0;
 for(int i=0;i<32;i++)ok+=!link_send_msg(buf,sizeof(buf),PROTO_MSG_EVT_SCAN,7,&entry,sizeof(entry),150);
 int final=link_send_msg(buf,sizeof(buf),PROTO_MSG_ACK,7,&ack,sizeof(ack),1000);
 printf("entries=%d ack_rc=%d ticks=%u\n",ok,final,ticks);

 assert(ok==32 && final==0);
 drain=0;
 unsigned before=ticks;
 assert(link_send_msg(buf,sizeof(buf),PROTO_MSG_ACK,7,&ack,sizeof(ack),1000)==ESP_ERR_NO_MEM);
 assert(ticks-before==1000);
 assert(link_send_msg(buf,sizeof(buf),PROTO_MSG_HEARTBEAT,7,&ack,sizeof(ack),50)==ESP_ERR_NO_MEM);
 assert(ticks-before==1000);
 return 0;
}
"""
with tempfile.TemporaryDirectory() as tmp:
    test = Path(tmp) / "scan.c"
    exe = Path(tmp) / "scan.exe"
    test.write_text(prefix + source[start:end] + main, encoding="utf8")
    subprocess.run(["gcc", "-std=c11", "-DSLOT_COUNT=" + str(slots), "-Iprotocol",
                    str(test), "protocol/proto_codec.c", "-o", str(exe)], cwd=root, check=True)
    subprocess.run([str(exe)], check=True)
