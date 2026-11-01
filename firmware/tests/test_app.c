#include "ppg_app.h"
#include "ppg_platform.h"
#include "ppg_protocol.h"
#include "maxm86161.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t now, busy_until, feeds, rx_errors;
static bool stuck, power, fail_fifo, recover_ok, fail_apply;
static unsigned probe_calls, apply_calls, start_calls, stop_calls, recover_calls;
static uint8_t profile_mask;
static unsigned fifo_items;
static uint8_t rx[4096];
static size_t rx_head, rx_tail;
static struct { uint8_t body[108]; size_t len; uint32_t at, done; } sent[140000];
static unsigned sent_count;

/* 시험 전용 프레임 해제기는 MCU 요청 디코더와 독립된 구현이다. */
static size_t unpack(const uint8_t *wire, size_t len, uint8_t *out)
{
    size_t r=0, w=0;
    assert(len>1 && wire[len-1]==0);
    --len;
    while (r<len) {
        unsigned code=wire[r++];
        assert(code && r+code-1<=len);
        for (unsigned i=1; i<code; ++i) out[w++]=wire[r++];
        if (code!=255 && r<len) out[w++]=0;
    }
    assert(w>=12);
    assert(ppg_crc16(out,w-2)==ppg_get_u16(out+w-2));
    return w;
}

void platform_init(void) {}
uint32_t platform_millis(void) { return now; }
uint8_t platform_reset_reason(void) { return 1; }
void platform_idle(void) {}
void platform_watchdog_feed(void) { ++feeds; }
void platform_sensor_power(bool enabled) { power=enabled; }
void platform_delay_ms(uint32_t ms) { now+=ms; }
bool platform_i2c_read(uint8_t a,uint8_t r,uint8_t *d,size_t n)
{ (void)a; (void)r; (void)d; (void)n; return false; }
bool platform_i2c_write(uint8_t a,uint8_t r,const uint8_t *d,size_t n)
{ (void)a; (void)r; (void)d; (void)n; return false; }
bool platform_i2c_recover(void) { return true; }
bool platform_uart_tx_busy(void) { return stuck || (int32_t)(now-busy_until)<0; }
bool platform_uart_send(const uint8_t *data,size_t len)
{
    assert(!platform_uart_tx_busy());
    assert(sent_count<140000);
    sent[sent_count].len=unpack(data,len,sent[sent_count].body);
    sent[sent_count].at=now;
    busy_until=now+(uint32_t)((len*40+999)/1000);
    sent[sent_count].done=busy_until;
    ++sent_count;
    return true;
}
bool platform_uart_rx_pop(uint8_t *byte)
{
    if (rx_head==rx_tail) return false;
    *byte=rx[rx_head++]; return true;
}
uint32_t platform_uart_rx_errors(void) { return rx_errors; }
bool maxm_probe(void) { ++probe_calls; power=true; return true; }
uint8_t maxm_profile_mask(void) { return profile_mask; }
bool maxm_config_valid(const uint8_t config[12])
{ return profile_mask!=0 && config[0]==1 && config[1]==0 && config[7]==1; }
bool maxm_apply(const uint8_t config[12])
{ (void)config; ++apply_calls; if (fail_apply) { fail_apply=false; return false; } return true; }
bool maxm_start(void) { ++start_calls; fifo_items=0; return true; }
bool maxm_stop(uint32_t *discarded)
{ ++stop_calls; *discarded=fifo_items; fifo_items=0; return true; }
bool maxm_recover(const uint8_t config[12])
{ (void)config; ++recover_calls; return recover_ok; }
bool maxm_read_fifo(uint8_t raw[96],uint8_t *count,uint8_t *ovf,uint8_t *level)
{
    if (fail_fifo) { fail_fifo=false; return false; }
    *level=(uint8_t)fifo_items;
    *count=(uint8_t)(fifo_items>32 ? 32 : fifo_items);
    *ovf=0;
    memset(raw,0x31,(size_t)*count*3);
    fifo_items-=*count;
    return true;
}

