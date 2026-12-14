/* Shared finite external time environment. No game function is replaced.
 * A nanosecond timeline drives distinct QPC ticks and TSC cycle units.
 * Production timing must provide real monotonic samples (SH2 now_ns).
 */
#ifndef RECORD_FIXTURE_H
#include "record_stubs.h"
#endif
#include <time.h>
#ifndef CPP_SERVICE_ROW
#define CPP_SERVICE_FULL() (cpp_service_count==CPP_SERVICE_CAPACITY)
#define CPP_SERVICE_ROW() (cpp_services[cpp_service_count++])
#endif
static uint32_t timing_index,timing_site,timing_saved[10],timing_active;
static uint64_t timing_expected;
static int timing_valid_now(void);
/* The table is checked again only when its bytes changed: the check divides 128-bit numbers for
 * every row, and it runs on every clock read (a twentieth of the game's time, 2026-11-20). */
static int timing_valid(void) {
    static uint8_t seen[32+8*64];static int seen_valid=-1;
    const uint32_t base=PROCESS_CRT+0x300;
    if(!process_access(base,sizeof seen,1))return timing_valid_now();
    if(seen_valid>=0&&!memcmp(seen,(const void *)XBOX_PTR(base),sizeof seen))return seen_valid;
    memcpy(seen,(const void *)XBOX_PTR(base),sizeof seen);
    return seen_valid=timing_valid_now();
}
static int timing_valid_now(void) {
    uint32_t base=PROCESS_CRT+0x300,qhz=MEM32(base+4),thz=MEM32(base+8),count=MEM32(base+12);
    if(MEM32(base)!=0x54494d45u || !qhz || !thz || !count || count>64u)return 0;
    uint64_t qb=MEM32(base+16)|((uint64_t)MEM32(base+20)<<32);
    uint64_t prev=0;__uint128_t first_cycles=0,last_cycles=0,last_q=0;
    if(qb>>63)return 0;
    for(uint32_t i=0;i<count;i++) {
        uint64_t t=MEM32(base+32+8*i)|((uint64_t)MEM32(base+36+8*i)<<32);
        if((t>>63) || (i && t<=prev))return 0;
        __uint128_t q=(__uint128_t)t*qhz/1000000000u+qb;
        __uint128_t cycles=(__uint128_t)t*thz/1000000000u;
        if(q>=((__uint128_t)1<<63) || (i && (q<=last_q || cycles<=last_cycles)))return 0;
        if(!i)first_cycles=cycles;
        last_q=q;last_cycles=cycles;prev=t;
    }
    return last_cycles-first_cycles<((__uint128_t)1<<63);
}
/* Time of clock sample `index` in nanoseconds; `*ok` is cleared when there is none.
 * The table holds the first samples. In the whole-game program the clock then goes on by
 * the table's last step for every further sample (1 ms with the "engine" profile), so a
 * run of any length stays repeatable. It is a virtual clock: it counts clock reads, not
 * real time. Real time is for interactive play (roadmap M5). */
