/* RTC epoch regression with host and big-endian guest inputs.
 * Expected tick constants use Python datetime as an independent oracle.
 * Memory notification shims are inactive in this single-thread fixture. */
#include "libs/system/cellRtc.h"
#include <stdint.h>
#include <stdio.h>

static uint8_t memory[0x10100];
uint8_t* vm_base=memory;
int g_resv_store_active;
uint32_t g_ww_lo,g_ww_hi;
void ppu_resv_break_store(uint64_t ea){(void)ea;}
void ps3_ww_report_inline(uint32_t a,uint64_t v,int w){(void)a;(void)v;(void)w;}
void spu_lockline_lock(void){}
void spu_lockline_unlock(void){}
void spu_coh_notify_write(uint32_t a){(void)a;}

int main(void)
{
    const CellRtcDateTime dates[]={
        {1,1,1,0,0,0,0},
        {1,1,1,0,0,1,0},
        {4,2,29,12,34,56,123456},
        {100,3,1,0,0,0,0},
        {400,2,29,0,0,0,0},
        {1582,10,15,0,0,0,0},
        {1600,2,29,0,0,0,0},
        {1900,3,1,0,0,0,0},
        {1970,1,1,0,0,0,0},
        {2000,2,29,0,0,0,0},
        {2038,1,19,3,14,8,0},
        {2400,2,29,0,0,0,0},
        {9999,12,31,23,59,59,999999},
    };
    const uint64_t expected[]={0ull,1000000ull,99750896123456ull,3129235200000000ull,12596256000000000ull,49916304000000000ull,50464598400000000ull,59931705600000000ull,62135596800000000ull,63087379200000000ull,64283080448000000ull,75710160000000000ull,315537897599999999ull};
    unsigned failures=0;
    for(unsigned i=0;i<sizeof(dates)/sizeof(dates[0]);++i){
        CellRtcTick tick={0};
        int rc=cellRtcGetTick(&dates[i],&tick);
        printf("host case=%u rc=%d tick=%llu expected=%llu\n",i,rc,
            (unsigned long long)tick.tick,(unsigned long long)expected[i]);
        failures+=(rc!=0 || tick.tick!=expected[i]);
        const uint16_t fields[]={dates[i].year,dates[i].month,dates[i].day,
            dates[i].hour,dates[i].minute,dates[i].second};
        for(unsigned n=0;n<6;++n){
            memory[0x10000+n*2]=fields[n]>>8;
            memory[0x10001+n*2]=fields[n]&255;
        }
        for(unsigned n=0;n<4;++n)memory[0x1000c+n]=(uint8_t)(dates[i].microsecond>>(24-8*n));
        rc=cellRtcGetTick((const CellRtcDateTime*)(uintptr_t)0x10000,
                         (CellRtcTick*)(uintptr_t)0x10020);
        uint64_t actual=0;
        for(unsigned n=0;n<8;++n)actual=(actual<<8)|memory[0x10020+n];
        printf("guest case=%u rc=%d tick=%llu expected=%llu\n",i,rc,
            (unsigned long long)actual,(unsigned long long)expected[i]);
        failures+=(rc!=0 || actual!=expected[i]);
    }
    const CellRtcDateTime invalid[]={{0,1,1,0,0,0,0},{10000,1,1,0,0,0,0},
        {2000,0,1,0,0,0,0},{2000,13,1,0,0,0,0},{2000,1,0,0,0,0,0},
        {1900,2,29,0,0,0,0},{2000,4,31,0,0,0,0},{2000,1,1,24,0,0,0},
        {2000,1,1,0,60,0,0},{2000,1,1,0,0,60,0},{2000,1,1,0,0,0,1000000}};
    for(unsigned i=0;i<sizeof(invalid)/sizeof(invalid[0]);++i){
        CellRtcTick tick={123};
        failures+=(cellRtcGetTick(&invalid[i],&tick)!=CELL_EINVAL || tick.tick!=123);
    }
    CellRtcDateTime dt={1,1,1,0,0,0,0};
    CellRtcTick tick={123};
    failures+=(cellRtcGetTick(NULL,&tick)!=CELL_EINVAL || tick.tick!=123);
    failures+=(cellRtcGetTick(&dt,NULL)!=CELL_EINVAL);
    return failures?1:0;
}