static void tick(unsigned n)
{ for (unsigned i=0;i<n;++i) { ppg_app_step(); ++now; } }
static void reset(void)
{
    now=0; busy_until=0; feeds=0; rx_errors=0;
    stuck=false; power=false; fail_fifo=false; recover_ok=true; fail_apply=false;
    probe_calls=0; apply_calls=0; start_calls=0; stop_calls=0; recover_calls=0;
    fifo_items=0; profile_mask=7; rx_head=rx_tail=0; sent_count=0;
    ppg_app_init(); tick(10);
    assert(sent_count==1 && sent[0].body[0]==PPG_TYPE_EVENT && sent[0].body[8]==1);
}
static void request(uint16_t id,uint8_t opcode,const uint8_t *payload,uint8_t len)
{
    uint8_t wire[62];
    size_t n=ppg_control_encode(PPG_TYPE_REQUEST,id,0,opcode,0,payload,len,wire,sizeof(wire));
    if (rx_head==rx_tail) rx_head=rx_tail=0;
    assert(n && rx_tail+n<=sizeof(rx));
    memcpy(rx+rx_tail,wire,n); rx_tail+=n;
}
static const uint8_t *reply(uint16_t id,uint8_t opcode)
{
    for (unsigned i=sent_count;i>0;--i) {
        uint8_t *b=sent[i-1].body;
        if (b[0]==PPG_TYPE_RESPONSE && ppg_get_u16(b+1)==id && b[8]==opcode) return b;
    }
    assert(!"응답 없음"); return NULL;
}
static void configure_start(void)
{
    const uint8_t config[12]={1,0,0,1,1,1,0,1,0,0,0,0};
    uint8_t id[4]={1,0,0,0};
    request(1,0x10,config,12); tick(10);
    assert(reply(1,0x10)[9]==0);
    request(2,0x20,id,4);
    ppg_app_step();
    assert(start_calls==0);
    tick(10);
    assert(reply(2,0x20)[9]==0 && start_calls==1);
}

static void test_idle_and_gate(void)
{
    reset(); profile_mask=0;
    tick(5000); assert(feeds>=5000 && start_calls==0);
    request(1,2,NULL,0); tick(5);
    assert(reply(1,2)[15]==0);
    uint8_t config[12]={1,0,0,1,1,1,0,1};
    request(2,0x10,config,12); tick(5);
    assert(reply(2,0x10)[9]==3 && apply_calls==0);
    uint8_t sid[4]={0};
    request(3,0x21,sid,4); tick(5);
    const uint8_t *b=reply(3,0x21);
    assert(b[9]==0 && b[7]==24 && ppg_get_u16(b+14)==0xffff);
}

static void test_sessions_and_duplicates(void)
{
    reset(); configure_start();
    uint8_t id[4]={1,0,0,0};
    request(2,0x20,id,4); tick(5);
    assert(start_calls==1 && ppg_get_u32(reply(2,0x20)+10)==1);
    id[0]=2; request(2,0x20,id,4); tick(5);
    assert(reply(2,0x20)[9]==8 && start_calls==1);
    uint8_t config[12]={1,0,0,1,1,1,0,1};
    request(3,0x10,config,12); tick(5);
    assert(reply(3,0x10)[9]==4);
    fifo_items=64; tick(6);
    id[0]=1; request(4,0x21,id,4); tick(30);
    const uint8_t *b=reply(4,0x21);
    assert(b[9]==0 && b[7]==24 && ppg_get_u32(b+18)==2);
    unsigned stop_index=0;
    for (unsigned i=0;i<sent_count;++i) {
        if (sent[i].body[0]==PPG_TYPE_DATA) assert(i<sent_count-1);
        if (sent[i].body[0]==PPG_TYPE_RESPONSE && sent[i].body[8]==0x21) stop_index=i;
    }
    assert(stop_index!=0 && sent[stop_index-1].done<=sent[stop_index].at);
    unsigned count=sent_count; fifo_items=32; tick(20);
    assert(sent_count==count);
    request(5,0x21,id,4); tick(5);
    assert(memcmp(reply(4,0x21)+10,reply(5,0x21)+10,24)==0 && stop_calls==1);
}

static void test_recovery_boundary(void)
{
    reset(); configure_start();
    fifo_items=32; tick(6);
    fail_fifo=true; tick(30);
    assert(recover_calls==1 && start_calls==2);
    unsigned restart=0;
    for (unsigned i=0;i<sent_count;++i)
        if(sent[i].body[0]==PPG_TYPE_EVENT && sent[i].body[8]==2) restart=i;
    assert(restart && ppg_get_u32(sent[restart].body+14)==1);
    fifo_items=1; tick(10);
    assert(sent[sent_count-1].body[0]==PPG_TYPE_DATA);
    assert(sent[sent_count-1].at>=sent[restart].done);
    assert(ppg_get_u16(sent[sent_count-1].body+1)==1);
    assert((sent[sent_count-1].body[9]&10)==10);
    recover_ok=false; fail_fifo=true; tick(30);
    assert(sent[sent_count-1].body[8]==3 && !power);
    uint8_t sid[4]={1}; request(3,0x21,sid,4); tick(20);
    request(4,3,NULL,0); tick(5);
    const uint8_t *b=reply(4,3);
    assert(b[10]==0 && (b[11]&1)==0);
}