static uint64_t timing_sample(uint32_t index,int *ok) {
    const uint32_t base=PROCESS_CRT+0x300,count=MEM32(base+12);
    if(index<count)return MEM32(base+32+8*index)|((uint64_t)MEM32(base+36+8*index)<<32);
#ifdef SH2_WHOLE_GAME
    /* PSYNX_REAL_CLOCK=1 (interactive play, on in the Switch build): samples after the table follow
     * the host's monotonic clock from the moment the first of them is read, on from the table's
     * last value. Each index keeps the value it was first given (GetTickCount and timeGetTime
     * re-read the latest sample), and values rise by at least 1 ns. The values are crossings,
     * recorded like any other, so such a run can still be checked against the original code. */
    static int real_clock=-1;
    if(real_clock<0){const char *r=getenv("PSYNX_REAL_CLOCK");real_clock=r&&*r=='1';}
    if(real_clock && count>=1u) {
        static uint32_t memo_index[4]={UINT32_MAX,UINT32_MAX,UINT32_MAX,UINT32_MAX};
        static uint64_t memo_value[4],origin_host,previous,host_before,host_away;
        static uint32_t newest=UINT32_MAX;
        for(unsigned i=0;i<4;i++)if(memo_index[i]==index)return memo_value[i];
        if(newest!=UINT32_MAX && index<newest){*ok=0;return 0;} /* an old sample no longer kept */
        struct timespec now;clock_gettime(CLOCK_MONOTONIC,&now);
        const uint64_t host=(uint64_t)now.tv_sec*1000000000u+(uint64_t)now.tv_nsec;
        const uint64_t last=MEM32(base+32+8*(count-1u))|((uint64_t)MEM32(base+36+8*(count-1u))<<32);
        if(newest==UINT32_MAX){origin_host=host;previous=last;host_before=host;}
        /* Sleep and the HOME menu: the console freezes the program while its clock runs on. A step
         * of more than a minute between two reads is taken as such time away (loads are shorter:
         * the longest seen, entering the camp, read no clock for 25 s), and the game is shown
         * 100 ms for it, as one long frame. Shown whole, 780 s at once reached a pow whose result
         * underflowed (0.1 to the power 312 at 0x6AE631, owner's Switch 0.5.9-fix1 log,
         * 2026-12-14), and the game's timers would run on by all the time away. */
        const uint64_t away_after=60000000000u,away_shown=100000000u;
        if(host-host_before>away_after){
            host_away+=host-host_before-away_shown;
            fprintf(stderr,"clock: %.1f s between two clock reads (sleep or the HOME menu); the game is shown %.1f s\n",
                    (double)(host-host_before)/1e9,(double)away_shown/1e9);
        }
        host_before=host;
        uint64_t t=last+(host-origin_host-host_away);
        if(t<=previous)t=previous+1u;
        if(t>=((uint64_t)1<<62)){*ok=0;return 0;}
        previous=t;newest=index;
        memo_index[index&3u]=index;memo_value[index&3u]=t;
        return t;
    }
    if(count>=2u) {
        const uint64_t last=MEM32(base+32+8*(count-1u))|((uint64_t)MEM32(base+36+8*(count-1u))<<32);
        const uint64_t before=MEM32(base+32+8*(count-2u))|((uint64_t)MEM32(base+36+8*(count-2u))<<32);
        const __uint128_t t=(__uint128_t)last+(__uint128_t)(last-before)*(index-count+1u);
        if(t<((__uint128_t)1<<62))return (uint64_t)t;
    }
#endif
    *ok=0;return 0;
}
static uint64_t timing_value(uint32_t site,uint32_t kind) {
    uint32_t base=PROCESS_CRT+0x300;int ok=1;
    if(!timing_valid() || timing_index==UINT32_MAX)lock_stop_at(kind==2?9:8,kind==2?site:process_crt_target);
    uint64_t t=timing_sample(timing_index,&ok);
    if(!ok)lock_stop_at(kind==2?9:8,kind==2?site:process_crt_target);
    uint32_t hz=MEM32(base+(kind==1?4:8)),offset=kind==1?16:24;
    uint64_t epoch=MEM32(base+offset)|((uint64_t)MEM32(base+offset+4)<<32);
    uint64_t result=(uint64_t)((__uint128_t)t*hz/1000000000u+epoch);
    if(CPP_SERVICE_FULL())GUEST_GUARD_AT(91,site);
    uint32_t *row=CPP_SERVICE_ROW();
    row[0]=site;row[1]=g_esp;row[2]=timing_index++;row[3]=kind;row[4]=(uint32_t)result;row[5]=(uint32_t)(result>>32);
    return result;
}
void psychonauts_timing_begin(uint32_t site) {
    if(timing_active || !timing_valid())lock_stop_at(9,site);
    timing_site=site;timing_active=1;
    uint32_t r[10]={g_eax,g_ecx,g_edx,g_ebx,g_esp,g_ebp,g_esi,g_edi,(uint32_t)g_df,(uint32_t)g_fp_top};
    memcpy(timing_saved,r,sizeof r);
    rec_instruction_begin(REC_WHY_RDTSC,site);
}
uint64_t xbox_ReadTimeStampCounter(void) {
    if(!timing_active)exit(80);
    timing_expected=timing_value(timing_site,2);return timing_expected;
}
void psychonauts_timing_end(uint32_t site) {
    uint32_t r[10]={g_eax,g_ecx,g_edx,g_ebx,g_esp,g_ebp,g_esi,g_edi,(uint32_t)g_df,(uint32_t)g_fp_top};
    if(!timing_active || site!=timing_site || r[0]!=(uint32_t)timing_expected || r[2]!=(uint32_t)(timing_expected>>32))
        GUEST_GUARD_AT(80,site);
    for(unsigned i=1;i<10;i++)if(i!=2 && r[i]!=timing_saved[i])GUEST_GUARD_AT(80,site);
    timing_active=0;
    rec_instruction_end();
}