static void test_stop_busy_and_configuration_recovery(void)
{
    reset(); configure_start();
    fifo_items=128; tick(6);
    uint8_t sid[4]={1}; request(3,0x21,sid,4);
    ppg_app_step();
    /* STOP 중 이전 완료 START를 재전송해도 과거 성공 응답을 재생하지 않는다. */
    request(2,0x20,sid,4); tick(6);
    assert(reply(2,0x20)[9]==4 && start_calls==1);
    tick(30); assert(reply(3,0x21)[9]==0 && stop_calls==1);

    reset();
    uint8_t config[12]={1,0,0,1,1,1,0,1};
    fail_apply=true; request(1,0x10,config,12); tick(10);
    assert(reply(1,0x10)[9]==6 && !power);
    uint8_t zero[4]={0}; request(2,0x21,zero,4); tick(10);
    unsigned probes=probe_calls;
    request(3,0x10,config,12); tick(10);
    assert(reply(3,0x10)[9]==0 && power && probe_calls==probes+1);
    /* 유효한 이전 설정은 적용 실패 뒤 복구하고 config_id를 유지한다. */
    fail_apply=true; request(4,0x10,config,12); tick(10);
    assert(reply(4,0x10)[9]==6);
    request(5,4,NULL,0); tick(10);
    assert(reply(5,4)[9]==0 && ppg_get_u32(reply(5,4)+10)==1);
}

static void test_queue_overflow_and_faults(void)
{
    reset(); configure_start();
    fifo_items=128; tick(5);
    fifo_items=128; tick(5);
    tick(25);
    request(3,3,NULL,0); tick(5);
    const uint8_t *b=reply(3,3);
    assert(ppg_get_u32(b+34)>0 && b[52]==4);
    unsigned before=sent_count;
    const uint8_t broken[]={2,0xff,0};
    memcpy(rx+rx_tail,broken,sizeof(broken)); rx_tail+=sizeof(broken);
    tick(5); assert(sent_count==before);
    request(4,3,NULL,0); tick(5);
    assert(ppg_get_u32(reply(4,3)+42)==1);
    fifo_items=32;
    for (unsigned i=0;i<6 && !platform_uart_tx_busy();++i) tick(1);
    assert(platform_uart_tx_busy());
    stuck=true;
    tick(105); uint32_t saved=feeds; tick(20);
    assert(!power && feeds==saved);
}

static void test_maximum_load_model(void)
{
    reset(); configure_start();
    /* 4700.16 FIFO 항목/s, 5ms 폴링, 250000 baud, STATUS 1Hz의 10분 모형.
       I2C/CPU/실제 발진기 지연은 이 모형에 없으며 실물 시험을 대체하지 않는다. */
    uint32_t fractional=0;
    uint16_t tid=10;
    for (unsigned ms=0;ms<600000;++ms) {
        fractional+=470016;
        fifo_items+=fractional/100000;
        fractional%=100000;
        if (ms%1000==0) request(tid++,3,NULL,0);
        tick(1);
    }
    request(tid++,3,NULL,0); tick(10);
    const uint8_t *status=reply((uint16_t)(tid-1),3);
    assert(ppg_get_u32(status+30)==0); /* 센서 손실 */
    assert(ppg_get_u32(status+34)==0); /* 송신 큐 폐기 */
    assert(ppg_get_u32(status+42)==0); /* 수신 오류 */
    uint16_t expected=0;
    unsigned packets=0;
    for (unsigned i=0;i<sent_count;++i) {
        if (sent[i].body[0]!=PPG_TYPE_DATA) continue;
        assert(ppg_get_u16(sent[i].body+1)==expected++);
        assert(sent[i].body[7]<=32 && sent[i].body[9]==0);
        ++packets;
    }
    assert(packets>=119990 && packets<=120010);
    uint8_t sid[4]={1}; request(tid,0x21,sid,4); tick(30);
    assert(reply(tid,0x21)[9]==0);
}

int main(void)
{
    test_idle_and_gate();
    test_sessions_and_duplicates();
    test_recovery_boundary();
    test_stop_busy_and_configuration_recovery();
    test_queue_overflow_and_faults();
    test_maximum_load_model();
    puts("상태·중복·세션 경계·복구·큐 손실·워치독 시험 통과");
    return 0;
}
