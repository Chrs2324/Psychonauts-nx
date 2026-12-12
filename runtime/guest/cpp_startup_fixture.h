#ifndef RECORD_FIXTURE_H
#include "record_stubs.h"
#endif
#include <stdio.h>
#include <stdlib.h>
/* Name the failed guard: every exit stays fatal, the location goes to stderr only.
 * Switch diagnostics already redirect exit to startup_abort on the command line; keep that. */
#ifndef exit
#define exit(code) (fprintf(stderr,"guest guard exit %d at %s:%d\n",(int)(code),__FILE__,__LINE__),(exit)(code))
#endif
/* SH2 declares this hook but supplies no implementation in this reference.
 * The original-site guard stops first; this fallback never invents a counter. */
#ifndef SH2_GUEST_TIMING
uint64_t xbox_ReadTimeStampCounter(void) { exit(80); }
#endif
/* Actual CRT imports reached by generated original C++ code. No game bodies. */
#ifdef PROCESS_HEAP
#if defined(SH2_WHOLE_GAME) && defined(SH2_ENGINE_SERVICES)
static unsigned nonlocal_release_stack(uint32_t address, uint32_t size, int suspended_only);
#define GUEST_HEAP_ON_FREE(address, size) nonlocal_release_stack(address, size, 0)
#endif
#include "guest_heap.h"
#endif
#ifdef CPP_CREATEMUTEX
#define CPP_MUTEX_HANDLE_BASE 0x0f050400u
static struct {char name[260];uint32_t used,named,owner,count,references;} cpp_mutexes[16];
static uint32_t cpp_mutex_handle_object[32],cpp_mutex_handle_count;

#endif
static uint32_t cpp_block_hash=2166136261u;
static _Thread_local char *cpp_strtok_state;
static uint32_t cpp_virtual_reservation,cpp_counter_reads,cpp_virtual_count,cpp_virtual_table[256][2];
static const uint32_t cpp_functions[]={CPP_FUNCTIONS};
static uint32_t cpp_counts[CPP_FUNCTION_CAPACITY][2],cpp_services[CPP_SERVICE_CAPACITY][8],cpp_service_count;
/* The service log feeds the older full-replay comparison. With the whole game linked, runs
 * are checked by record and replay (roadmap D1) and can call far more services than the log
 * holds, so a full log stops growing instead of ending the run. */
static uint32_t cpp_service_overflow;
static int cpp_service_full(void) {
#ifdef SH2_WHOLE_GAME
    return 0;
#else
    return cpp_service_count==CPP_SERVICE_CAPACITY;
#endif
}
static uint32_t *cpp_service_row(void) {
    if(cpp_service_count<CPP_SERVICE_CAPACITY)return cpp_services[cpp_service_count++];
    static uint32_t scratch[8];
    cpp_service_overflow++;
    return scratch;
}
#define CPP_SERVICE_FULL() cpp_service_full()
#define CPP_SERVICE_ROW() cpp_service_row()
#ifdef SH2_GUEST_TIMING
#include "guest_timing_fixture.h"
#include "cpp_imports.inc"
#endif
#ifdef SH2_D3DX_CAMERA_PROJECTION
#include "d3dx_projection_fixture.h"
#endif
#ifdef SH2_D3DX_VECTOR_TRANSFORM
#include "d3dx_vector_fixture.h"
#ifdef SH2_D3DX_IDENTITY_ROTATION
#include "d3dx_rotation_fixture.h"
#endif
#endif
#ifdef SH2_D3DX_TRANSLATION_INVERSE
#include "d3dx_inverse_fixture.h"
#endif
#ifdef SH2_CRT_TRIG_SAMPLES
#include "crt_trig_fixture.h"
#ifdef CPP_CIATAN2
#include "crt_atan2_fixture.h"
#endif
#include "crt_projection_fixture.h"
#endif
#ifdef SH2_CRT_POW_HEMISPHERE
#include "crt_pow_hemisphere_fixture.h"
#endif
#ifdef SH2_CRT_EXP_FINITE
#include "crt_exp_fixture.h"
#endif
#ifdef SH2_CRT_POW_ONE
#include "crt_pow_fixture.h"
#endif

#ifdef SH2_TLS_SERVICES
#include "tls_fixture.h"
#endif
#ifdef SH2_CRT_CONTINUE
static int cpp_is_deferred(uint32_t va) {
    for(unsigned i=0;i<CPP_DEFERRED_COUNT;i++)if(cpp_deferred_targets[i]==va)return 1;
    return 0;
}
static void cpp_deferred_stop(void) {lock_stop_at(9,lock_manual_target);}
#endif
/* Every entry and exit of a start-up group function counts here. The table is in ascending
 * order (checked once), so a binary search finds the same row a linear one did; the linear
 * search over about 3,000 rows on every call was a large share of start-up time. */
static void cpp_function_trace(uint32_t va,unsigned phase) {
    enum {count=sizeof cpp_functions/sizeof *cpp_functions};
    static int sorted=-1;
    if(sorted<0){sorted=1;for(unsigned i=1;i<count;i++)if(cpp_functions[i-1]>=cpp_functions[i]){sorted=0;break;}}
    if(sorted){
        /* The row found last for this address: these run on every call of a start-up group
         * function, many of them hot in gameplay (about 1% of the game thread, 2026-11-22). */
        static uint32_t seen_va[4096],seen_row[4096];
        const unsigned key=(uint32_t)(va*0x9E3779B1u)>>20;
        if(seen_va[key]==va&&va){cpp_counts[seen_row[key]][phase]++;return;}
        unsigned low=0,high=count;
        while(low<high){const unsigned middle=low+(high-low)/2;if(cpp_functions[middle]<va)low=middle+1;else high=middle;}
        if(low<count&&cpp_functions[low]==va){seen_va[key]=va;seen_row[key]=low;cpp_counts[low][phase]++;return;}
    }else
        for(unsigned i=0;i<count;i++)
            if(cpp_functions[i]==va){cpp_counts[i][phase]++;return;}
    GUEST_GUARD_AT(80, phase ? 0 : va);
}
/* The same declared QEMU32 CPU environment as the original C probe.
 * Unicorn executes these additional CPUID instructions independently. */
/* Emitted before every instruction when a build is made for narrowing a replay mismatch. */
void psychonauts_step(uint32_t address) { rec_step(address); }
void psychonauts_cpp_cpuid(uint32_t site) {
    if(g_eax>1u)lock_stop_at(9,site);
    if(CPP_SERVICE_FULL())GUEST_GUARD_AT(91,site);
    uint32_t *row=CPP_SERVICE_ROW();
    row[0]=site;row[1]=g_esp;row[2]=g_eax;row[3]=g_ecx;
    rec_instruction_begin(REC_WHY_CPUID,site);
    const uint32_t leaf=g_eax;
    psychonauts_cpu_leaf(g_eax);
#ifdef SH2_SOUND_DLLS
    /* The sound DLLs (sound_dll_fixture.h) see a CPU without SSE2: their statically linked C runtime
       then takes its x87 routines (memcpy, memset, pow and others have SSE2 versions in instructions
       the translator does not lift). The game itself sees the declared CPU unchanged. */
    if(leaf==1u&&site>=0x30000000u&&site<0x30200000u)g_edx&=~(1u<<26);
#endif
    rec_instruction_end();
    row[4]=g_eax;row[5]=g_ebx;row[6]=g_ecx;row[7]=g_edx;
}
static int cpp_service_token(uint32_t va) {
    static const uint32_t tokens[]={CPP_EXTRA_TOKENS};
    for(unsigned i=0;i<sizeof tokens/sizeof *tokens;i++)if(va==tokens[i])return 1;
    return 0;
}
static void cpp_batch_stop(void) {lock_stop_at(10,CPP_NEXT);}
/* Checked a page at a time: a range process_access allows has every byte allowed, so a chunk that
 * passes is searched with memchr; a chunk that does not is checked byte by byte as before. Same
 * answers and the same stop; one access check per string instead of one per byte. */
static const char *cpp_checked_string(uint32_t va,uint32_t limit) {
    for(uint32_t i=0;i<limit;) {
        const uint32_t page_left=4096u-((va+i)&4095u),chunk=limit-i<page_left?limit-i:page_left;
        if((uint64_t)va+i+chunk<=0x100000000ull && process_access(va+i,chunk,1)) {
            if(memchr((const void *)XBOX_PTR(va+i),0,chunk))return (const char *)XBOX_PTR(va);
            i+=chunk;continue;
        }
        for(const uint32_t end=i+chunk;i<end;i++) {
            if((uint64_t)va+i>UINT32_MAX || !process_access(va+i,1,1)){fprintf(stderr,"guest string %08X inaccessible at +%u (import %08X, return %08X)\n",va,i,process_crt_target,MEM32(g_esp));exit(91);}
            if(!MEM8(va+i))return (const char *)XBOX_PTR(va);
        }
    }
    fprintf(stderr,"guest string %08X exceeds %u bytes\n",va,limit);exit(91);
}
#include "crt_ctype_table.h"
/* Index into the measured VC90 table, or -1 when the token is not a ctype service. */
static int cpp_ctype_index(uint32_t token) {
    (void)token;
#ifdef CPP_ISALPHA
    if(token==CPP_ISALPHA)return 0;
#endif
#ifdef CPP_ISDIGIT
    if(token==CPP_ISDIGIT)return 1;
#endif
#ifdef CPP_ISSPACE
    if(token==CPP_ISSPACE)return 2;
#endif
#ifdef CPP_ISALNUM
    if(token==CPP_ISALNUM)return 3;
#endif
#ifdef CPP_ISCNTRL
    if(token==CPP_ISCNTRL)return 4;
#endif
#ifdef CPP_ISLOWER
    if(token==CPP_ISLOWER)return 5;
#endif
#ifdef CPP_ISPUNCT
    if(token==CPP_ISPUNCT)return 6;
#endif
#ifdef CPP_ISUPPER
    if(token==CPP_ISUPPER)return 7;
#endif
#ifdef CPP_ISXDIGIT
    if(token==CPP_ISXDIGIT)return 8;
#endif
#ifdef CPP_TOUPPER
    if(token==CPP_TOUPPER)return 9;
#endif
    return -1;
}
#ifdef SH2_ENGINE_SERVICES
#include "legacy_snprintf.h"
#ifdef SH2_WHOLE_GAME
#define NONLOCAL_ON_MAIN_STACK(address) ((address) >= PROCESS_STACK && (address) - PROCESS_STACK < PROCESS_STACK_SIZE)
/* The original scheduler publishes its return buffer here before starting a script. The script's
 * finish path reads the copy even after the scheduler has yielded and been called again. */
#define NONLOCAL_PUBLISHED_BUFFER 0x0078CB78u
#ifdef CPP_SETJMP3
static _Noreturn void cpp_setjmp_capacity_stop(void) {
    lock_stop_note="_setjmp3 context table full (active and suspended frames)";
    lock_stop_at(8,CPP_SETJMP3);
}
#define NONLOCAL_CAPACITY_STOP() cpp_setjmp_capacity_stop()
#endif
#include "nonlocal_jump.h"
#include "guest_threads.h"
static void guest_threads_stop(uint32_t reason,uint32_t target){lock_stop_at(reason,target);}
static recomp_func_t guest_threads_lookup(uint32_t address){recomp_func_t f=recomp_lookup(address);return f?f:bulk_lookup(address);}
static int guest_threads_commit(uint32_t address,uint32_t size){
    if(process_protect(address,size,PROT_READ|PROT_WRITE))return 0;
    /* A reused thread slot's stack is committed already: no second row (one per level load
       filled the table and stopped VirtualFree, desktop soak 2026-11-24, 25th level load). */
    for(unsigned i=0;i<process_commit_count;i++)
        if(process_commits[i].va<=address&&(uint64_t)process_commits[i].va+process_commits[i].size>=(uint64_t)address+size)return 1;
    if(process_commit_count==sizeof process_commits/sizeof *process_commits)return 0;
    process_commits[process_commit_count].va=address;process_commits[process_commit_count++].size=size;
    return 1;
}
static void guest_threads_switched(void){rec_switch_pending();}
static void guest_threads_resume(uint32_t start){rec_switch_start(start);}
static void guest_threads_returned(void){rec_thread_returned(GUEST_THREAD_RETURN);}
static int cpp_cs_owned_by_other(uint32_t address);
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_GUEST_TIMING) && defined(CPP_IMPORT__TIME64) && defined(CPP_IMPORT__LOCALTIME64) && defined(CPP_IMPORT_STRFTIME)
#define CPP_CRT_TIME 1
#include "crt_time_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRREV)
/* _strrev: reverses the bytes of a string in place and returns it (cdecl, one argument); the
   C library's _strrev works on bytes whatever the locale. Nothing is written unless the whole
   string, up to 65,535 characters, is readable and writable. */
static uint32_t cpp_strrev(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 4, 1))
        lock_stop_at(8, token);
    const uint32_t text = MEM32(sp + 4);
    uint32_t length = 0;
    for (;;) {
        if (length == 65536u || (uint64_t)text + length > UINT32_MAX || !process_access(text + length, 1, 3))
            lock_stop_at(8, token);
        if (!MEM8(text + length))
            break;
        length++;
    }
    for (uint32_t i = 0; i < length / 2u; i++) {
        const uint8_t a = MEM8(text + i), b = MEM8(text + length - 1u - i);
        MEM8(text + i) = b;
        MEM8(text + length - 1u - i) = a;
    }
    return text;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRUPR)
/* _strupr in the default "C" locale: a to z become A to Z in place; returns the string.
   Bytes of 0x80 and above depend on the locale and stop the run, as _strlwr does. Nothing is
   written unless the whole string, up to 65,535 characters, is readable and writable. */
static uint32_t cpp_strupr(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 4, 1))
        lock_stop_at(8, token);
    const uint32_t text = MEM32(sp + 4);
    uint32_t length = 0;
    for (;;) {
        if (length == 65536u || (uint64_t)text + length > UINT32_MAX || !process_access(text + length, 1, 3))
            lock_stop_at(8, token);
        const uint8_t value = MEM8(text + length);
        if (value >= 0x80u)
            lock_stop_at(8, token);
        if (!value)
            break;
        length++;
    }
    for (uint32_t i = 0; i < length; i++) {
        const uint8_t value = MEM8(text + i);
        if (value >= 'a' && value <= 'z')
            MEM8(text + i) = (uint8_t)(value - 32u);
    }
    return text;
}
#endif
#ifdef SH2_USERDATA_SERVICES
/* Length of the game folder prefix ("C:\Psychonauts\", compared without case) at the start
   of a guest path, or 0 when the path is not a full path under the game folder. */
static uint32_t cpp_game_folder_prefix(uint32_t path)
{
    const char *text = cpp_checked_string(path, 260);
    const char *folder = cpp_checked_string(PROCESS_CRT + 0x600, 260);
    const size_t length = strlen(folder);
    if (!length || strncasecmp(text, folder, length) || text[length] != '\\' || !text[length + 1])
        return 0;
    return (uint32_t)length + 1u;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_MAPVIRTUALKEYEXA)
#include "user32_mapvirtualkey_table.h"
/* MapVirtualKeyExA(code, map type, layout) for the layout GetKeyboardLayout reports (US
   English): map types 0 to 3 and codes 0 to 511, from a Windows measurement. Larger codes
   and map type 4 depend on the Windows version and stop the run. */
static uint32_t cpp_map_virtual_key(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 12, 1))
        lock_stop_at(8, token);
    const uint32_t code = MEM32(sp + 4), map_type = MEM32(sp + 8), layout = MEM32(sp + 12);
    if (CPP_KEYBOARD_LAYOUT != 0x04090409u || layout != CPP_KEYBOARD_LAYOUT || map_type > 3u || code > 511u)
        lock_stop_at(8, token);
    /* Codes 256 to 511 gave 0 for every map type in the measurement. */
    return code < 256u ? user32_mapvirtualkey_us[map_type][code] : 0;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_ATOI)
/* atoi: runtime/crt/guest_atoi.c, measured against the real DLL. The game does not import
   the errno accessor, so the range status is not stored anywhere. */
#include "../crt/guest_atoi.c"
static uint32_t cpp_atoi(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 4, 1) || !MEM32(sp + 4))
        lock_stop_at(8, token);
    return (uint32_t)guest_atoi(cpp_checked_string(MEM32(sp + 4), 0x1000000u)).value;
}
#endif
#ifdef SH2_WHOLE_GAME
/* floor(x) and ceil(x): a double on the stack, the result pushed on the x87 stack. Both are
   exact for a finite argument, so the host functions give the same bits. Infinities and
   NaNs are not answered. */
static void cpp_round_whole(uint32_t sp, uint32_t token, int up)
{
    double value;
    if (!process_access(sp + 4, 8, 1))
        lock_stop_at(8, token);
    memcpy(&value, (const void *)XBOX_PTR(sp + 4), sizeof value);
    if (!isfinite(value))
        lock_stop_at(8, token);
    value = up ? ceil(value) : floor(value);
    g_fp_top = (g_fp_top - 1) & 7;
    memcpy(&g_fp_stack[g_fp_top], &value, sizeof value);
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRNCAT)
/* strncat(destination, source, count): appends at most `count` characters of the source and
   then a terminator; returns the destination. Overlapping strings are undefined in C and
   stop the run. */
static uint32_t cpp_strncat(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 12, 1))
        lock_stop_at(8, token);
    const uint32_t destination = MEM32(sp + 4), source = MEM32(sp + 8), count = MEM32(sp + 12);
    const uint32_t length = (uint32_t)strlen(cpp_checked_string(destination, 0x1000000u));
    uint32_t added = 0;
    while (added < count) {
        if (added == 0x1000000u || !process_access(source + added, 1, 1))
            lock_stop_at(8, token);
        if (!MEM8(source + added))
            break;
        added++;
    }
    const uint64_t end = (uint64_t)destination + length + added + 1u;
    if (end > UINT32_MAX || !process_access(destination + length, added + 1u, 3) ||
        ((uint64_t)source < end && (uint64_t)destination < (uint64_t)source + added + 1u))
        lock_stop_at(8, token);
    memcpy((void *)XBOX_PTR(destination + length), (const void *)XBOX_PTR(source), added);
    MEM8(destination + length + added) = 0;
    return destination;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCHR)
/* strchr: the first byte equal to (char)c in a zero-terminated string, the terminator
   included; 0 when there is none. */
static uint32_t cpp_strchr(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 8, 1))
        lock_stop_at(8, token);
    const uint32_t text = MEM32(sp + 4);
    const char *string = cpp_checked_string(text, 0x1000000u);
    const char *found = strchr(string, (int)(char)MEM32(sp + 8));
    return found ? text + (uint32_t)(found - string) : 0;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRPBRK)
/* strpbrk: the first byte of a zero-terminated string that occurs in a second one (the
   terminators are not part of either set); 0 when there is none. Bytes, no locale. */
static uint32_t cpp_strpbrk(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 8, 1))
        lock_stop_at(8, token);
    const uint32_t text = MEM32(sp + 4);
    const char *string = cpp_checked_string(text, 0x1000000u);
    const char *found = strpbrk(string, cpp_checked_string(MEM32(sp + 8), 0x10000u));
    return found ? text + (uint32_t)(found - string) : 0;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCSPN)
/* strcspn: the length of the longest start of a zero-terminated string that has no byte of a second
   one (the terminators are not part of either set). Bytes, no locale. Reached in Thorney Towers'
   upper floors, lab and roof (the whole-game training run, 2026-12-06). */
static uint32_t cpp_strcspn(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 8, 1))
        lock_stop_at(8, token);
    const char *string = cpp_checked_string(MEM32(sp + 4), 0x1000000u);
    return (uint32_t)strcspn(string, cpp_checked_string(MEM32(sp + 8), 0x10000u));
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_MEMCHR)
/* memchr(buffer, c, count): the first of `count` bytes equal to (unsigned char)c, or 0. It
   reads only up to the match, so only those bytes need to be readable. */
static uint32_t cpp_memchr(uint32_t sp, uint32_t token)
{
    if (!process_access(sp + 4, 12, 1))
        lock_stop_at(8, token);
    const uint32_t buffer = MEM32(sp + 4), count = MEM32(sp + 12);
    const uint8_t wanted = (uint8_t)MEM32(sp + 8);
    if ((uint64_t)buffer + count > 0x100000000ull)
        lock_stop_at(8, token);
    for (uint32_t i = 0; i < count; i++) {
        if (!process_access(buffer + i, 1, 1))
            lock_stop_at(8, token);
        if (MEM8(buffer + i) == wanted)
            return buffer + i;
    }
    return 0;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRTOD)
#include "../crt/guest_strtod.c"

/* strtod(text, endptr), and atof(text) when `with_end` is 0. The VC90 atof runs the same
   conversion as strtod (both call _fltin2 on the text after leading white space) and differs
   only in what it reports for a value out of range, so that case stops here: it has not been
   measured on Windows. */
static void cpp_strtod(uint32_t sp, uint32_t token, int with_end)
{
    if (!process_access(sp + 4, with_end ? 8 : 4, 1) || (g_fp_control_word & 0x3fu) != 0x3fu)
        lock_stop_at(8, token);
    const uint32_t input = MEM32(sp + 4), endptr = with_end ? MEM32(sp + 8) : 0;
    if (!input || (endptr && !process_access(endptr, 4, 3)))
        lock_stop_at(8, token);
    for (uint64_t addr = input;; ++addr) {
        if (addr > UINT32_MAX || !process_access((uint32_t)addr, 1, 1))
            lock_stop_at(8, token);
        if (!MEM8((uint32_t)addr))
            break;
    }
    const guest_strtod_result conversion = guest_strtod((const char *)XBOX_PTR(input));
    if (!with_end && conversion.errno_value)
        lock_stop_at(8, token);
    if (endptr)
        MEM32(endptr) = input + (uint32_t)conversion.end;
    /* The PE does not import VC90's errno accessor. The range status is
     * retained in the standalone converter for a runtime that exposes it. */
    g_fp_top = (g_fp_top - 1) & 7;
    memcpy(&g_fp_stack[g_fp_top], &conversion.bits, sizeof conversion.bits);
}
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_SSCANF)
/* sscanf: runtime/crt/guest_scanf.c, reached through checked guest memory access.
 * Included as source until the runtime becomes a library (roadmap M2, decision D4). */
#include "../crt/guest_scanf.c"
static int cpp_scanf_read(void *context,uint32_t address,uint8_t *value) {
    (void)context;
    if(!process_access(address,1,1))return 0;
    *value=MEM8(address);
    return 1;
}
static int cpp_scanf_write(void *context,uint32_t address,const void *data,uint32_t size) {
    (void)context;
    if(!size)return 1;
    if(!process_access(address,size,3))return 0;
    memcpy((void *)XBOX_PTR(address),data,size);
    return 1;
}
static uint32_t cpp_scanf_argument(void *context,unsigned index) {
    const uint32_t sp=*(const uint32_t *)context;
    const uint32_t slot=sp+12u+4u*index;
    return process_access(slot,4,1)?MEM32(slot):0u;
}
/* cdecl int sscanf(const char *input, const char *format, ...): arguments from sp+4. */
static uint32_t cpp_sscanf(uint32_t sp,uint32_t token) {
    if(!process_access(sp+4,8,1))lock_stop_at(8,token);
    const guest_scanf_io io={&sp,cpp_scanf_read,cpp_scanf_write,cpp_scanf_argument};
    int32_t result=0;unsigned used=0;
    /* A format this implementation does not support, or a bad pointer, stops the run. */
    if(guest_sscanf(&io,MEM32(sp+4),MEM32(sp+8),&result,&used)!=GUEST_SCANF_OK)lock_stop_at(8,token);
    return (uint32_t)result;
}
#endif
#endif
#if defined(CPP_LOADSTRING) || defined(CPP_LOADIMAGE)
/* Read the original PE's RT_STRING block, English-only observed application path.
   Windows CP1252 == ASCII for these three original resource strings. */
static uint32_t cpp_resource_read(uint32_t base,uint32_t size,uint32_t offset) {
    if(offset>size || size-offset<4 || !process_access(base+offset,4,1))exit(91);
    return MEM32(base+offset);
}
static uint32_t cpp_resource_entry(uint32_t base,uint32_t size,uint32_t dir,uint32_t id,int directory) {
    uint32_t counts=cpp_resource_read(base,size,dir+12);
    uint32_t count=(counts&0xffff)+(counts>>16);
    if(count>4096 || (uint64_t)dir+16+8ull*count>size)exit(91);
    for(uint32_t i=0;i<count;i++) {
        uint32_t off=dir+16+8*i;
        if(cpp_resource_read(base,size,off)==id) {
            uint32_t result=cpp_resource_read(base,size,off+4);
            if((result>>31)!=(uint32_t)directory)exit(91);
            return result&0x7fffffffu;
        }
    }
    exit(91); /* unreviewed resource missing/language profile: fail closed */
}
#ifdef CPP_LOADSTRING
static uint32_t cpp_load_string(uint32_t module,uint32_t id,uint32_t dest,uint32_t capacity) {
    if(module!=PROCESS_IMAGE_BASE || (id!=109 && id!=110 && id!=111) || !capacity || capacity>4096)
        lock_stop_at(8,process_crt_target);
    uint32_t nt=MEM32(module+0x3c),rva=MEM32(module+nt+24+112),size=MEM32(module+nt+24+116);
    if(!rva || size<16 || (uint64_t)rva+size>PROCESS_IMAGE_SIZE || !process_access(module+rva,size,1))exit(91);
    uint32_t root=module+rva;
    uint32_t type=cpp_resource_entry(root,size,0,6,1);
    uint32_t block=cpp_resource_entry(root,size,type,(id>>4)+1,1);
    uint32_t language=cpp_resource_entry(root,size,block,1033,0);
    uint32_t data=cpp_resource_read(root,size,language),length=cpp_resource_read(root,size,language+4);
    if(length>1024*1024u || !process_access(module+data,length,1))exit(91);
    uint32_t offset=0,n=0;
    for(uint32_t i=0;i<16;i++) {
        if(offset>length || length-offset<2)exit(91);
        n=MEM16(module+data+offset);offset+=2;
        if((uint64_t)offset+2ull*n>length)exit(91);
        if(i==(id&15u))break;
        offset+=2*n;
    }
    /* Validate the entire selected string before any guest-visible effects. */
    for(uint32_t i=0;i<n;i++)if(MEM16(module+data+offset+2*i)>=128)lock_stop_at(8,process_crt_target);
    if(n>=capacity)n=capacity-1;
    if(!process_access(dest,n+1,3))exit(91);
    for(uint32_t i=0;i<n;i++)MEM8(dest+i)=(uint8_t)MEM16(module+data+offset+2*i);
    MEM8(dest+n)=0;return n;
}
#endif
#ifdef CPP_LOADIMAGE
/* Eight metadata words followed by the complete 32x32 canonical bitmap.
   RGB plus the AND mask alpha bit retains transparent/XOR color information.
   No DrawIcon/GetIconInfo implementation is implied by creating this object. */
static uint32_t cpp_icon_wire[2064];
static uint32_t cpp_icon_resource(uint32_t module,uint32_t type,uint32_t id,uint32_t *length) {
    uint32_t nt=MEM32(module+0x3c),rva=MEM32(module+nt+24+112),size=MEM32(module+nt+24+116);
    if(!rva || size<16 || (uint64_t)rva+size>PROCESS_IMAGE_SIZE || !process_access(module+rva,size,1))exit(91);
    uint32_t root=module+rva,level=cpp_resource_entry(root,size,0,type,1);
    level=cpp_resource_entry(root,size,level,id,1);
    level=cpp_resource_entry(root,size,level,1033,0);
    uint32_t data=cpp_resource_read(root,size,level);*length=cpp_resource_read(root,size,level+4);
    if((uint64_t)data+*length>PROCESS_IMAGE_SIZE || !process_access(module+data,*length,1))exit(91);
    return module+data;
}
static uint32_t cpp_load_icon(uint32_t module,uint32_t id,uint32_t kind,uint32_t width,uint32_t height,uint32_t flags) {
    uint32_t dimension=id==142?32u:id==143?16u:0u;
    unsigned slot=!cpp_icon_wire[0]?0:!cpp_icon_wire[1032]?1:2;
    if(module!=PROCESS_IMAGE_BASE || !dimension || kind!=1 || width!=dimension || height!=dimension ||
       flags!=0x40 || slot==2)lock_stop_at(8,process_crt_target);
    uint32_t n,group=cpp_icon_resource(module,14,id,&n);
    if(n!=20 || MEM16(group) || MEM16(group+2)!=1 || MEM16(group+4)!=1 ||
       MEM8(group+6)!=dimension || MEM8(group+7)!=dimension || MEM8(group+8) || MEM8(group+9) ||
       MEM16(group+10)!=1 || MEM16(group+12)!=24)exit(91);
    uint32_t bytes=MEM32(group+14),data=cpp_icon_resource(module,3,MEM16(group+18),&n);
    uint32_t color_bytes=dimension*dimension*3;
    if(n!=bytes || n!=40+color_bytes+4*dimension || MEM32(data)!=40 || MEM32(data+4)!=dimension || MEM32(data+8)!=2*dimension ||
       MEM16(data+12)!=1 || MEM16(data+14)!=24 || MEM32(data+16) ||
       MEM32(data+20)!=color_bytes || MEM32(data+24) || MEM32(data+28) || MEM32(data+32) || MEM32(data+36))exit(91);
    uint32_t *object=cpp_icon_wire+1032*slot;
    uint8_t *rgba=(uint8_t *)(object+8);
    for(unsigned y=0;y<dimension;y++)for(unsigned x=0;x<dimension;x++) {
        unsigned row=dimension-1-y,src=data+40+row*dimension*3+3*x,dest=4*(dimension*y+x);
        rgba[dest]=MEM8(src+2);rgba[dest+1]=MEM8(src+1);rgba[dest+2]=MEM8(src);
        rgba[dest+3]=(MEM8(data+40+color_bytes+row*4+x/8)&(0x80u>>(x&7)))?0:255;
    }
    uint32_t metadata[8]={1,0x0f060100u+16u*slot,module,id,dimension,dimension,dimension/2,dimension/2};
    memcpy(object,metadata,sizeof metadata);
    return object[1];
}
#endif
#endif /* shared original PE resource helpers */
#ifdef CPP_REGISTERCLASS
/* One process-owned class; its atom resolves to this retained original
   WNDCLASSEX/PROC record. No window/message or rewritten callback is supplied. */
static uint32_t cpp_class_wire[80];
static uint32_t cpp_register_class(uint32_t pointer) {
    if(!process_access(pointer,48,1))exit(91);
    uint32_t definition[12];memcpy(definition,(const void *)XBOX_PTR(pointer),48);
    if(definition[0]!=48 || definition[1]!=0x40 || definition[3] || definition[4] ||
       definition[5]!=PROCESS_IMAGE_BASE || definition[7] || definition[8] || definition[9])
        lock_stop_at(8,process_crt_target);
    if(!process_access(definition[2],1,5))exit(91);
#ifdef CPP_LOADIMAGE
    if(cpp_icon_wire[0]!=1 || cpp_icon_wire[1032]!=1 ||
       definition[6]!=cpp_icon_wire[1] || definition[11]!=cpp_icon_wire[1033])
        lock_stop_at(8,process_crt_target);
#else
    lock_stop_at(8,process_crt_target);
#endif
    const char *name=cpp_checked_string(definition[10],256);size_t length=strlen(name);
    if(!length)lock_stop_at(8,process_crt_target);
    for(size_t i=0;i<length;i++)if((unsigned char)name[i]>=128)lock_stop_at(8,process_crt_target);
    if(cpp_class_wire[0]) {
        if(strcmp((const char *)(cpp_class_wire+16),name))lock_stop_at(8,process_crt_target);
        MEM32(g_fs_base+0x34)=1410;return 0;
    }
    cpp_class_wire[0]=1;cpp_class_wire[1]=0xc001u;
    memcpy(cpp_class_wire+2,definition,48);cpp_class_wire[14]=(uint32_t)length;
    memcpy(cpp_class_wire+16,name,length+1);
    return cpp_class_wire[1];
}
#endif
#ifdef CPP_IMPORT_GETDESKTOPWINDOW
static uint32_t cpp_desktop_live,cpp_desktop_bounds[4];
static uint32_t cpp_get_desktop(void) {
    uint32_t base=PROCESS_CRT+0xb00;
    if(MEM32(base)!=0x44534b31u || MEM32(base+4) || MEM32(base+8) ||
       !MEM32(base+12) || MEM32(base+12)>16384 || !MEM32(base+16) || MEM32(base+16)>16384)
        lock_stop_at(8,process_crt_target);
    if(cpp_desktop_live) {
        for(unsigned i=0;i<4;i++)if(cpp_desktop_bounds[i]!=MEM32(base+4+4*i))lock_stop_at(8,process_crt_target);
    } else {
        for(unsigned i=0;i<4;i++)cpp_desktop_bounds[i]=MEM32(base+4+4*i);
        cpp_desktop_live=1;
    }
    return 0x0f070100u; /* process-owned logical desktop object */
}
#endif
#ifdef SH2_WINDOW_CREATION
#include "window_fixture.h"
#ifdef SH2_WHOLE_GAME
#include "window_message_fixture.h"
#define CPP_WINDOW_MESSAGES 1
#endif
#include "file_fixture.h"
#ifdef SH2_DIRECTORY_SERVICES
#include <ctype.h>
#include "directory_fixture.h"
#endif
#endif
#ifdef SH2_PATH_SERVICES
#include "path_fixture.h"
#endif
#ifdef SH2_DINPUT_SERVICES
#include "dinput_fixture.h"
#endif
#ifdef SH2_COM_SERVICES
#include "com_fixture.h"
#endif
#ifdef SH2_CRT_CONFIG
#include "crt_config_fixture.h"
#if defined(SH2_WHOLE_GAME) && defined(SH2_USERDATA_SERVICES)
#include "stdio_fixture.h"
#define CPP_STDIO 1
#include "bink_fixture.h"
#define CPP_BINK 1
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GLOBALMEMORYSTATUS)
#include "memory_status.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONMULTIPLY)
#include "d3dx_quatmul_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX)
#include "d3dx_quaternion_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXREFLECT)
#include "d3dx_reflect_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXLOOKATRH)
#include "d3dx_lookat_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXORTHORH)
#include "d3dx_ortho_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_CRT_TRIG_LIBM)
#include "crt_unary_fixture.h"
/* The unary x87 math imports answered there, by token; absent imports are 0 and never match. */
#ifndef CPP_IMPORT__CIACOS
#define CPP_IMPORT__CIACOS 0u
#endif
#ifndef CPP_IMPORT__CIASIN
#define CPP_IMPORT__CIASIN 0u
#endif
#ifndef CPP_IMPORT__CIATAN
#define CPP_IMPORT__CIATAN 0u
#endif
#ifndef CPP_IMPORT__CILOG
#define CPP_IMPORT__CILOG 0u
#endif
#ifndef CPP_IMPORT__CILOG10
#define CPP_IMPORT__CILOG10 0u
#endif
#ifndef CPP_IMPORT__CIEXP
#define CPP_IMPORT__CIEXP 0u
#endif
static int cpp_unary_kind(uint32_t token){
    if(!token)return -1;
    if(token==CPP_IMPORT__CIACOS)return CPP_UNARY_ACOS;
    if(token==CPP_IMPORT__CIASIN)return CPP_UNARY_ASIN;
    if(token==CPP_IMPORT__CIATAN)return CPP_UNARY_ATAN;
    if(token==CPP_IMPORT__CILOG)return CPP_UNARY_LOG;
    if(token==CPP_IMPORT__CILOG10)return CPP_UNARY_LOG10;
    if(token==CPP_IMPORT__CIEXP)return CPP_UNARY_EXP;
    return -1;
}
#define CPP_UNARY_TOKEN(token) (cpp_unary_kind(token)>=0)
#endif
#if defined(SH2_WHOLE_GAME) && (defined(CPP_IMPORT_QSORT) || defined(CPP_IMPORT_EXIT))
/* A CRT callback must return with the caller's stack, saved registers, x87 and SEH intact. */
static uint32_t cpp_call_cdecl(uint32_t function, unsigned count, const uint32_t *arguments) {
    const uint32_t outer_token = process_crt_target;
    const uint32_t sp = g_esp, bp = g_ebp, seh = g_seh_ebp, bx = g_ebx, si = g_esi, di = g_edi;
    const uint32_t fs = g_fs_base, head = MEM32(fs);
    const int df = g_df, top = g_fp_top;
    const uint16_t control = g_fp_control_word;
    const uint32_t bytes = 4u * (count + 1u);
    recomp_func_t entry = recomp_lookup(function);
    if (!entry) entry = bulk_lookup(function);
    if (!entry || !process_access(sp - bytes, bytes, 3)) lock_stop_at(9, function);
    for (unsigned i = count; i > 0; i--) PUSH32(g_esp, arguments[i - 1]);
    PUSH32(g_esp, 0xFFFFFFF0u);
    g_eax = function;
    rec_callback(function, entry)();
    g_esp += 4u * count;
    process_crt_target = outer_token;
    if (g_esp != sp || g_ebx != bx || g_esi != si || g_edi != di || g_fs_base != fs || MEM32(fs) != head ||
        g_df != df || g_fp_top != top || g_fp_control_word != control)
        exit(97);
    g_ebp = bp;
    g_seh_ebp = seh;
    return g_eax;
}
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_QSORT)
#include "crt_qsort_fixture.h"
static int32_t cpp_qsort_guest_compare(uint32_t a, uint32_t b, void *context) {
    const uint32_t arguments[] = {a, b};
    return (int32_t)cpp_call_cdecl(*(const uint32_t *)context, 2, arguments);
}
/* qsort(base, num, width, compare). Stopped (the DLL's invalid-parameter handler, not measured):
   a NULL array with elements, width 0, no comparator; also an array that is not writable. */
static void cpp_qsort_call(uint32_t sp, uint32_t token) {
    if (!process_access(sp + 4, 16, 1)) lock_stop_at(8, token);
    const uint32_t base = MEM32(sp + 4), num = MEM32(sp + 8), width = MEM32(sp + 12);
    uint32_t function = MEM32(sp + 16);
    const uint64_t bytes = (uint64_t)num * width;
    if (!width || !function || (num && !base) || bytes > 0x40000000u || (bytes && !process_access(base, (uint32_t)bytes, 3)))
        lock_stop_at(8, token);
    cpp_qsort(base, num, width, cpp_qsort_guest_compare, &function);
}
#endif
#endif
#ifdef SH2_D3D9_SERVICES
#include "d3d9_fixture.h"
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_SOUND_DLLS)
#include "sound_dll_fixture.h"
#endif
#define CPP_OPENAL_MODULE 0x0f030000u
#ifdef CPP_LOADLIBRARYA
static uint32_t cpp_openal_module_refs;
#endif


#if defined(CPP_CREATEMUTEX) && defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_CLOSEHANDLE)
static int cpp_close_mutex(uint32_t handle) {
    const uint32_t offset=handle-CPP_MUTEX_HANDLE_BASE;
    const unsigned slot=offset/16u;
    if(offset%16u || slot>=cpp_mutex_handle_count)return 0;
    const unsigned object=cpp_mutex_handle_object[slot];
    if(object>=sizeof cpp_mutexes/sizeof *cpp_mutexes || !cpp_mutexes[object].references)
        lock_stop_at(8,process_crt_target);
    cpp_mutex_handle_object[slot]=UINT32_MAX;
    if(!--cpp_mutexes[object].references)memset(&cpp_mutexes[object],0,sizeof cpp_mutexes[object]);
    return 1;
}
#endif

#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_EXIT)
static uint32_t cpp_exit_status;
static _Noreturn void cpp_crt_exit(uint32_t status) {
    const uint32_t table = PROCESS_CRT + 0x100u;
    static int exiting;
    if (exiting || guest_self) lock_stop_at(8, CPP_IMPORT_EXIT);
    exiting = 1;
    /* MSVCR90 exit calls the registered functions in reverse order, then flushes its streams. */
    uint32_t count;
    while ((count = MEM32(table)) != 0) {
        if (count > CPP_EXIT_CAPACITY) lock_stop_at(8, CPP_IMPORT_EXIT);
        const uint32_t slot = table + 4u * count;
        const uint32_t callback = MEM32(slot);
        MEM32(slot) = 0;
        MEM32(table) = count - 1;
        cpp_call_cdecl(callback, 0, NULL);
    }
    if (fflush(NULL)) exit(91);
    cpp_exit_status = status;
    lock_stop_at(13, CPP_IMPORT_EXIT);
}
#endif

static void cpp_service_body(void) {
    if(CPP_SERVICE_FULL() || !process_access(g_esp,4,1))exit(91);
    uint32_t token=process_crt_target,sp=g_esp,ret=MEM32(sp),argc=0,result=0;
    /* The argument count depends on the token alone (constants, pure token tests, a constant
       table), so it is worked out once per token. */
    static struct {uint32_t token,argc;uint8_t kept;} cpp_arity_memo[1024];
    const unsigned arity_key=(token^token>>10)&1023u;
    if(cpp_arity_memo[arity_key].kept&&cpp_arity_memo[arity_key].token==token)argc=cpp_arity_memo[arity_key].argc;
    else {
    if(token==CPP_DECODE || token==CPP_ONEXIT)argc=1;
    else if(token==CPP_MAINARGS)argc=5;
#ifdef PROCESS_HEAP
    else if(token==CPP_ALIGNED_MALLOC)argc=2;
    else if(token==CPP_ALIGNED_FREE)argc=1;
#ifdef CPP_REALLOC
    else if(token==CPP_REALLOC)argc=2;
#endif
    else if(cpp_ctype_index(token)>=0)argc=1;
#ifdef CPP_STRNCMP
    else if(token==CPP_STRNCMP)argc=3;
#endif
#ifdef CPP_STRLWR
    else if(token==CPP_STRLWR)argc=1;
#endif
#ifdef CPP_STRRCHR
    else if(token==CPP_STRRCHR)argc=2;
#endif
#ifdef CPP_SETJMP3
    else if(token==CPP_SETJMP3)argc=2;
#endif
#ifdef CPP_FREE
    else if(token==CPP_FREE)argc=1;
#endif
#endif
#ifdef CPP_REGISTERCLASS
    else if(token==CPP_REGISTERCLASS)argc=1;
#endif
#ifdef CPP_LOADIMAGE
    else if(token==CPP_LOADIMAGE)argc=6;
#endif
#ifdef CPP_LOADSTRING
    else if(token==CPP_LOADSTRING)argc=4;
#endif
#ifdef CPP_CREATEMUTEX
    else if(token==CPP_CREATEMUTEX)argc=3;
#endif
#ifdef CPP_STRSTR
    else if(token==CPP_STRSTR)argc=2;
#endif
#ifdef CPP_STRNCPY
    else if(token==CPP_STRNCPY)argc=3;
#endif
#ifdef CPP_MEMSET
    else if(token==CPP_MEMSET)argc=3;
#endif
#ifdef CPP_QPF
    else if(token==CPP_QPF || token==CPP_QPC)argc=1;
#endif
#ifdef CPP_VIRTUALALLOC
    else if(token==CPP_VIRTUALALLOC)argc=4;
#endif
#ifdef CPP_LOADLIBRARYA
    else if(token==CPP_LOADLIBRARYA)argc=1;
#endif
#ifdef CPP_VIRTUALFREE
    else if(token==CPP_VIRTUALFREE)argc=3;
#endif
#ifdef SH2_GUEST_TIMING
    {
        /* The first row for the token, remembered by token (the table is constant; a linear search
         * of its ~300 rows ran on every import call). Row -1: the token has none. */
        enum {rows=sizeof(cpp_import_arity)/sizeof(*cpp_import_arity)};
        static struct {uint32_t token;int row;uint8_t kept;} known[1024];
        const unsigned key=(token^token>>10)&1023u;
        if(!known[key].kept||known[key].token!=token) {
            int found=-1;
            for(unsigned i=0;i<rows;i++)if(cpp_import_arity[i][0]==token){found=(int)i;break;}
            known[key].token=token;known[key].row=found;known[key].kept=1;
        }
        if(known[key].row>=0)argc=cpp_import_arity[known[key].row][1];
    }
#endif
    cpp_arity_memo[arity_key].token=token;cpp_arity_memo[arity_key].argc=argc;cpp_arity_memo[arity_key].kept=1;
    }
    if(!process_access(sp,4+argc*4,1))exit(91);
    uint32_t *row;
    int folded=0;
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT__STRICMP)
    /* Consecutive comparisons fold into one row: quadratic name sorts stay bounded
       and every call's frame, arguments and result still reach the comparison. */
    if(token==CPP_IMPORT__STRICMP && cpp_service_count && cpp_services[cpp_service_count-1][0]==token) {
        row=cpp_services[cpp_service_count-1];folded=1;
        row[1]=row[1]*33u+sp;row[2]=row[2]*33u+ret;
        row[3]=row[3]*33u+MEM32(sp+4);row[4]=row[4]*33u+MEM32(sp+8);
    } else
#endif
    {
        row=CPP_SERVICE_ROW();
        row[0]=token;row[1]=sp;row[2]=ret;
        for(unsigned i=0;i<argc && i<3;i++)row[3+i]=MEM32(sp+4+4*i);
    }
    /* Read once: the environment does not change while the program runs (one getenv per
     * service call was a large share of start-up time, 2026-11-20). */
    static int stop_set=-1;static uint32_t stop_token;
    if(stop_set<0){const char *stop=getenv("PSYCHONAUTS_CPP_STOP_TOKEN");stop_set=stop!=NULL;if(stop)stop_token=(uint32_t)strtoul(stop,NULL,0);}
    /* Whether the token is answered here depends on the token alone (constants, the stop token
       read once, and pure token tests), so it is decided once per token: the test below is
       about 140 comparisons spread over the whole function, and ran on every import call. A
       token that stops is never remembered. */
    static struct {uint32_t token;uint8_t kept;} cpp_answered[1024];
    const unsigned answered_key=(token^token>>10)&1023u;
    if(cpp_answered[answered_key].kept && cpp_answered[answered_key].token==token);
    else if((stop_set && token==stop_token) ||
       (token!=CPP_DECODE && token!=CPP_ONEXIT && token!=CPP_MAINARGS
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_EXIT)
       && token!=CPP_IMPORT_EXIT
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT__2)
       && token!=CPP_IMPORT__2
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(PSYCH_D3D9_NATIVE) && defined(CPP_IMPORT_XINPUT1_3_DLL__3)
       && token!=CPP_IMPORT_XINPUT1_3_DLL__3
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_ENTERCRITICALSECTION)
       && token!=CPP_IMPORT_ENTERCRITICALSECTION
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_LEAVECRITICALSECTION)
       && token!=CPP_IMPORT_LEAVECRITICALSECTION
#endif
#if defined(SH2_D3DX_VECTOR_TRANSFORM) && defined(CPP_IMPORT_D3DXVEC4TRANSFORM)
       && token!=CPP_IMPORT_D3DXVEC4TRANSFORM
#endif
#if defined(SH2_D3DX_IDENTITY_ROTATION) && defined(CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION)
       && token!=CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXCREATEBUFFER)
       && token!=CPP_IMPORT_D3DXCREATEBUFFER
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE)
       && token!=CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE
#endif
#if defined(SH2_D3DX_TRANSLATION_INVERSE) && defined(CPP_IMPORT_D3DXMATRIXINVERSE)
       && token!=CPP_IMPORT_D3DXMATRIXINVERSE
#endif
#if defined(SH2_D3DX_CAMERA_PROJECTION) && defined(CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH)
       && token!=CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH
#endif
#if defined(SH2_D3DX_BOX) && defined(CPP_IMPORT_D3DXFILTERTEXTURE)
       && token!=CPP_IMPORT_D3DXFILTERTEXTURE
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_INITIALIZECRITICALSECTION)
       && token!=CPP_IMPORT_INITIALIZECRITICALSECTION
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DELETECRITICALSECTION)
       && token!=CPP_IMPORT_DELETECRITICALSECTION
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DIRECT3DCREATE9)
       && token!=CPP_IMPORT_DIRECT3DCREATE9
#endif
#if defined(SH2_CRT_CONFIG) && defined(CPP_IMPORT_FOPEN)
       && token!=CPP_IMPORT_FOPEN
#endif
#ifdef CPP_STDIO
       && !stdio_token(token)
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COCREATEINSTANCE)
       && token!=CPP_IMPORT_COCREATEINSTANCE
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_WIDECHARTOMULTIBYTE)
       && token!=CPP_IMPORT_WIDECHARTOMULTIBYTE
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT__MBCTOUPPER)
       && token!=CPP_IMPORT__MBCTOUPPER
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_SYSSTRINGLEN)
       && token!=CPP_IMPORT_SYSSTRINGLEN
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTCLEAR)
       && token!=CPP_IMPORT_VARIANTCLEAR
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTINIT)
       && token!=CPP_IMPORT_VARIANTINIT
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COUNINITIALIZE)
       && token!=CPP_IMPORT_COUNINITIALIZE
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COINITIALIZE)
       && token!=CPP_IMPORT_COINITIALIZE
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT_DIRECTINPUT8CREATE)
       && token!=CPP_IMPORT_DIRECTINPUT8CREATE
#endif
#if defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_GETKEYBOARDLAYOUT)
       && token!=CPP_IMPORT_GETKEYBOARDLAYOUT
#endif
#if defined(SH2_PATH_SERVICES) && defined(CPP_IMPORT_TOLOWER)
       && token!=CPP_IMPORT_TOLOWER
#endif
#if defined(SH2_PATH_SERVICES) && defined(CPP_IMPORT__SPLITPATH)
       && token!=CPP_IMPORT__SPLITPATH
#endif
#if defined(CPP_USER_UI_LANGUAGE) && defined(CPP_IMPORT_GETUSERDEFAULTUILANGUAGE)
       && token!=CPP_IMPORT_GETUSERDEFAULTUILANGUAGE
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSALLOC)
       && token!=CPP_IMPORT_TLSALLOC
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSFREE)
       && token!=CPP_IMPORT_TLSFREE
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSGETVALUE)
       && token!=CPP_IMPORT_TLSGETVALUE
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSSETVALUE)
       && token!=CPP_IMPORT_TLSSETVALUE
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_SETLASTERROR)
       && token!=CPP_IMPORT_SETLASTERROR
#endif

#ifdef PROCESS_HEAP
       && token!=CPP_ALIGNED_MALLOC && token!=CPP_ALIGNED_FREE
#ifdef CPP_REALLOC
       && token!=CPP_REALLOC
#endif
       && cpp_ctype_index(token)<0
#ifdef CPP_AUDIODRV_RENDER
       && token!=CPP_AUDIODRV_RENDER
#endif
#if defined(SH2_SOUND_DLLS) && defined(CPP_IMPORT_ISACTWIN_DLL__2)
       && token!=CPP_IMPORT_ISACTWIN_DLL__2
#endif
#if defined(SH2_SOUND_DLLS) && defined(CPP_IMPORT__1)
       && token!=CPP_IMPORT__1
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_USERDATA_SERVICES) && defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_DELETEFILEA)
       && token!=CPP_IMPORT_DELETEFILEA
#endif
#ifdef CPP_STRNCMP
       && token!=CPP_STRNCMP
#endif
#ifdef CPP_GETTICKCOUNT
       && token!=CPP_GETTICKCOUNT
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_TIMEGETTIME) && defined(SH2_GUEST_TIMING)
       && token!=CPP_IMPORT_TIMEGETTIME
#endif
#ifdef CPP_STRLWR
       && token!=CPP_STRLWR
#endif
#ifdef CPP_STRRCHR
       && token!=CPP_STRRCHR
#endif
#ifdef CPP_IOB_FUNC
       && token!=CPP_IOB_FUNC
#endif
#ifdef CPP_SETJMP3
       && token!=CPP_SETJMP3
#endif
#ifdef CPP_FREE
       && token!=CPP_FREE
#endif
#endif
#ifdef CPP_IMPORT_GETDESKTOPWINDOW
       && token!=CPP_IMPORT_GETDESKTOPWINDOW
#ifdef SH2_WINDOW_CREATION
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_WRITEFILE)
       && token!=CPP_IMPORT_WRITEFILE
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_FLUSHFILEBUFFERS)
       && token!=CPP_IMPORT_FLUSHFILEBUFFERS
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_SETENDOFFILE)
       && token!=CPP_IMPORT_SETENDOFFILE
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_GETFILESIZE)
       && token!=CPP_IMPORT_GETFILESIZE
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_CLOSEHANDLE)
       && token!=CPP_IMPORT_CLOSEHANDLE
#endif
#ifdef CPP_IMPORT_GETFILETIME
       && token!=CPP_IMPORT_GETFILETIME
#endif
#ifdef CPP_IMPORT_SETFILEPOINTER
       && token!=CPP_IMPORT_SETFILEPOINTER
#endif
#ifdef CPP_IMPORT_READFILE
       && token!=CPP_IMPORT_READFILE
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_CREATEEVENTA)
       && token!=CPP_IMPORT_CREATEEVENTA
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GETOVERLAPPEDRESULT)
       && token!=CPP_IMPORT_GETOVERLAPPEDRESULT
#endif
#ifdef CPP_IMPORT_CREATEFILEA
       && token!=CPP_IMPORT_CREATEFILEA
#endif
#ifdef CPP_IMPORT_GETVERSIONEXA
       && token!=CPP_IMPORT_GETVERSIONEXA
#endif
#ifdef CPP_IMPORT_MEMMOVE
       && token!=CPP_IMPORT_MEMMOVE
#endif
#ifdef CPP_IMPORT_MEMCPY
       && token!=CPP_IMPORT_MEMCPY
#endif
#ifdef CPP_IMPORT__STRNICMP
       && token!=CPP_IMPORT__STRNICMP
#endif
#ifdef CPP_IMPORT_GETENV
       && token!=CPP_IMPORT_GETENV
#endif
#ifdef CPP_IMPORT_CREATEWINDOWEXA
       && token!=CPP_IMPORT_CREATEWINDOWEXA
#endif
#ifdef CPP_WINDOW_MESSAGES
       && !cpp_message_token(token)
#endif
#ifdef CPP_IMPORT_DEFWINDOWPROCA
       && token!=CPP_IMPORT_DEFWINDOWPROCA
#endif
#endif
#endif
#ifdef CPP_REGISTERCLASS
       && token!=CPP_REGISTERCLASS
#endif
#ifdef CPP_LOADIMAGE
       && token!=CPP_LOADIMAGE
#endif
#ifdef CPP_LOADSTRING
       && token!=CPP_LOADSTRING
#endif
#ifdef CPP_CREATEMUTEX
       && token!=CPP_CREATEMUTEX
#endif
#ifdef CPP_LASTERROR
       && token!=CPP_LASTERROR
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT__STRICMP)
       && token!=CPP_IMPORT__STRICMP
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDFIRSTFILEA)
       && token!=CPP_IMPORT_FINDFIRSTFILEA
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDNEXTFILEA)
       && token!=CPP_IMPORT_FINDNEXTFILEA
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDCLOSE)
       && token!=CPP_IMPORT_FINDCLOSE
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_GETFILEATTRIBUTESA)
       && token!=CPP_IMPORT_GETFILEATTRIBUTESA
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_VSPRINTF_S)
       && token!=CPP_IMPORT_VSPRINTF_S
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT__VSNPRINTF)
       && token!=CPP_IMPORT__VSNPRINTF
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_VSPRINTF)
       && token!=CPP_IMPORT_VSPRINTF
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_SPRINTF)
       && token!=CPP_IMPORT_SPRINTF
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT__SNPRINTF)
       && token!=CPP_IMPORT__SNPRINTF
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_SSCANF)
       && token!=CPP_IMPORT_SSCANF
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRTOD)
       && token!=CPP_IMPORT_STRTOD
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRUPR)
       && token!=CPP_IMPORT__STRUPR
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRREV)
       && token!=CPP_IMPORT__STRREV
#endif
#ifdef CPP_CRT_TIME
       && token!=CPP_IMPORT__TIME64 && token!=CPP_IMPORT__LOCALTIME64 && token!=CPP_IMPORT_STRFTIME
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCHR)
       && token!=CPP_IMPORT_STRCHR
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRPBRK)
       && token!=CPP_IMPORT_STRPBRK
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCSPN)
       && token!=CPP_IMPORT_STRCSPN
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_MEMCHR)
       && token!=CPP_IMPORT_MEMCHR
#endif
#ifdef CPP_BINK
       && !bink_token(token)
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRNCAT)
       && token!=CPP_IMPORT_STRNCAT
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_FLOOR)
       && token!=CPP_IMPORT_FLOOR
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_CEIL)
       && token!=CPP_IMPORT_CEIL
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__CIFMOD)
       && token!=CPP_IMPORT__CIFMOD
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_SENDINPUT)
       && token!=CPP_IMPORT_SENDINPUT
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_OUTPUTDEBUGSTRINGA)
       && token!=CPP_IMPORT_OUTPUTDEBUGSTRINGA
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_ATOI)
       && token!=CPP_IMPORT_ATOI
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_MAPVIRTUALKEYEXA)
       && token!=CPP_IMPORT_MAPVIRTUALKEYEXA
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRTOD) && defined(CPP_IMPORT_ATOF)
       && token!=CPP_IMPORT_ATOF
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_LONGJMP)
       && token!=CPP_IMPORT_LONGJMP
#endif
#ifdef SH2_WHOLE_GAME
#ifdef CPP_IMPORT_CREATETHREAD
       && token!=CPP_IMPORT_CREATETHREAD
#endif
#ifdef CPP_IMPORT_GETEXITCODETHREAD
       && token!=CPP_IMPORT_GETEXITCODETHREAD
#endif
#ifdef CPP_IMPORT_SLEEP
       && token!=CPP_IMPORT_SLEEP
#endif
#ifdef CPP_IMPORT_GETCURRENTTHREADID
       && token!=CPP_IMPORT_GETCURRENTTHREADID
#endif
#endif
#ifdef CPP_IMPORT_STRTOK
       && token!=CPP_IMPORT_STRTOK
#endif
#ifdef CPP_STRSTR
       && token!=CPP_STRSTR
#endif
#ifdef CPP_STRNCPY
       && token!=CPP_STRNCPY
#endif
#ifdef CPP_VIRTUALALLOC
       && token!=CPP_VIRTUALALLOC
#endif
#ifdef CPP_LOADLIBRARYA
       && token!=CPP_LOADLIBRARYA
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_FREELIBRARY) && defined(CPP_LOADLIBRARYA)
       && token!=CPP_IMPORT_FREELIBRARY
#endif
#ifdef CPP_VIRTUALFREE
       && token!=CPP_VIRTUALFREE
#endif
#ifdef CPP_QPF
       && token!=CPP_QPF && token!=CPP_QPC
#endif
#ifdef SH2_CRT_TRIG_SAMPLES
       && token!=CPP_CISIN && token!=CPP_CICOS && token!=CPP_CITAN
#endif
#ifdef CPP_CIATAN2
       && token!=CPP_CIATAN2
#endif
#ifdef SH2_CRT_EXP_FINITE
       && token!=CPP_CIEXP
#endif
#if defined(SH2_CRT_POW_ONE) && defined(CPP_CIPOW)
       && token!=CPP_CIPOW
#endif
#ifdef SH2_GUEST_TIMING
       && token!=CPP_CISQRT && token!=CPP_IMPORT__GETCWD && token!=CPP_IMPORT_GETMODULEHANDLEA && token!=CPP_IMPORT_GETPROCADDRESS && token!=CPP_IMPORT_GETDISKFREESPACEA
#endif
#ifdef CPP_MEMSET
       && token!=CPP_MEMSET
#endif
#ifdef SH2_STEAM_CLIENT_ABSENT
       && token!=CPP_IMPORT_STEAMAPI_INIT
#ifdef CPP_IMPORT_STEAMAPI_REGISTERCALLBACK
       && token!=CPP_IMPORT_STEAMAPI_REGISTERCALLBACK
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_UNREGISTERCALLBACK)
       && token!=CPP_IMPORT_STEAMAPI_UNREGISTERCALLBACK
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_RUNCALLBACKS)
       && token!=CPP_IMPORT_STEAMAPI_RUNCALLBACKS
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_SHUTDOWN)
       && token!=CPP_IMPORT_STEAMAPI_SHUTDOWN
#endif
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GLOBALMEMORYSTATUS)
       && token!=CPP_IMPORT_GLOBALMEMORYSTATUS
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONMULTIPLY)
       && token!=CPP_IMPORT_D3DXQUATERNIONMULTIPLY
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX)
       && token!=CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXREFLECT)
       && token!=CPP_IMPORT_D3DXMATRIXREFLECT
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXLOOKATRH)
       && token!=CPP_IMPORT_D3DXMATRIXLOOKATRH
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXORTHORH)
       && token!=CPP_IMPORT_D3DXMATRIXORTHORH
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_CRT_TRIG_LIBM)
       && !CPP_UNARY_TOKEN(token)
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_QSORT)
       && token!=CPP_IMPORT_QSORT
#endif
#ifdef SH2_CRT_CONTINUE
       && token!=CPP_IMPORT__ISMBBLEAD
#endif
       ))lock_stop_at(8,token);
    else{cpp_answered[answered_key].token=token;cpp_answered[answered_key].kept=1;}
    /* The busiest imports of gameplay go straight to their own branch of the chain below (one
       if-else statement: a branch's end leads to the stack adjustment after the chain, as when
       the chain reaches it), instead of passing up to 125 earlier comparisons first. */
#if defined(SH2_WINDOW_CREATION) && defined(CPP_IMPORT_MEMCPY)
    if(token==CPP_IMPORT_MEMCPY)goto cpp_hot_memcpy;
#endif
#ifdef CPP_MEMSET
    if(token==CPP_MEMSET)goto cpp_hot_memset;
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT__STRICMP)
    if(token==CPP_IMPORT__STRICMP)goto cpp_hot_stricmp;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_LONGJMP)
    if(token==CPP_IMPORT_LONGJMP)goto cpp_hot_longjmp;
#endif
#if defined(PROCESS_HEAP) && defined(CPP_SETJMP3)
    if(token==CPP_SETJMP3)goto cpp_hot_setjmp3;
#endif
#ifdef CPP_QPF
    if(token==CPP_QPC)goto cpp_hot_qpc;
#endif
#if defined(SH2_WINDOW_CREATION) && defined(CPP_IMPORT_READFILE)
    if(token==CPP_IMPORT_READFILE)goto cpp_hot_readfile;
#endif
#if defined(SH2_WINDOW_CREATION) && defined(CPP_IMPORT_SETFILEPOINTER)
    if(token==CPP_IMPORT_SETFILEPOINTER)goto cpp_hot_setfilepointer;
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_GETFILEATTRIBUTESA)
    if(token==CPP_IMPORT_GETFILEATTRIBUTESA)goto cpp_hot_getfileattributes;
#endif
#ifdef CPP_STRSTR
    if(token==CPP_STRSTR)goto cpp_hot_strstr;
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT__2)
    if(token==CPP_IMPORT__2){
#ifdef PSYCH_D3D9_NATIVE
        /* XInputGetState(user, state): the host's controllers (roadmap D8). A connected user gets
           its XINPUT_STATE and ERROR_SUCCESS; otherwise ERROR_DEVICE_NOT_CONNECTED (1167) and the
           state is left as it was (Windows capture); a user past 3 is ERROR_BAD_ARGUMENTS (160). */
        const uint32_t user=MEM32(sp+4),state=MEM32(sp+8);
        if(user>3u)result=160;
        else{
            if(!process_access(state,16,3))lock_stop_at(8,token);
            uint8_t words[16];
            if(psych_d9_host_pad(user,words)){memcpy((void *)XBOX_PTR(state),words,16);result=0;}
            else result=1167;
        }
#else
        if(MEM32(sp+4)!=0 || !process_access(MEM32(sp+8),16,3) || window_host_request(4,0,0,NULL)!=1)lock_stop_at(8,token);
        result=1167; /* real SDL has no attached controllers; Windows capture leaves state unchanged */
#endif
    } else
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(PSYCH_D3D9_NATIVE) && defined(CPP_IMPORT_XINPUT1_3_DLL__3)
    if(token==CPP_IMPORT_XINPUT1_3_DLL__3){
        /* XInputSetState(user, vibration): accepted for a connected controller, not played yet. */
        const uint32_t user=MEM32(sp+4),vibration=MEM32(sp+8);
        uint8_t words[16];
        if(user>3u)result=160;
        else if(!process_access(vibration,4,1))lock_stop_at(8,token);
        else result=psych_d9_host_pad(user,words)?0u:1167u;
    } else
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_ENTERCRITICALSECTION)
    if(token==CPP_IMPORT_ENTERCRITICALSECTION){cpp_d3d9_cs_operation(MEM32(sp+4),g_fs_base,1);result=g_eax;}else
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_LEAVECRITICALSECTION)
    if(token==CPP_IMPORT_LEAVECRITICALSECTION){cpp_d3d9_cs_operation(MEM32(sp+4),g_fs_base,0);result=g_eax;}else
#endif
#if defined(SH2_D3DX_CAMERA_PROJECTION) && defined(CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH)
    if(token==CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH){
        /* D3DXMatrixPerspectiveFovRH(out, fovy, aspect, zn, zf) from any caller: the four floats are
           read before anything is stored (d3dx_projection_fixture.h). */
        const uint32_t dest=MEM32(sp+4);
        if(!process_access(sp+8,16,1) || !process_access(dest,64,3))lock_stop_at(8,token);
        uint32_t arguments[4],output[16];memcpy(arguments,XBOX_PTR(sp+8),16);
        if(!cpp_projection_matrix(arguments,output,g_fp_control_word))lock_stop_at(8,token);
        memcpy(XBOX_PTR(dest),output,64);result=dest;
    }else
#endif
#if defined(SH2_D3DX_TRANSLATION_INVERSE) && defined(CPP_IMPORT_D3DXMATRIXINVERSE)
    if(token==CPP_IMPORT_D3DXMATRIXINVERSE){
        /* D3DXMatrixInverse(out, determinant or NULL, matrix) from any caller: the DLL's SSE routine
           loads the whole matrix before it stores, so out may be the matrix itself. The
           determinant may not overlap either matrix (its store order is not measured). */
        const uint32_t dest=MEM32(sp+4),det=MEM32(sp+8),source=MEM32(sp+12);
        if(!process_access(dest,64,3) || !process_access(source,64,1) || (det && !process_access(det,4,3)) ||
           (det && (((uint64_t)det<(uint64_t)dest+64u && dest<(uint64_t)det+4u) ||
                    ((uint64_t)det<(uint64_t)source+64u && source<(uint64_t)det+4u))))lock_stop_at(8,token);
        uint32_t input[16],output[16],determinant;
        memcpy(input,XBOX_PTR(source),64);
        const int inverted=cpp_camera_inverse(input,output,&determinant,g_fp_control_word);
        if(!inverted)lock_stop_at(8,token);
        if(inverted==2)result=0; /* singular: NULL, nothing stored (d3dx_inverse_fixture.h) */
        else{memcpy(XBOX_PTR(dest),output,64);if(det)MEM32(det)=determinant;result=dest;}
    }else
#endif
#if defined(SH2_D3DX_VECTOR_TRANSFORM) && defined(CPP_IMPORT_D3DXVEC4TRANSFORM)
    if(token==CPP_IMPORT_D3DXVEC4TRANSFORM){
        const uint32_t dest=MEM32(sp+4),source=MEM32(sp+8),transform=MEM32(sp+12);
        if(!process_access(dest,16,3) || !process_access(source,16,1) ||
           !process_access(transform,64,1))lock_stop_at(8,token);
        uint32_t input[4],matrix[16],output[4];
        memcpy(input,XBOX_PTR(source),16);memcpy(matrix,XBOX_PTR(transform),64);
        if(!cpp_vec4_transform(input,matrix,output,g_fp_control_word))lock_stop_at(8,token);
        memcpy(XBOX_PTR(dest),output,16);result=dest;
    }else
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXCREATEBUFFER)
    if(token==CPP_IMPORT_D3DXCREATEBUFFER)result=cpp_d3dx_buffer_create(MEM32(sp+4),MEM32(sp+8),token);else
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE)
    if(token==CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE)result=cpp_d3dx_constant_table_create(MEM32(sp+4),MEM32(sp+8),token);else
#endif
#if defined(SH2_D3DX_IDENTITY_ROTATION) && defined(CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION)
    if(token==CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION){
        const uint32_t dest=MEM32(sp+4),source=MEM32(sp+8);
        if(!process_access(dest,64,3) || !process_access(source,16,1) ||
           ((uint64_t)source<(uint64_t)dest+64u && (uint64_t)dest<(uint64_t)source+16u))lock_stop_at(8,token);
        uint32_t quaternion[4],matrix[16];
        memcpy(quaternion,XBOX_PTR(source),sizeof quaternion);
        if(!cpp_matrix_rotation_quaternion(quaternion,matrix,g_fp_control_word))lock_stop_at(8,token);
        memcpy((void *)XBOX_PTR(dest),matrix,sizeof matrix);
        result=dest;
    }else
#endif
#if defined(SH2_D3DX_BOX) && defined(CPP_IMPORT_D3DXFILTERTEXTURE)
    if(token==CPP_IMPORT_D3DXFILTERTEXTURE)result=cpp_d3dx_box(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16));else
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_INITIALIZECRITICALSECTION)
    if(token==CPP_IMPORT_INITIALIZECRITICALSECTION){cpp_d3d9_initialize_cs(MEM32(sp+4));result=g_eax;}else
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DELETECRITICALSECTION)
    if(token==CPP_IMPORT_DELETECRITICALSECTION) {
        cpp_d3d9_delete_cs(MEM32(sp+4));
        result=g_eax;
    } else
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DIRECT3DCREATE9)
    if(token==CPP_IMPORT_DIRECT3DCREATE9)result=cpp_d3d9_factory(MEM32(sp+4));else
#endif
#if defined(SH2_CRT_CONFIG) && defined(CPP_IMPORT_FOPEN)
#ifdef CPP_STDIO
    if(token==CPP_IMPORT_FOPEN)result=stdio_fopen(MEM32(sp+4),MEM32(sp+8));else
#else
    if(token==CPP_IMPORT_FOPEN)result=cpp_crt_config_open(MEM32(sp+4),MEM32(sp+8));else
#endif
#endif
#ifdef CPP_STDIO
    if(stdio_token(token))result=stdio_call(sp,token);else
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COCREATEINSTANCE)
    if(token==CPP_IMPORT_COCREATEINSTANCE)result=cpp_com_activate(sp); else
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_WIDECHARTOMULTIBYTE)
    if(token==CPP_IMPORT_WIDECHARTOMULTIBYTE)result=cpp_ole_ascii_conversion(sp);else
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT__MBCTOUPPER)
    if(token==CPP_IMPORT__MBCTOUPPER){uint32_t a=MEM32(sp+4);if(a>127)lock_stop_at(8,token);result=a>=97&&a<=122?a-32:a;}else
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_SYSSTRINGLEN)
    if(token==CPP_IMPORT_SYSSTRINGLEN){uint32_t a=MEM32(sp+4);int n=a?cpp_ole_bstr_index(a):0;if(n<0)lock_stop_at(8,token);result=a?cpp_ole_strings[n].bytes/2:0;}else
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTCLEAR)
    if(token==CPP_IMPORT_VARIANTCLEAR)result=cpp_ole_variant_clear(MEM32(sp+4)); else
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTINIT)
    if(token==CPP_IMPORT_VARIANTINIT){cpp_ole_variant_init(MEM32(sp+4));result=g_eax;} else
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COUNINITIALIZE)
    if(token==CPP_IMPORT_COUNINITIALIZE){cpp_com_uninitialize(g_fs_base);result=g_eax;}else
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COINITIALIZE)
    if(token==CPP_IMPORT_COINITIALIZE){
        if(MEM32(sp+4) || g_fs_base!=PROCESS_TIB)lock_stop_at(8,token);
        result=cpp_com_initialize(g_fs_base,2);
    } else
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT_DIRECTINPUT8CREATE)
    if(token==CPP_IMPORT_DIRECTINPUT8CREATE)result=cpp_dinput_factory(sp); else
#endif
#if defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_GETKEYBOARDLAYOUT)
    if(token==CPP_IMPORT_GETKEYBOARDLAYOUT){if(MEM32(sp+4)||g_fs_base!=PROCESS_TIB)lock_stop_at(8,token);result=CPP_KEYBOARD_LAYOUT;} else
#endif
#if defined(SH2_PATH_SERVICES) && defined(CPP_IMPORT_TOLOWER)
    if(token==CPP_IMPORT_TOLOWER){result=cpp_tolower(MEM32(sp+4));} else
#endif
#if defined(SH2_PATH_SERVICES) && defined(CPP_IMPORT__SPLITPATH)
    if(token==CPP_IMPORT__SPLITPATH){uint32_t args[5];for(unsigned k=0;k<5;k++)args[k]=MEM32(sp+4+4*k);result=cpp_splitpath(args);} else
#endif
#if defined(CPP_USER_UI_LANGUAGE) && defined(CPP_IMPORT_GETUSERDEFAULTUILANGUAGE)
    if(token==CPP_IMPORT_GETUSERDEFAULTUILANGUAGE){result=CPP_USER_UI_LANGUAGE;} else
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSALLOC)
    if(token==CPP_IMPORT_TLSALLOC){result=cpp_tls_call(0,0,0);} else
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSFREE)
    if(token==CPP_IMPORT_TLSFREE){result=cpp_tls_call(1,MEM32(sp+4),0);} else
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSGETVALUE)
    if(token==CPP_IMPORT_TLSGETVALUE){result=cpp_tls_call(2,MEM32(sp+4),0);} else
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSSETVALUE)
    if(token==CPP_IMPORT_TLSSETVALUE){result=cpp_tls_call(3,MEM32(sp+4),MEM32(sp+8));} else
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_SETLASTERROR)
    if(token==CPP_IMPORT_SETLASTERROR){result=cpp_tls_call(4,MEM32(sp+4),0);} else
#endif
#ifdef SH2_WINDOW_CREATION
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_WRITEFILE)
    if(token==CPP_IMPORT_WRITEFILE){uint32_t args[5];for(unsigned k=0;k<5;k++)args[k]=MEM32(sp+4+4*k);result=cpp_userdata_io(args,1);} else
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_FLUSHFILEBUFFERS)
    if(token==CPP_IMPORT_FLUSHFILEBUFFERS){uint32_t args[1];for(unsigned k=0;k<1;k++)args[k]=MEM32(sp+4+4*k);result=cpp_userdata_service(0,args);} else
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_SETENDOFFILE)
    if(token==CPP_IMPORT_SETENDOFFILE){uint32_t args[1];for(unsigned k=0;k<1;k++)args[k]=MEM32(sp+4+4*k);result=cpp_userdata_service(1,args);} else
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_GETFILESIZE)
    if(token==CPP_IMPORT_GETFILESIZE){uint32_t args[2];for(unsigned k=0;k<2;k++)args[k]=MEM32(sp+4+4*k);
        const unsigned slot=(args[0]-0x0f080100u)/16;
        if(args[0]>=0x0f080100u&&(args[0]-0x0f080100u)%16==0&&slot<CPP_FILE_SLOTS&&cpp_files[slot].file&&!cpp_files[slot].userdata){
            /* A read-only game file (the source of the game's file copy, 0x6A7BEB): its size at open. */
            if(args[1]&&!process_access(args[1],4,3))exit(91);
            if(args[1])MEM32(args[1])=cpp_files[slot].words[5];
            result=cpp_files[slot].words[4];
        } else result=cpp_userdata_service(2,args);} else
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_CLOSEHANDLE)
    if(token==CPP_IMPORT_CLOSEHANDLE){uint32_t args[1];for(unsigned k=0;k<1;k++)args[k]=MEM32(sp+4+4*k);
#ifdef CPP_CREATEMUTEX
        if(cpp_close_mutex(args[0]))result=1;
        else
#endif
#ifdef SH2_WHOLE_GAME
        if(guest_threads_is_handle(args[0])){guest_threads_close(args[0]);result=1;} /* a running thread keeps running */
        else if(cpp_event_slot(args[0])>=0)result=cpp_close_event(args[0]);
        else
#endif
        { /* a file handle; the braces keep thread and event handles out of the slot arithmetic */
        if(args[0]<0x0f080100u||args[0]>=0x0f080100u+16u*CPP_FILE_SLOTS||(args[0]-0x0f080100u)%16)lock_stop_at(8,token);
        unsigned slot=(args[0]-0x0f080100u)/16;
        if(cpp_files[slot].file && !cpp_files[slot].userdata) { /* read-only game file */
            if(fclose(cpp_files[slot].file))lock_stop_at(8,token);
            cpp_readonly_close(slot);
            cpp_files[slot].file=NULL;cpp_files[slot].words[0]=0;cpp_file_totals[2]++;result=1;
        } else result=cpp_userdata_service(3,args);}} else
#endif
#ifdef CPP_IMPORT_GETFILETIME
    if(token==CPP_IMPORT_GETFILETIME) {
        uint32_t args[4];for(unsigned k=0;k<4;k++)args[k]=MEM32(sp+4+4*k);
        result=cpp_file_time(args);
    } else
#endif
#ifdef CPP_IMPORT_SETFILEPOINTER
    if(token==CPP_IMPORT_SETFILEPOINTER) { cpp_hot_setfilepointer:;
        uint32_t args[4];for(unsigned i=0;i<4;i++)args[i]=MEM32(sp+4+4*i);
        result=cpp_seek_file(args);
    } else
#endif
#ifdef CPP_IMPORT_READFILE
    if(token==CPP_IMPORT_READFILE) { cpp_hot_readfile:;
        uint32_t args[5];for(unsigned i=0;i<5;i++)args[i]=MEM32(sp+4+4*i);
        result=cpp_read_file(args);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_CREATEEVENTA)
    if(token==CPP_IMPORT_CREATEEVENTA) {
        uint32_t args[4];for(unsigned i=0;i<4;i++)args[i]=MEM32(sp+4+4*i);
        result=cpp_create_event(args);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GETOVERLAPPEDRESULT)
    if(token==CPP_IMPORT_GETOVERLAPPEDRESULT) {
        uint32_t args[4];for(unsigned i=0;i<4;i++)args[i]=MEM32(sp+4+4*i);
        result=cpp_overlapped_result(args);
    } else
#endif
#ifdef CPP_IMPORT_CREATEFILEA
    if(token==CPP_IMPORT_CREATEFILEA) {
        uint32_t args[7];for(unsigned i=0;i<7;i++)args[i]=MEM32(sp+4+4*i);
        static char create_note[400];
        snprintf(create_note,sizeof create_note,"%s (CreateFileA access %08X share %X security %08X creation %u flags %08X template %08X, return %08X)",
                 cpp_checked_string(args[0],260),args[1],args[2],args[3],args[4],args[5],args[6],MEM32(sp));
        lock_stop_note=create_note;
#ifdef SH2_USERDATA_SERVICES
        /* A file inside a sub-folder of the game folder (a profile under Profiles\, for one),
           by a full path or relative to it: writes go to the user-data overlay's copy of the
           sub-folder (userdata_fixture.h); reads take the overlay's file when it has one, else
           the game folder's, opened by the part of the path after the game folder. */
        const uint32_t inside=cpp_game_folder_prefix(args[0]);
        char overlay[260];
        if(inside&&strchr(cpp_checked_string(args[0]+inside,260),'\\')) {
            if((args[1]&0x40000000u)||cpp_userdata_path(args[0],overlay)||cpp_userdata_deleted(overlay))result=cpp_open_userdata(args);
            else {args[0]+=inside;result=cpp_open_readonly(args);}
        } else
        if((args[1]&0x40000000u)||strchr(cpp_checked_string(args[0],260),':'))result=cpp_open_userdata(args);
        else if(strchr(cpp_checked_string(args[0],260),'\\')) {
            if(cpp_userdata_path(args[0],overlay)||cpp_userdata_deleted(overlay))result=cpp_open_userdata(args);else result=cpp_open_readonly(args);
        }
        else {if(cpp_userdata_path(args[0],overlay)||cpp_userdata_deleted(overlay))result=cpp_open_userdata(args);else result=cpp_open_readonly(args);}
#else
        result=cpp_open_readonly(args);
#endif
        lock_stop_note=NULL;
    } else
#endif
#ifdef CPP_IMPORT_GETVERSIONEXA
    if(token==CPP_IMPORT_GETVERSIONEXA) {
        uint32_t address=MEM32(sp+4);
        if(!process_access(address,4,1))exit(91);
        if(MEM32(address)!=148)lock_stop_at(8,token);
        if(!process_access(address,148,3))exit(91);
        result=GetVersionExA(); /* unchanged SH2 virtual Windows XP profile */
    } else
#endif
#ifdef CPP_IMPORT_MEMMOVE
    if(token==CPP_IMPORT_MEMMOVE) {
        uint32_t dst=MEM32(sp+4),src=MEM32(sp+8),n=MEM32(sp+12);
        if(n>0x100000 || !process_access(dst,n?n:1,3) || !process_access(src,n?n:1,1))exit(91);
        if(n)memmove((void *)XBOX_PTR(dst),(const void *)XBOX_PTR(src),n);
        result=dst;
    } else
#endif
#ifdef CPP_IMPORT_MEMCPY
    if(token==CPP_IMPORT_MEMCPY) { cpp_hot_memcpy:;
        uint32_t dst=MEM32(sp+4),src=MEM32(sp+8),n=MEM32(sp+12);
        if(n>0x100000 || !process_access(dst,n?n:1,3) || !process_access(src,n?n:1,1))exit(91);
        if(n && (uint64_t)dst<src+(uint64_t)n && (uint64_t)src<dst+(uint64_t)n)lock_stop_at(8,token);
        if(n)memcpy((void *)XBOX_PTR(dst),(const void *)XBOX_PTR(src),n);
        result=dst;
    } else
#endif
#ifdef CPP_IMPORT__STRNICMP
    if(token==CPP_IMPORT__STRNICMP) {
        result=cpp_ascii_strnicmp(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12));
    } else
#endif
#ifdef CPP_IMPORT_GETENV
    if(token==CPP_IMPORT_GETENV) {
        const char *name=cpp_checked_string(MEM32(sp+4),240);
        if(!*name || strchr(name,'=') || MEM32(0x795de8)!=PROCESS_CRT+0x210 || MEM32(PROCESS_CRT+0x210))
            lock_stop_at(8,token);
        result=0; /* lookup in the actual declared, live empty guest environment */
    } else
#endif
#ifdef CPP_IMPORT_CREATEWINDOWEXA
    if(token==CPP_IMPORT_CREATEWINDOWEXA) {
        uint32_t args[12];for(unsigned i=0;i<12;i++)args[i]=MEM32(sp+4+4*i);
        result=cpp_create_window(args);
    } else
#endif
#ifdef CPP_WINDOW_MESSAGES
    if(cpp_message_token(token)) {
        result=cpp_message_call(sp,token);
    } else
#endif
#ifdef CPP_IMPORT_DEFWINDOWPROCA
    if(token==CPP_IMPORT_DEFWINDOWPROCA) {
        result=cpp_def_window_proc(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16));
    } else
#endif
#endif
#ifdef CPP_IMPORT_GETDESKTOPWINDOW
    if(token==CPP_IMPORT_GETDESKTOPWINDOW) {result=cpp_get_desktop();} else
#endif
#ifdef CPP_REGISTERCLASS
    if(token==CPP_REGISTERCLASS) {result=cpp_register_class(MEM32(sp+4));} else
#endif
#ifdef CPP_LOADIMAGE
    if(token==CPP_LOADIMAGE) {result=cpp_load_icon(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16),MEM32(sp+20),MEM32(sp+24));} else
#endif
#ifdef CPP_LOADSTRING
    if(token==CPP_LOADSTRING) {result=cpp_load_string(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16));} else
#endif
#ifdef CPP_CREATEMUTEX
    if(token==CPP_CREATEMUTEX) {
        if(MEM32(sp+4))lock_stop_at(8,token);
        const char *name=MEM32(sp+12)?cpp_checked_string(MEM32(sp+12),260):NULL;
        if(name && !strncmp(name,"Local",5) && name[5]==92)name+=6;
        const char *rest=name;
        if(name && !strncmp(name,"Global",6) && name[6]==92)rest+=7;
        if(name && (!*rest || strchr(rest,92))) {
            MEM32(g_fs_base+0x34)=123;result=0;
        } else {
            unsigned object=16;int existed=0;
            for(unsigned i=0;i<16;i++)if(cpp_mutexes[i].used && name && cpp_mutexes[i].named && !strcmp(cpp_mutexes[i].name,name)){object=i;existed=1;break;}
            if(object==16)for(unsigned i=0;i<16;i++)if(!cpp_mutexes[i].used){object=i;break;}
            if(object==16 || cpp_mutex_handle_count==32)lock_stop_at(8,token);
            if(!existed) {
                cpp_mutexes[object].used=1;cpp_mutexes[object].named=name!=NULL;
                if(name)strcpy(cpp_mutexes[object].name,name);
                cpp_mutexes[object].owner=MEM32(sp+8)?MEM32(g_fs_base+0x24):0;
                cpp_mutexes[object].count=MEM32(sp+8)!=0;
            }
            cpp_mutexes[object].references++;cpp_mutex_handle_object[cpp_mutex_handle_count]=object;
            result=CPP_MUTEX_HANDLE_BASE+16u*cpp_mutex_handle_count++;
            MEM32(g_fs_base+0x34)=existed?183u:0u;
        }
    } else
#endif
#ifdef CPP_LASTERROR
    if(token==CPP_LASTERROR) {result=MEM32(g_fs_base+0x34);} else
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT__STRICMP)
    if(token==CPP_IMPORT__STRICMP) {cpp_hot_stricmp:; result=cpp_ascii_stricmp(MEM32(sp+4),MEM32(sp+8));} else
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDFIRSTFILEA)
    if(token==CPP_IMPORT_FINDFIRSTFILEA) {result=cpp_find_first(MEM32(sp+4),MEM32(sp+8));} else
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDNEXTFILEA)
    if(token==CPP_IMPORT_FINDNEXTFILEA) {result=cpp_find_next(MEM32(sp+4),MEM32(sp+8));} else
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDCLOSE)
    if(token==CPP_IMPORT_FINDCLOSE) {result=cpp_find_close(MEM32(sp+4));} else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_GETFILEATTRIBUTESA)
    if(token==CPP_IMPORT_GETFILEATTRIBUTESA) { cpp_hot_getfileattributes:;
#ifdef SH2_PATH_SERVICES
        result=cpp_attributes(MEM32(sp+4));
#else
        result=cpp_missing_file_attributes(MEM32(sp+4),token);
#endif
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_VSPRINTF_S)
    if(token==CPP_IMPORT_VSPRINTF_S) {
        result=cpp_secure_vsprintf(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16),token);
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT__VSNPRINTF)
    if(token==CPP_IMPORT__VSNPRINTF) {
        result=cpp_legacy_snprintf(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16),token);
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_VSPRINTF)
    if (token == CPP_IMPORT_VSPRINTF) {
        if (!process_access(sp + 4u, 12u, 1)) lock_stop_at(8, token);
        result = cpp_secure_vsprintf(MEM32(sp + 4u), 65536u, MEM32(sp + 8u), MEM32(sp + 12u), token);
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_SPRINTF)
    if(token==CPP_IMPORT_SPRINTF) {
        /* The formatter's secure path: complete output plus NUL, no errno change. */
        result=cpp_secure_vsprintf(MEM32(sp+4),65536u,MEM32(sp+8),sp+12,token);
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT__SNPRINTF)
    if(token==CPP_IMPORT__SNPRINTF) {
        result=cpp_legacy_snprintf(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),sp+16,token);
    } else
#endif
#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_SSCANF)
    if(token==CPP_IMPORT_SSCANF) {
        result=cpp_sscanf(sp,token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRTOD)
    if (token == CPP_IMPORT_STRTOD) {
        cpp_strtod(sp, token, 1);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRTOD) && defined(CPP_IMPORT_ATOF)
    if (token == CPP_IMPORT_ATOF) {
        cpp_strtod(sp, token, 0);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRUPR)
    if (token == CPP_IMPORT__STRUPR) {
        result = cpp_strupr(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__STRREV)
    if (token == CPP_IMPORT__STRREV) {
        result = cpp_strrev(sp, token);
    } else
#endif
#ifdef CPP_CRT_TIME
    if (token == CPP_IMPORT__TIME64) {
        result = crt_time64(sp, token);
    } else if (token == CPP_IMPORT__LOCALTIME64) {
        result = crt_localtime64(sp, token);
    } else if (token == CPP_IMPORT_STRFTIME) {
        result = crt_strftime(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_MAPVIRTUALKEYEXA)
    if (token == CPP_IMPORT_MAPVIRTUALKEYEXA) {
        result = cpp_map_virtual_key(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_ATOI)
    if (token == CPP_IMPORT_ATOI) {
        result = cpp_atoi(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_OUTPUTDEBUGSTRINGA)
    if (token == CPP_IMPORT_OUTPUTDEBUGSTRINGA) {
        /* No debugger is attached, so Windows does nothing with the text. It goes to the
           program's log. The function returns nothing; EAX is left as it was. */
        if (!process_access(sp + 4, 4, 1))
            lock_stop_at(8, token);
        fprintf(stderr, "game debug output: %s", cpp_checked_string(MEM32(sp + 4), 0x10000u));
        result = g_eax;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_SENDINPUT)
    if (token == CPP_IMPORT_SENDINPUT) {
        /* SendInput(cInputs, pInputs, cbSize). The game sends one mouse move of zero distance
           every 30 seconds to keep the screen saver away. Nothing needs injecting for that
           (on Windows the window under the pointer would also get a WM_MOUSEMOVE, which is
           not modelled). Any other input stops the run. Returns the number of events sent. */
        static const uint32_t idle_move[7] = {0u /* INPUT_MOUSE */, 0u, 0u, 0u, 1u /* MOUSEEVENTF_MOVE */, 0u, 0u};
        if (!process_access(sp + 4, 12, 1) || MEM32(sp + 4) != 1u || MEM32(sp + 12) != 28u ||
            !process_access(MEM32(sp + 8), 28, 1) || memcmp((const void *)XBOX_PTR(MEM32(sp + 8)), idle_move, sizeof idle_move))
            lock_stop_at(8, token);
        result = 1;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT__CIFMOD)
    if (token == CPP_IMPORT__CIFMOD) {
        /* _CIfmod: ST(1) modulo ST(0), popped to ST(0). For finite operands and a non-zero
           divisor the remainder is exact, so the host fmod gives the same bits. Other
           operands take the Microsoft error path, which is not implemented. */
        if (g_fp_top < 0 || g_fp_top > 7)
            lock_stop_at(8, token);
        const unsigned dividend_index = (unsigned)(g_fp_top + 1) & 7u;
        const double dividend = g_fp_stack[dividend_index], divisor = g_fp_stack[g_fp_top];
        if (!isfinite(dividend) || !isfinite(divisor) || divisor == 0.0)
            lock_stop_at(8, token);
        g_fp_stack[dividend_index] = fmod(dividend, divisor);
        g_fp_top = (int)dividend_index;
        result = 0; /* as the other _CI functions here: the value is in ST(0) */
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_FLOOR)
    if (token == CPP_IMPORT_FLOOR) {
        cpp_round_whole(sp, token, 0);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_CEIL)
    if (token == CPP_IMPORT_CEIL) {
        cpp_round_whole(sp, token, 1);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRNCAT)
    if (token == CPP_IMPORT_STRNCAT) {
        result = cpp_strncat(sp, token);
    } else
#endif
#ifdef CPP_BINK
    if (bink_token(token)) {
        result = bink_call(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCHR)
    if (token == CPP_IMPORT_STRCHR) {
        result = cpp_strchr(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRPBRK)
    if (token == CPP_IMPORT_STRPBRK) {
        result = cpp_strpbrk(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STRCSPN)
    if (token == CPP_IMPORT_STRCSPN) {
        result = cpp_strcspn(sp, token);
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_MEMCHR)
    if (token == CPP_IMPORT_MEMCHR) {
        result = cpp_memchr(sp, token);
    } else
#endif
#ifdef SH2_WHOLE_GAME
#ifdef CPP_IMPORT_CREATETHREAD
    if(token==CPP_IMPORT_CREATETHREAD) {
        if(!process_access(sp+4,24,1) || (MEM32(sp+24) && !process_access(MEM32(sp+24),4,3)))lock_stop_at(8,token);
        result=guest_threads_create(MEM32(sp+4),MEM32(sp+8),MEM32(sp+12),MEM32(sp+16),MEM32(sp+20),MEM32(sp+24));
    } else
#endif
#ifdef CPP_IMPORT_GETEXITCODETHREAD
    if(token==CPP_IMPORT_GETEXITCODETHREAD) {
        const uint32_t handle=MEM32(sp+4),out=MEM32(sp+8);
        if(!guest_threads_is_handle(handle) || !process_access(out,4,3))lock_stop_at(8,token);
        const uint32_t code=guest_threads_exit_code(handle);
        MEM32(out)=code;result=1;
    } else
#endif
#ifdef CPP_IMPORT_SLEEP
    if(token==CPP_IMPORT_SLEEP) {
        guest_threads_yield();result=0;
    } else
#endif
#ifdef CPP_IMPORT_GETCURRENTTHREADID
    if(token==CPP_IMPORT_GETCURRENTTHREADID) {
        result=MEM32(g_fs_base+0x24u);
    } else
#endif
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_LONGJMP)
    if(token==CPP_IMPORT_LONGJMP) { cpp_hot_longjmp:;
        /* longjmp(jmp_buf, value): does not return on success; any refusal stops the run. */
        if(!process_access(sp+4,8,1) || !process_access(MEM32(sp+4),40,1))lock_stop_at(8,token);
        const nonlocal_status why=guest_longjmp(MEM32(sp+4),MEM32(sp+8),rec_jump);
        static const char *const reasons[]={"","no active or suspended _setjmp3 context matches the buffer",
            "the frame that called setjmp has returned","not a VC90 jmp_buf, or it names an unwind function",
            "SEH frames registered since setjmp would have to be unwound"};
        if(why==NONLOCAL_NOT_ARMED)
            fprintf(stderr,"longjmp: buffer %08X, saved ESP %08X, resume EIP %08X\n",
                    MEM32(sp+4),MEM32(MEM32(sp+4)+16),MEM32(MEM32(sp+4)+20));
        lock_stop_note=reasons[why<=NONLOCAL_NEEDS_UNWIND?why:0];
        lock_stop_at(8,token);
    } else
#endif
#ifdef CPP_IMPORT_STRTOK
    if(token==CPP_IMPORT_STRTOK) {
        /* Same host-C tokenizer model as SH2 msvcrt.c:c_strtok, with explicit
           per-guest-thread continuation and checked guest spans. */
        uint32_t start=MEM32(sp+4);const char *delim=cpp_checked_string(MEM32(sp+8),260);
        char *cursor=start?(char *)XBOX_PTR(start):cpp_strtok_state;
        if(cursor){
            uint32_t va=(uint32_t)((uintptr_t)cursor-g_xbox_mem_offset);
            const char *checked=cpp_checked_string(va,4096);
            if(!process_access(va,(uint32_t)strlen(checked)+1,3))exit(91);
            char *found=strtok_r(start?cursor:NULL,delim,&cpp_strtok_state);
            result=found?(uint32_t)((uintptr_t)found-g_xbox_mem_offset):0;
        } else result=0;
    } else
#endif
#ifdef CPP_STRSTR
    if(token==CPP_STRSTR) { cpp_hot_strstr:;
        uint32_t start=MEM32(sp+4);
        /* Any readable zero-terminated strings; the game searches whole text files. */
        const char *haystack=cpp_checked_string(start,0x1000000u),*needle=cpp_checked_string(MEM32(sp+8),0x1000000u);
        const char *found=strstr(haystack,needle);
        result=found?start+(uint32_t)(found-haystack):0;
    } else
#endif
#ifdef SH2_STEAM_CLIENT_ABSENT
#ifdef CPP_IMPORT_STEAMAPI_REGISTERCALLBACK
    if(token==CPP_IMPORT_STEAMAPI_REGISTERCALLBACK) {
        uint32_t callback=MEM32(sp+4),id=MEM32(sp+8),registry=PROCESS_CRT+0xe00,count=MEM32(registry);
        if(MEM32(PROCESS_CRT+0x760)!=0x53544d30u || MEM32(PROCESS_CRT+0x764)!=2u ||
           MEM32(PROCESS_CRT+0x768) || MEM32(PROCESS_CRT+0x76c) ||
           (callback&3u) || !process_access(callback,12,3) || count>=32u)lock_stop_at(8,token);
        for(unsigned i=0;i<count;i++)if(MEM32(registry+4+8*i)==callback)lock_stop_at(8,token);
        MEM8(callback+4)|=1u;MEM32(callback+8)=id;
        MEM32(registry+4+count*8)=callback;MEM32(registry+8+count*8)=id;MEM32(registry)=count+1;
        MEM32(g_fs_base+0x34)=0;result=0; /* void registration, no Steam-client capability */
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_UNREGISTERCALLBACK)
    if(token==CPP_IMPORT_STEAMAPI_UNREGISTERCALLBACK) {
        const uint32_t callback=MEM32(sp+4),registry=PROCESS_CRT+0xe00,count=MEM32(registry);
        if((callback&3u) || !process_access(callback,12,3) || count>32u)lock_stop_at(8,token);
        if(MEM8(callback+4)&1u) {
            unsigned slot=0;
            while(slot<count && MEM32(registry+4+8*slot)!=callback)slot++;
            if(slot==count || MEM32(registry+8+8*slot)!=MEM32(callback+8))lock_stop_at(8,token);
            const uint32_t row=registry+4+8*slot;
            memmove((void *)XBOX_PTR(row),(const void *)XBOX_PTR(row+8),8u*(count-slot-1));
            MEM32(registry+4+8*(count-1))=0;
            MEM32(registry+8+8*(count-1))=0;
            MEM32(registry)=count-1;
            MEM8(callback+4)&=0xfeu;
        }
        result=g_eax; /* void; last error and callback ID are unchanged */
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_QSORT)
    if(token==CPP_IMPORT_QSORT) {
        cpp_qsort_call(sp,token);
        result=g_eax; /* void */
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_CRT_TRIG_LIBM)
    if(CPP_UNARY_TOKEN(token)) {
        /* crt_unary_fixture.h: argument and result in ST(0); EAX 0 as for the other _CI calls. */
        if(!cpp_unary_apply((unsigned)cpp_unary_kind(token),g_fp_stack,g_fp_top&7,g_fp_control_word))lock_stop_at(8,token);
        result=0;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXORTHORH)
    if(token==CPP_IMPORT_D3DXMATRIXORTHORH) {
        /* d3dx_ortho_fixture.h: D3DXMatrixOrthoRH(out, w, h, zn, zf), the floats on the stack. */
        const uint32_t dest=MEM32(sp+4);
        if(!process_access(sp+8,16,1) || !process_access(dest,64,3))lock_stop_at(8,token);
        uint32_t input[4],matrix[16];
        memcpy(input,XBOX_PTR(sp+8),sizeof input);
        if(!cpp_matrix_ortho_rh(input,matrix,g_fp_control_word))lock_stop_at(8,token);
        memcpy((void *)XBOX_PTR(dest),matrix,sizeof matrix);
        result=dest;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXREFLECT)
    if (token == CPP_IMPORT_D3DXMATRIXREFLECT) {
        if (!process_access(sp + 4u, 8u, 1)) lock_stop_at(8, token);
        const uint32_t dest = MEM32(sp + 4u), plane = MEM32(sp + 8u);
        if (!process_access(dest, 64, 3) || !process_access(plane, 16, 1)) lock_stop_at(8, token);
        uint32_t input[4], matrix[16];
        memcpy(input, XBOX_PTR(plane), sizeof input);
        if (!cpp_matrix_reflect(input, matrix)) lock_stop_at(8, token);
        memcpy(XBOX_PTR(dest), matrix, sizeof matrix);
        result = dest;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXLOOKATRH)
    if(token==CPP_IMPORT_D3DXMATRIXLOOKATRH) {
        /* d3dx_lookat_fixture.h; the output may not overlap the vectors it reads. */
        const uint32_t dest=MEM32(sp+4),vectors[3]={MEM32(sp+8),MEM32(sp+12),MEM32(sp+16)};
        if(!process_access(dest,64,3))lock_stop_at(8,token);
        uint32_t words[3][3],matrix[16];
        for(unsigned i=0;i<3;i++){
            if(!process_access(vectors[i],12,1) ||
               ((uint64_t)vectors[i]<(uint64_t)dest+64u && (uint64_t)dest<(uint64_t)vectors[i]+12u))lock_stop_at(8,token);
            memcpy(words[i],XBOX_PTR(vectors[i]),12);
        }
        if(!cpp_matrix_look_at_rh(words[0],words[1],words[2],matrix,g_fp_control_word))lock_stop_at(8,token);
        memcpy((void *)XBOX_PTR(dest),matrix,sizeof matrix);
        result=dest;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONMULTIPLY)
    if(token==CPP_IMPORT_D3DXQUATERNIONMULTIPLY) {
        /* d3dx_quatmul_fixture.h: D3DXQuaternionMultiply(out, q1, q2). The DLL loads both before it
           stores, so out may be either input. */
        const uint32_t dest=MEM32(sp+4),first=MEM32(sp+8),second=MEM32(sp+12);
        if(!process_access(dest,16,3) || !process_access(first,16,1) || !process_access(second,16,1))lock_stop_at(8,token);
        uint32_t a[4],b[4],out[4];
        memcpy(a,XBOX_PTR(first),16);memcpy(b,XBOX_PTR(second),16);
        if(!cpp_quaternion_multiply(a,b,out))lock_stop_at(8,token);
        memcpy((void *)XBOX_PTR(dest),out,16);
        result=dest;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX)
    if(token==CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX) {
        /* d3dx_quaternion_fixture.h; the output may not overlap the matrix it reads. */
        const uint32_t dest=MEM32(sp+4),source=MEM32(sp+8);
        if(!process_access(dest,16,3) || !process_access(source,64,1) ||
           ((uint64_t)source<(uint64_t)dest+16u && (uint64_t)dest<(uint64_t)source+64u))lock_stop_at(8,token);
        uint32_t matrix[16],quaternion[4];
        memcpy(matrix,XBOX_PTR(source),sizeof matrix);
        if(!cpp_quaternion_rotation_matrix(matrix,quaternion,g_fp_control_word))lock_stop_at(8,token);
        memcpy((void *)XBOX_PTR(dest),quaternion,sizeof quaternion);
        result=dest;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GLOBALMEMORYSTATUS)
    if(token==CPP_IMPORT_GLOBALMEMORYSTATUS) {
        /* memory_status.h. Free guest address space: the 2 GB user range less the guest's
           regions and VirtualAlloc reservations inside it. */
        const uint32_t status=MEM32(sp+4);
        GuestHostMemory host;
        if(!process_access(status,32,3) || !guest_host_memory(&host))lock_stop_at(8,token);
        uint64_t used=0;
        for(size_t i=0;i<sizeof(process_regions)/sizeof(*process_regions);i++){
            const uint64_t start=process_regions[i].va<0x10000u?0x10000u:process_regions[i].va;
            const uint64_t end=(uint64_t)process_regions[i].va+process_regions[i].size;
            if(end>start&&start<0x7ffe0000u)used+=(end>0x7ffe0000u?0x7ffe0000u:end)-start;
        }
        for(unsigned i=0;i<cpp_virtual_count;i++)used+=(cpp_virtual_table[i][1]+0xffffu)&~0xffffu;
        uint32_t words[8];
        guest_memory_status(&host,used<0x7ffd0000u?(uint32_t)(0x7ffd0000u-used):0u,words);
        memcpy(XBOX_PTR(status),words,32);
        result=g_eax; /* void */
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_RUNCALLBACKS)
    if(token==CPP_IMPORT_STEAMAPI_RUNCALLBACKS) {
        /* Measured with the game's steam_api.dll and no Steam client loaded
           (manifests/windows/steam_no_client_reference.json): no registered callback runs, the
           last error is unchanged, EAX is 0. The DLL also leaves ECX holding the last error and
           EDX 0; the game's code does not read either after the call, and only EAX is applied. */
        result=0;
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_STEAMAPI_SHUTDOWN)
    if(token==CPP_IMPORT_STEAMAPI_SHUTDOWN) {
        /* The pinned SDK returns with EAX zero and leaves last error alone after failed
         * initialization. There is no Steam client or pipe to release in this profile. */
        result=0;
    } else
#endif
    if(token==CPP_IMPORT_STEAMAPI_INIT) {
        if(MEM32(PROCESS_CRT+0x760)!=0x53544d30u ||
           MEM32(PROCESS_CRT+0x764)!=2u || MEM32(PROCESS_CRT+0x768) ||
           MEM32(PROCESS_CRT+0x76c) ||
           strcmp(cpp_checked_string(PROCESS_CRT+0x600,260),"C:\\Psychonauts"))
            lock_stop_at(8,token);
        MEM32(g_fs_base+0x34)=126u; /* module absence, not authentication failure */
        result=0; /* original SDK's observed no-client outcome */
    } else
#endif
#ifdef SH2_CRT_CONTINUE
    if(token==CPP_IMPORT__ISMBBLEAD) {
        if(MEM32(sp+4)>=128u)lock_stop_at(8,token);
        result=0;
    } else
#endif
#ifdef SH2_GUEST_TIMING
    if(token==CPP_IMPORT_GETDISKFREESPACEA) {
        /* NULL is the root of the current directory (the game folder, PROCESS_CRT+0x600): a new
           profile checks the free space that way (0x553D2B). */
        const char *root=cpp_checked_string(MEM32(sp+4)?MEM32(sp+4):PROCESS_CRT+0x600,260);
        if(strncmp(root,"C:\\",3) && strncmp(root,"c:\\",3))lock_stop_at(8,token);
        if(MEM32(sp+4) && root[3])lock_stop_at(8,token);
        uint32_t values[4];
        for(unsigned i=0;i<4;i++)values[i]=MEM32(PROCESS_CRT+0x740+4*i);
        if(!values[0] || !values[1] || !values[3] || values[2]>values[3])lock_stop_at(8,token);
        for(unsigned i=0;i<4;i++)if(!process_access(MEM32(sp+8+4*i),4,3))exit(91);
        for(unsigned i=0;i<4;i++)MEM32(MEM32(sp+8+4*i))=values[i];
        result=1;
    } else if(token==CPP_IMPORT_GETPROCADDRESS&&MEM32(sp+4)==CPP_OPENAL_MODULE) {
#ifdef SH2_D3DX_BUFFER
#ifdef CPP_LOADLIBRARYA
        if (!cpp_openal_module_refs) lock_stop_at(8,token);
#endif
        const char *export_name=cpp_checked_string(MEM32(sp+8),260);unsigned index=0;
        while(index<10u&&strcmp(export_name,cpp_openal_exports[index]))index++;
        if(index==10u)lock_stop_at(8,token);
        result=CPP_OPENAL_TOKENS+4u*index; /* openal_fixture.h */
#else
        lock_stop_at(8,token);
#endif
    } else if(token==CPP_IMPORT_GETPROCADDRESS) {
        if(MEM32(PROCESS_CRT+0x720)!=1u)lock_stop_at(8,token);
        uint32_t module=MEM32(sp+4),name=MEM32(sp+8);
        const char *symbol=cpp_checked_string(name,260);
        if(module!=0x0f020000u || (strcmp(symbol,"IsTransgaming") && strcmp(symbol,"TGGetOS")))lock_stop_at(8,token);
        MEM32(PROCESS_TIB+0x34)=127u;result=0;
    } else if(token==CPP_IMPORT_GETMODULEHANDLEA) {
        if(MEM32(PROCESS_CRT+0x720)!=1u)lock_stop_at(8,token);
        uint32_t name=MEM32(sp+4);
        if(!name)result=PROCESS_IMAGE_BASE;
        else {
            const char *s=cpp_checked_string(name,260);char module[260];unsigned n=0;
            do {unsigned char c=(unsigned char)s[n];module[n]=(c>='A' && c<='Z')?c+32:c;n++;}while(s[n-1]);
            if(!strcmp(module,"ntdll.dll"))result=0x0f020000u;
            else lock_stop_at(8,token);
        }
    } else if(token==CPP_IMPORT__GETCWD) {
        /* _getcwd(buffer, maxlen). With (NULL, 0) the library allocates the string. With a
           buffer it copies the path when it fits (maxlen counts the terminator). A buffer
           that is too small (NULL and ERANGE on Windows, where this game has no errno to
           read) and NULL with a length are not answered. */
        const uint32_t buffer=MEM32(sp+4),limit=MEM32(sp+8);
        uint32_t path=PROCESS_CRT+0x600,n=0;
        while(n<260u && MEM8(path+n))n++;
        if(n==260u || n<3u || MEM8(path+1)!=':' || MEM8(path+2)!='\\')exit(91);
        if(!buffer) {
            if(limit)lock_stop_at(8,token);
            result=galloc(n+1);
        } else {
            if((int32_t)limit<=0 || n+1u>limit || !process_access(buffer,n+1u,3))lock_stop_at(8,token);
            result=buffer;
        }
        memcpy((void *)XBOX_PTR(result),(const void *)XBOX_PTR(path),n+1);
#ifdef SH2_CRT_TRIG_SAMPLES
#ifdef CPP_CIATAN2
    } else if(token==CPP_CIATAN2) {
        if(!cpp_atan2_apply(g_fp_stack,&g_fp_top,g_fp_control_word))lock_stop_at(8,token);
        result=0;
#endif
    } else if(token==CPP_CISIN || token==CPP_CICOS || token==CPP_CITAN) {
        if(!cpp_trig_apply(g_fp_stack,g_fp_top,g_fp_control_word,token==CPP_CITAN?2:token==CPP_CICOS) && !(token==CPP_CITAN&&cpp_projection_apply(g_fp_stack,g_fp_top,g_fp_control_word,0))
#if defined(SH2_WHOLE_GAME) && defined(SH2_CRT_TRIG_LIBM)
           && !(token==CPP_CITAN&&cpp_unary_apply(CPP_UNARY_TAN,g_fp_stack,g_fp_top&7,g_fp_control_word)) /* crt_unary_fixture.h */
#endif
          ){union{double d;uint64_t u;}refused={.d=g_fp_stack[g_fp_top&7]};fprintf(stderr,"trig refused %016llx\n",(unsigned long long)refused.u);lock_stop_at(8,token);}result=0;
#endif
#ifdef SH2_CRT_EXP_FINITE
    } else if(token==CPP_CIEXP) {
        if(!cpp_exp_apply(g_fp_stack,&g_fp_top,g_fp_control_word))lock_stop_at(8,token);
        result=0;
#endif
#if defined(SH2_CRT_POW_ONE) && defined(CPP_CIPOW)
    } else if(token==CPP_CIPOW) {
#ifdef SH2_CRT_POW_HEMISPHERE
        if(!cpp_pow_hemisphere_apply(g_fp_stack,&g_fp_top,g_fp_control_word)&&!cpp_pow_one_apply(g_fp_stack,&g_fp_top,g_fp_control_word)
#ifdef SH2_WHOLE_GAME
           &&!cpp_pow_host_apply(g_fp_stack,&g_fp_top,g_fp_control_word)
#endif
          ){
            fprintf(stderr,"_CIpow refused: ST(1) %.17g to the power ST(0) %.17g, control %04X, return %08X\n",
                    g_fp_stack[(g_fp_top+1)&7],g_fp_stack[g_fp_top&7],g_fp_control_word,ret);
            lock_stop_at(8,token);
        }
#else
        if(!cpp_pow_one_apply(g_fp_stack,&g_fp_top,g_fp_control_word))lock_stop_at(8,token);
#endif
        result=0; /* Return in ST(0), no integer return. */
#endif
    } else if(token==CPP_CISQRT) {
        /* SH2's _CI math convention: argument/result in ST(0), C bridge EAX=0.
           Original1.0 and explicitly captured projection inputs only;
           unsupported precision/domain profiles remain guarded. */
        double x=g_fp_stack[g_fp_top&7];
#ifdef SH2_D3DX_BUFFER
        /* IEEE-correct: measured equal to msvcr90 on 500,000 inputs; +0 and finite positive normals only. */
        union{double d;uint64_t u;}sqrt_input={.d=x};const uint64_t sqrt_exponent=(sqrt_input.u>>52)&0x7ffu;
        if(g_fp_control_word==0x27fu&&!(sqrt_input.u>>63)&&sqrt_exponent!=0x7ffu&&(sqrt_exponent||!sqrt_input.u))g_fp_stack[g_fp_top&7]=sqrt(x);
        else
#endif
        if(x==1.0)g_fp_stack[g_fp_top&7]=sqrt(x);
#ifdef SH2_CRT_TRIG_SAMPLES
        else if(!cpp_projection_apply(g_fp_stack,g_fp_top,g_fp_control_word,1))lock_stop_at(8,token);
#else
        else lock_stop_at(8,token);
#endif
        result=0;
    } else
#endif
#ifdef CPP_QPF
    if(token==CPP_QPF || token==CPP_QPC) { cpp_hot_qpc:;
        uint32_t dest=MEM32(sp+4);
        if(!process_access(dest,8,3))exit(91);
        uint64_t value=1000000000ull; /* SH2 nanosecond frequency contract. */
#ifdef SH2_GUEST_TIMING
        if(!timing_valid())lock_stop_at(8,token);
        value=MEM32(PROCESS_CRT+0x304);
        if(token==CPP_QPC) {
#if defined(SH2_WHOLE_GAME) && defined(SH2_SOUND_DLLS)
            sound_counter_tick();
#endif
            value=timing_value(ret-6,1);cpp_counter_reads++;
        }
#else
        if(token==CPP_QPC) {
            if(cpp_counter_reads)lock_stop_at(8,token);
            value=(uint64_t)MEM32(PROCESS_CRT+0x300)|((uint64_t)MEM32(PROCESS_CRT+0x304)<<32);
            cpp_counter_reads++;
        }
#endif
        MEM32(dest)=(uint32_t)value;MEM32(dest+4)=(uint32_t)(value>>32);result=1;
    } else
#endif
#ifdef CPP_VIRTUALALLOC
    if(token==CPP_VIRTUALALLOC) {
#define CPP_VIRTUALALLOC_REFUSE() do { \
        fprintf(stderr,"VirtualAlloc(%08X, %X, %X, %X) refused: %u reservations, %u commits\n",MEM32(sp+4),MEM32(sp+8), \
                MEM32(sp+12),MEM32(sp+16),cpp_virtual_count,process_commit_count); \
        lock_stop_at(8,token); } while(0)
        uint32_t requested=MEM32(sp+8);
        if(MEM32(sp+4) && MEM32(sp+12)==0x1000u && MEM32(sp+16)==4u) {
            /* MEM_COMMIT|PAGE_READWRITE inside an earlier reservation; contents persist on recommit. */
            const uint32_t va=MEM32(sp+4),base=va&~0xfffu;
            const uint64_t end=((uint64_t)va+requested+0xfffu)&~0xfffull;
            int inside=0;
            for(unsigned i=0;i<cpp_virtual_count;i++)
                if(base>=cpp_virtual_table[i][0] && end<=(uint64_t)cpp_virtual_table[i][0]+cpp_virtual_table[i][1])inside=1;
            if(!requested || !inside || process_commit_count==sizeof process_commits/sizeof *process_commits ||
               process_protect(base,(size_t)(end-base),PROT_READ|PROT_WRITE))CPP_VIRTUALALLOC_REFUSE();
            process_commits[process_commit_count].va=base;
            process_commits[process_commit_count++].size=(uint32_t)(end-base);
            result=base;
        } else {
        /* No address: a new reservation at the lowest free 64 KiB boundary of the window.
           MEM_RESERVE leaves it inaccessible; MEM_COMMIT (alone or with MEM_RESERVE) also
           commits all of it, zero-filled, as Windows does when the address is NULL. */
        const uint32_t kind=MEM32(sp+12);
        const int commit=kind==0x1000u || kind==0x3000u;
        if(MEM32(sp+4) || !requested || requested>0x08000000u || (kind!=0x2000u && !commit) ||
           MEM32(sp+16)!=4u || cpp_virtual_count==sizeof cpp_virtual_table/sizeof *cpp_virtual_table)CPP_VIRTUALALLOC_REFUSE();
        uint32_t size=(requested+0xfffu)&~0xfffu;
        result=0x08000000u;
        for(int moved=1;moved;) {
            moved=0;
            for(unsigned i=0;i<cpp_virtual_count;i++)
                if(result<(uint64_t)cpp_virtual_table[i][0]+cpp_virtual_table[i][1] &&
                   cpp_virtual_table[i][0]<(uint64_t)result+size) {
                    result=(cpp_virtual_table[i][0]+cpp_virtual_table[i][1]+0xffffu)&~0xffffu;moved=1;
                }
        }
        /* The window 0x08000000-0x10000000 lies between the start-up regions and the guest heap
           (process_config.h); a level load makes more than 8 MiB of reservations. */
        if((uint64_t)result+size>0x10000000u)CPP_VIRTUALALLOC_REFUSE();
        /* The existing guest arena reserves these pages with PROT_NONE.
           No physical pages are committed and access remains unauthorized. */
        for(size_t i=0;i<sizeof(process_regions)/sizeof(*process_regions);i++)
            if(process_regions[i].va<(uint64_t)result+size &&
               result<(uint64_t)process_regions[i].va+process_regions[i].size)exit(91);
        if(commit) {
            if(process_commit_count==sizeof process_commits/sizeof *process_commits || process_protect(result,size,PROT_READ|PROT_WRITE))CPP_VIRTUALALLOC_REFUSE();
            process_commits[process_commit_count].va=result;process_commits[process_commit_count++].size=size;
        }
        cpp_virtual_table[cpp_virtual_count][0]=result;cpp_virtual_table[cpp_virtual_count][1]=size;
        cpp_virtual_count++;
        if(!cpp_virtual_reservation)cpp_virtual_reservation=result;
        }
#undef CPP_VIRTUALALLOC_REFUSE
    } else
#endif
#ifdef CPP_LOADLIBRARYA
    if(token==CPP_LOADLIBRARYA) {
        if(strcasecmp(cpp_checked_string(MEM32(sp+4),260),"OpenAL32.dll") ||
           cpp_openal_module_refs==UINT32_MAX)lock_stop_at(8,token);
        cpp_openal_module_refs++;
        result=CPP_OPENAL_MODULE;
    } else
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_FREELIBRARY)
    if(token==CPP_IMPORT_FREELIBRARY) {
        /* The Windows module is a guest handle. The OpenAL bridge is linked into the
         * port and can still be in use by AudioDrv, which has its own static import. */
        if(MEM32(sp+4)!=CPP_OPENAL_MODULE || !cpp_openal_module_refs)lock_stop_at(8,token);
        cpp_openal_module_refs--;
        result=1;
    } else
#endif
#endif
#ifdef CPP_VIRTUALFREE
    if(token==CPP_VIRTUALFREE) {
        if (MEM32(sp+12)==0x8000u && !MEM32(sp+4) && !MEM32(sp+8)) {
            /* A release with no reservation fails on Windows (ERROR_INVALID_ADDRESS).
               The original resource destructor at 0x40B484 ignores this failure. */
            MEM32(g_fs_base+0x34)=487u;
            result=0;
        } else if(MEM32(sp+12)==0x8000u) {
            /* MEM_RELEASE: the base of one reservation and size 0. Its committed pages are
               zeroed and made inaccessible; the range can be reserved again. */
            const uint32_t base=MEM32(sp+4);unsigned slot=0,count=0;
            while(slot<cpp_virtual_count && cpp_virtual_table[slot][0]!=base)slot++;
            if(MEM32(sp+8) || slot==cpp_virtual_count)lock_stop_at(8,token);
            const uint64_t end=(uint64_t)base+cpp_virtual_table[slot][1];
            for(unsigned i=0;i<process_commit_count;i++) {
                const uint32_t b=process_commits[i].va,s=process_commits[i].size;
                if(b>=base && (uint64_t)b+s<=end) {
                    memset(process_arena+b,0,s);
                    if(process_protect(b,s,PROT_NONE))exit(91);
                } else process_commits[count++]=process_commits[i];
            }
            process_commit_count=count;
            for(unsigned i=slot+1;i<cpp_virtual_count;i++) {
                cpp_virtual_table[i-1][0]=cpp_virtual_table[i][0];cpp_virtual_table[i-1][1]=cpp_virtual_table[i][1];
            }
            cpp_virtual_count--;
            result=1;
        } else {
        /* MEM_DECOMMIT of fully committed pages in one reservation; pages read zero when recommitted. */
        const uint32_t base=MEM32(sp+4),bytes=MEM32(sp+8);
        const uint64_t end=(uint64_t)base+bytes;
        int inside=0;
        for(unsigned i=0;i<cpp_virtual_count;i++)
            if(base>=cpp_virtual_table[i][0] && end<=(uint64_t)cpp_virtual_table[i][0]+cpp_virtual_table[i][1])inside=1;
        if(MEM32(sp+12)!=0x4000u || !bytes || ((base|bytes)&0xfffu) || !inside)lock_stop_at(8,token);
        for(uint64_t page=base;page<end;page+=4096) {
            int found=0;
            for(unsigned i=0;i<process_commit_count;i++)
                if(page>=process_commits[i].va && page+4096<=(uint64_t)process_commits[i].va+process_commits[i].size)found=1;
            if(!found)lock_stop_at(8,token);
        }
        /* Each row stays, or splits into at most two around the range; the result must fit the
           table. (Was a 129-row stack array written before a 64-row check.) */
        enum{KEPT=sizeof process_commits/sizeof *process_commits};
        static uint32_t kept[KEPT][2];unsigned count=0;
        for(unsigned i=0;i<process_commit_count;i++) {
            const uint32_t b=process_commits[i].va;const uint64_t e=(uint64_t)b+process_commits[i].size;
            if(count+2u>KEPT)lock_stop_at(8,token);
            if(e<=base || end<=b) {kept[count][0]=b;kept[count++][1]=process_commits[i].size;continue;}
            if(b<base) {kept[count][0]=b;kept[count++][1]=base-b;}
            if(end<e) {kept[count][0]=(uint32_t)end;kept[count++][1]=(uint32_t)(e-end);}
        }
        memset(process_arena+base,0,bytes);
        if(process_protect(base,bytes,PROT_NONE))exit(91);
        for(unsigned i=0;i<count;i++) {process_commits[i].va=kept[i][0];process_commits[i].size=kept[i][1];}
        process_commit_count=count;
        result=1;
        }
    } else
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_EXIT)
    if(token==CPP_IMPORT_EXIT) cpp_crt_exit(MEM32(sp+4));
    else
#endif
    if(token==CPP_DECODE) {
        if(ret!=0x6ed1f0u)exit(91);
        result=MEM32(sp+4)^MEM32(PROCESS_CRT+16);
    } else if(token==CPP_ONEXIT) {
        uint32_t fn=MEM32(sp+4),count=MEM32(PROCESS_CRT+0x100);
        if(ret!=0x6ed202u || !process_access(fn,1,4) || count>=CPP_EXIT_CAPACITY)exit(91);
        MEM32(PROCESS_CRT+0x104+4*count)=fn;MEM32(PROCESS_CRT+0x100)=count+1;
        result=fn; /* SH2's exit-registration stack semantics; never invoke at startup. */
#ifdef PROCESS_HEAP
    } else if(token==CPP_ALIGNED_MALLOC) {
        uint32_t size=MEM32(sp+4),align=MEM32(sp+8);
        /* Size 0 is allowed: VC90's _aligned_malloc checks only the alignment, and its underlying
         * malloc(size + alignment - 1 + 4) returns a unique block; the game asks for one at
         * 0x457102 while loading a saved game. */
        if(size>0x100000u || align<4 || align>4096 || (align&(align-1))){
            fprintf(stderr,"_aligned_malloc(%u, %u) from %08X is outside the measured bounds\n",size,align,ret);exit(91);}
        result=c_aligned_malloc();
    } else if(token==CPP_ALIGNED_FREE) {
        result=c_aligned_free();
#ifdef CPP_AUDIODRV_RENDER
    } else if(token==CPP_AUDIODRV_RENDER) {
        /* AudioDrv.dll RetrieveISACTRenderInterface(context, version). */
        if(!process_access(sp+4,8,1)||MEM32(sp+4)!=0x0f050200u||MEM32(sp+8)!=0x100u)lock_stop_at(8,token);
#ifdef SH2_SOUND_DLLS
        result=sound_export_call(0,sp,2); /* the translated DLL (sound_dll_fixture.h) */
#else
        result=0; /* no interface, which the game branches on */
#endif
#endif
#if defined(SH2_SOUND_DLLS) && defined(CPP_IMPORT_ISACTWIN_DLL__2)
    } else if(token==CPP_IMPORT_ISACTWIN_DLL__2) {
        /* isactwin.dll RetrieveISACTInterface(render interface): the translated DLL. */
        result=sound_export_call(1,sp,1);
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_USERDATA_SERVICES) && defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_DELETEFILEA)
    } else if(token==CPP_IMPORT_DELETEFILEA) {
        lock_stop_note=cpp_checked_string(MEM32(sp+4),260);
        result=cpp_userdata_delete(MEM32(sp+4)); /* userdata_fixture.h */
        lock_stop_note=NULL;
#endif
#if defined(SH2_SOUND_DLLS) && defined(CPP_IMPORT__1)
    } else if(token==CPP_IMPORT__1) {
        /* DSOUND.dll #1, DirectSoundCreate(guid, &object, outer), which the game asks for without
           -nosound (0x68A698, for its Bink movies' sound): no DirectSound yet (DSERR_NODRIVER, the
           object cleared); the game goes on without it (0x68A69F). */
        if(!process_access(sp+4,12,1)||MEM32(sp+4)||MEM32(sp+12)||!process_access(MEM32(sp+8),4,3))lock_stop_at(8,token);
        MEM32(MEM32(sp+8))=0;
        result=0x88780078u;
#endif
#ifdef CPP_STRNCMP
    } else if(token==CPP_STRNCMP) {
        /* Measured msvcr90: unsigned byte difference at the first mismatch, stopping at NUL. */
        const uint32_t first=MEM32(sp+4),second=MEM32(sp+8),count=MEM32(sp+12);
        if(count>1048576u)lock_stop_at(8,token);
        result=0;
        for(uint32_t offset=0;offset<count;offset++) {
            if((uint64_t)first+offset>UINT32_MAX||(uint64_t)second+offset>UINT32_MAX||
               !process_access(first+offset,1,1)||!process_access(second+offset,1,1))lock_stop_at(8,token);
            const uint8_t left=MEM8(first+offset),right=MEM8(second+offset);
            if(left!=right){result=(uint32_t)left-(uint32_t)right;break;}
            if(!left)break;
        }
#endif
#if defined(CPP_GETTICKCOUNT) && defined(SH2_GUEST_TIMING)
    } else if(token==CPP_GETTICKCOUNT) {
        /* The shared clock at the latest consumed sample; reading it consumes none. */
        if(!timing_valid())lock_stop_at(8,token);
        const uint32_t base=PROCESS_CRT+0x300;int ok=1;
        const uint64_t t=timing_sample(timing_index?timing_index-1u:0u,&ok);
        if(!ok)lock_stop_at(8,token);
        const uint64_t epoch=MEM32(base+16)|((uint64_t)MEM32(base+20)<<32);
        result=(uint32_t)((uint64_t)((__uint128_t)epoch*1000u/MEM32(base+4))+t/1000000u);
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_TIMEGETTIME) && defined(SH2_GUEST_TIMING)
    } else if(token==CPP_IMPORT_TIMEGETTIME) {
        /* WINMM timeGetTime: milliseconds since start-up, as GetTickCount above (the shared clock
           at the latest consumed sample; reading it consumes none). The game reads it after
           loading a saved game. */
        if(!timing_valid())lock_stop_at(8,token);
        const uint32_t base=PROCESS_CRT+0x300;int ok=1;
        const uint64_t t=timing_sample(timing_index?timing_index-1u:0u,&ok);
        if(!ok)lock_stop_at(8,token);
        const uint64_t epoch=MEM32(base+16)|((uint64_t)MEM32(base+20)<<32);
        result=(uint32_t)((uint64_t)((__uint128_t)epoch*1000u/MEM32(base+4))+t/1000000u);
#endif
    } else if(cpp_ctype_index(token)>=0) {
        /* Measured msvcr90 results; inputs outside -1..255 are undefined and stop. */
        const uint32_t value=MEM32(sp+4);
        if(value>255u && value!=0xffffffffu)lock_stop_at(8,token);
        result=cpp_ctype_table[cpp_ctype_index(token)][value==0xffffffffu?0u:value+1u];
#ifdef CPP_STRLWR
    } else if(token==CPP_STRLWR) {
        /* Default "C" locale only; nothing is written unless the whole string is proven. */
        const uint32_t text=MEM32(sp+4);uint32_t length=0;int done=0;
        for(uint32_t i=0;i<65536u&&!done;i++) {
            if((uint64_t)text+i>UINT32_MAX || !process_access(text+i,1,3) ||
               (text+i>=PROCESS_IMAGE_BASE && text+i<(uint64_t)PROCESS_IMAGE_BASE+PROCESS_IMAGE_SIZE))lock_stop_at(8,token);
            const uint8_t value=MEM8(text+i);
            if(value>=0x80u)lock_stop_at(8,token);
            if(!value){done=1;length=i;}
        }
        if(!done)lock_stop_at(8,token);
        for(uint32_t i=0;i<length;i++) {
            const uint8_t value=MEM8(text+i);
            if(value>=65u&&value<=90u)MEM8(text+i)=(uint8_t)(value+32u);
        }
        result=text;
#endif
#ifdef CPP_STRRCHR
    } else if(token==CPP_STRRCHR) {
        const uint32_t text=MEM32(sp+4);const uint8_t needle=(uint8_t)MEM32(sp+8);int done=0;
        result=0;
        for(uint32_t i=0;i<65536u&&!done;i++) {
            if((uint64_t)text+i>UINT32_MAX || !process_access(text+i,1,1))lock_stop_at(8,token);
            const uint8_t value=MEM8(text+i);
            if(value==needle)result=text+i;
            if(!value)done=1;
        }
        if(!done)lock_stop_at(8,token);
#endif
#ifdef CPP_IOB_FUNC
    } else if(token==CPP_IOB_FUNC) {
        /* Opaque zeroed FILE[20]; any stdio operation on it remains a guarded stop. */
        static uint32_t iob;if(!iob)iob=galloc(640);result=iob;
#endif
#ifdef CPP_SETJMP3
    } else if(token==CPP_SETJMP3) { cpp_hot_setjmp3:;
        /* VC90 fills the guest buffer on the first return. The wrapped call owns the native context. */
        const uint32_t buffer=MEM32(sp+4);
        if(MEM32(sp+8) || !process_access(buffer,40,3) || g_fs_base!=PROCESS_TIB)lock_stop_at(8,token);
        const uint32_t registration=MEM32(g_fs_base);
        const uint32_t try_level=registration==0xffffffffu?0xffffffffu:MEM32(registration+12);
        const uint32_t words[10]={g_ebp,g_ebx,g_edi,g_esi,sp,ret,registration,try_level,0x56433230u,0};
        memcpy((void *)XBOX_PTR(buffer),words,sizeof words);result=0;
#ifdef SH2_WHOLE_GAME
        nonlocal_filled(buffer,words); /* nonlocal_jump.h: the context armed for this buffer */
#endif
#endif
#ifdef CPP_REALLOC
    } else if(token==CPP_REALLOC) {
        /* Deterministic always-move realloc over the SH2 heap. */
        uint32_t pointer=MEM32(sp+4),size=MEM32(sp+8);
        if(size>0x100000u || (!pointer&&!size))lock_stop_at(8,token);
        if(!size){gfree(pointer);result=0;}
        else {
            result=galloc(size);
            if(pointer){uint32_t old=gsize(pointer);memcpy((void *)XBOX_PTR(result),(const void *)XBOX_PTR(pointer),old<size?old:size);gfree(pointer);}
        }
#endif
#ifdef CPP_FREE
    } else if(token==CPP_FREE) {
        gfree(MEM32(sp+4));result=0;
#endif
#endif
#ifdef CPP_STRNCPY
    } else if(token==CPP_STRNCPY) {
        uint32_t dest=MEM32(sp+4),src=MEM32(sp+8),size=MEM32(sp+12);
        if(size>0x100000u || (size && !process_access(dest,size,3)))exit(91);
        for(uint32_t i=0;i<size;i++) {
            if((uint64_t)src+i>UINT32_MAX || !process_access(src+i,1,1))exit(91);
            if(!MEM8(src+i))break;
        }
        if(size)strncpy((char *)XBOX_PTR(dest),(const char *)XBOX_PTR(src),size);
        result=dest;
#endif
#ifdef CPP_MEMSET
    } else if(token==CPP_MEMSET) { cpp_hot_memset:;
        uint32_t dest=MEM32(sp+4),fill=MEM32(sp+8),size=MEM32(sp+12);
        if(size>0x100000u || (size && !process_access(dest,size,3)))exit(91);
        if(size)memset((void *)XBOX_PTR(dest),(int)fill,size);
        result=dest;
#endif
    } else {
        if(ret!=0x6ed46bu || MEM32(sp+4)!=0x795de4u || MEM32(sp+8)!=0x795decu ||
           MEM32(sp+12)!=0x795de8u || MEM32(sp+16)!=0 || MEM32(sp+20)!=0x795df8u ||
           MEM32(0x795df8u)!=0)exit(91);
        /* SH2's minimal launch profile, with every guest vector terminator
           explicit. Empty environment, one executable-name argument, no globbing. */
        MEM32(PROCESS_CRT+0x200)=PROCESS_CRT+0x220;
        MEM32(PROCESS_CRT+0x204)=0;MEM32(PROCESS_CRT+0x210)=0;
        memcpy((void *)XBOX_PTR(PROCESS_CRT+0x220),"Psychonauts.exe",16);
        MEM32(MEM32(sp+4))=1;
        MEM32(MEM32(sp+8))=PROCESS_CRT+0x200;
        MEM32(MEM32(sp+12))=PROCESS_CRT+0x210;
    }
    uint32_t returned_sp=sp+4;
    /* How far the import pops the guest stack depends on the token alone (constants and pure
       token tests below), so it is worked out once per token: about 70 comparisons on every
       import call before. */
    static struct {uint32_t token,pop;uint8_t kept;} cpp_pops[1024];
    const unsigned pop_key=(token^token>>10)&1023u;
    if(cpp_pops[pop_key].kept && cpp_pops[pop_key].token==token)returned_sp=sp+cpp_pops[pop_key].pop;
    else {
#if defined(SH2_SOUND_DLLS) && defined(CPP_IMPORT__1)
    if(token==CPP_IMPORT__1)returned_sp=sp+16; /* DirectSoundCreate: three arguments */
#endif
#if defined(SH2_WHOLE_GAME) && defined(SH2_USERDATA_SERVICES) && defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_DELETEFILEA)
    if(token==CPP_IMPORT_DELETEFILEA)returned_sp=sp+8;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GLOBALMEMORYSTATUS)
    if(token==CPP_IMPORT_GLOBALMEMORYSTATUS)returned_sp=sp+8;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONMULTIPLY)
    if(token==CPP_IMPORT_D3DXQUATERNIONMULTIPLY)returned_sp=sp+16;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX)
    if(token==CPP_IMPORT_D3DXQUATERNIONROTATIONMATRIX)returned_sp=sp+12;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXREFLECT)
    if (token == CPP_IMPORT_D3DXMATRIXREFLECT) returned_sp = sp + 12u;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXLOOKATRH)
    if(token==CPP_IMPORT_D3DXMATRIXLOOKATRH)returned_sp=sp+20;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_D3DXMATRIXORTHORH)
    if(token==CPP_IMPORT_D3DXMATRIXORTHORH)returned_sp=sp+24;
#endif
#if defined(SH2_D3DX_CAMERA_PROJECTION) && defined(CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH)
    if(token==CPP_IMPORT_D3DXMATRIXPERSPECTIVEFOVRH)returned_sp=sp+24;
#endif
#if defined(SH2_D3DX_TRANSLATION_INVERSE) && defined(CPP_IMPORT_D3DXMATRIXINVERSE)
    if(token==CPP_IMPORT_D3DXMATRIXINVERSE)returned_sp=sp+16;
#endif
#if defined(SH2_D3DX_VECTOR_TRANSFORM) && defined(CPP_IMPORT_D3DXVEC4TRANSFORM)
    if(token==CPP_IMPORT_D3DXVEC4TRANSFORM)returned_sp=sp+16;
#endif
#if defined(SH2_D3DX_IDENTITY_ROTATION) && defined(CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION)
    if(token==CPP_IMPORT_D3DXMATRIXROTATIONQUATERNION)returned_sp=sp+12;
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXCREATEBUFFER)
    if(token==CPP_IMPORT_D3DXCREATEBUFFER)returned_sp=sp+12;
#endif
#if defined(SH2_D3DX_BUFFER) && defined(CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE)
    if(token==CPP_IMPORT_D3DXGETSHADERCONSTANTTABLE)returned_sp=sp+12;
#endif
#if defined(SH2_D3DX_BOX) && defined(CPP_IMPORT_D3DXFILTERTEXTURE)
    if(token==CPP_IMPORT_D3DXFILTERTEXTURE)returned_sp=sp+20;
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_LEAVECRITICALSECTION)
    if(token==CPP_IMPORT_LEAVECRITICALSECTION)returned_sp=sp+8;
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_ENTERCRITICALSECTION)
    if(token==CPP_IMPORT_ENTERCRITICALSECTION)returned_sp=sp+8;
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_INITIALIZECRITICALSECTION)
    if(token==CPP_IMPORT_INITIALIZECRITICALSECTION)returned_sp=sp+8;
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DELETECRITICALSECTION)
    if(token==CPP_IMPORT_DELETECRITICALSECTION)returned_sp=sp+8;
#endif
#if defined(SH2_D3D9_SERVICES) && defined(CPP_IMPORT_DIRECT3DCREATE9)
    if(token==CPP_IMPORT_DIRECT3DCREATE9)returned_sp=sp+8;
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_WIDECHARTOMULTIBYTE)
    if(token==CPP_IMPORT_WIDECHARTOMULTIBYTE)returned_sp=sp+36;
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_SYSSTRINGLEN)
    if(token==CPP_IMPORT_SYSSTRINGLEN)returned_sp=sp+8;
#endif

#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT__2)
    if(token==CPP_IMPORT__2)returned_sp=sp+12;
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(PSYCH_D3D9_NATIVE) && defined(CPP_IMPORT_XINPUT1_3_DLL__3)
    if(token==CPP_IMPORT_XINPUT1_3_DLL__3)returned_sp=sp+12;
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COCREATEINSTANCE)
    if(token==CPP_IMPORT_COCREATEINSTANCE)returned_sp=sp+24;
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTCLEAR)
    if(token==CPP_IMPORT_VARIANTCLEAR)returned_sp=sp+8;
#endif
#if defined(SH2_DXDIAG_PROFILE) && defined(CPP_IMPORT_VARIANTINIT)
    if(token==CPP_IMPORT_VARIANTINIT)returned_sp=sp+8;
#endif
#if defined(SH2_COM_SERVICES) && defined(CPP_IMPORT_COINITIALIZE)
    if(token==CPP_IMPORT_COINITIALIZE)returned_sp=sp+8;
#endif
#if defined(SH2_DINPUT_SERVICES) && defined(CPP_IMPORT_DIRECTINPUT8CREATE)
    if(token==CPP_IMPORT_DIRECTINPUT8CREATE)returned_sp=sp+24;
#endif
#if defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_GETKEYBOARDLAYOUT)
    if(token==CPP_IMPORT_GETKEYBOARDLAYOUT)returned_sp=sp+8;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_KEYBOARD_LAYOUT) && defined(CPP_IMPORT_MAPVIRTUALKEYEXA)
    if(token==CPP_IMPORT_MAPVIRTUALKEYEXA)returned_sp=sp+16;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_OUTPUTDEBUGSTRINGA)
    if(token==CPP_IMPORT_OUTPUTDEBUGSTRINGA)returned_sp=sp+8;
#endif
#ifdef CPP_BINK
    if(bink_token(token))returned_sp=sp+4u+4u*bink_arguments(token);
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_SENDINPUT)
    if(token==CPP_IMPORT_SENDINPUT)returned_sp=sp+16;
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSALLOC)
    if(token==CPP_IMPORT_TLSALLOC)returned_sp=sp+4;
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSFREE)
    if(token==CPP_IMPORT_TLSFREE)returned_sp=sp+8;
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSGETVALUE)
    if(token==CPP_IMPORT_TLSGETVALUE)returned_sp=sp+8;
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_TLSSETVALUE)
    if(token==CPP_IMPORT_TLSSETVALUE)returned_sp=sp+12;
#endif
#if defined(SH2_TLS_SERVICES) && defined(CPP_IMPORT_SETLASTERROR)
    if(token==CPP_IMPORT_SETLASTERROR)returned_sp=sp+8;
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDFIRSTFILEA)
    if(token==CPP_IMPORT_FINDFIRSTFILEA)returned_sp=sp+12;
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDNEXTFILEA)
    if(token==CPP_IMPORT_FINDNEXTFILEA)returned_sp=sp+12;
#endif
#if defined(SH2_DIRECTORY_SERVICES) && defined(CPP_IMPORT_FINDCLOSE)
    if(token==CPP_IMPORT_FINDCLOSE)returned_sp=sp+8;
#endif

#if defined(SH2_ENGINE_SERVICES) && defined(CPP_IMPORT_GETFILEATTRIBUTESA)
    if(token==CPP_IMPORT_GETFILEATTRIBUTESA)returned_sp=sp+8;
#endif
#ifdef CPP_REGISTERCLASS
    if(token==CPP_REGISTERCLASS)returned_sp=sp+8;
#endif
#ifdef CPP_LOADIMAGE
    if(token==CPP_LOADIMAGE)returned_sp=sp+28;
#endif
#ifdef CPP_LOADSTRING
    if(token==CPP_LOADSTRING)returned_sp=sp+20;
#endif
#ifdef CPP_CREATEMUTEX
    if(token==CPP_CREATEMUTEX)returned_sp=sp+16;
#endif
#ifdef CPP_VIRTUALALLOC
    if(token==CPP_VIRTUALALLOC)returned_sp=sp+20;
#endif
#ifdef CPP_LOADLIBRARYA
    if(token==CPP_LOADLIBRARYA)returned_sp=sp+8;
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_FREELIBRARY)
    if(token==CPP_IMPORT_FREELIBRARY)returned_sp=sp+8;
#endif
#endif
#ifdef CPP_VIRTUALFREE
    if(token==CPP_VIRTUALFREE)returned_sp=sp+16;
#endif
#ifdef CPP_QPF
    if(token==CPP_QPF || token==CPP_QPC)returned_sp=sp+8;
#ifdef SH2_GUEST_TIMING
    if(token==CPP_IMPORT_GETMODULEHANDLEA)returned_sp=sp+8;
    if(token==CPP_IMPORT_GETPROCADDRESS)returned_sp=sp+12;
    if(token==CPP_IMPORT_GETDISKFREESPACEA)returned_sp=sp+24;
#endif
#endif
#ifdef SH2_WINDOW_CREATION
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_WRITEFILE)
    if(token==CPP_IMPORT_WRITEFILE)returned_sp=sp+24;
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_FLUSHFILEBUFFERS)
    if(token==CPP_IMPORT_FLUSHFILEBUFFERS)returned_sp=sp+8;
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_SETENDOFFILE)
    if(token==CPP_IMPORT_SETENDOFFILE)returned_sp=sp+8;
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_GETFILESIZE)
    if(token==CPP_IMPORT_GETFILESIZE)returned_sp=sp+12;
#endif
#if defined(SH2_USERDATA_SERVICES) && defined(CPP_IMPORT_CLOSEHANDLE)
    if(token==CPP_IMPORT_CLOSEHANDLE)returned_sp=sp+8;
#endif
#ifdef SH2_WHOLE_GAME
#ifdef CPP_IMPORT_CREATETHREAD
    if(token==CPP_IMPORT_CREATETHREAD)returned_sp=sp+28;
#endif
#ifdef CPP_IMPORT_GETEXITCODETHREAD
    if(token==CPP_IMPORT_GETEXITCODETHREAD)returned_sp=sp+12;
#endif
#ifdef CPP_IMPORT_SLEEP
    if(token==CPP_IMPORT_SLEEP)returned_sp=sp+8;
#endif
#endif
#ifdef CPP_IMPORT_GETFILETIME
    if(token==CPP_IMPORT_GETFILETIME)returned_sp=sp+20;
#endif
#ifdef CPP_IMPORT_SETFILEPOINTER
    if(token==CPP_IMPORT_SETFILEPOINTER)returned_sp=sp+20;
#endif
#ifdef CPP_IMPORT_READFILE
    if(token==CPP_IMPORT_READFILE)returned_sp=sp+24;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_CREATEEVENTA)
    if(token==CPP_IMPORT_CREATEEVENTA)returned_sp=sp+20;
#endif
#if defined(SH2_WHOLE_GAME) && defined(CPP_IMPORT_GETOVERLAPPEDRESULT)
    if(token==CPP_IMPORT_GETOVERLAPPEDRESULT)returned_sp=sp+20;
#endif
#ifdef CPP_IMPORT_CREATEFILEA
    if(token==CPP_IMPORT_CREATEFILEA)returned_sp=sp+32;
#endif
#ifdef CPP_IMPORT_GETVERSIONEXA
    if(token==CPP_IMPORT_GETVERSIONEXA)returned_sp=sp+8;
#endif
#ifdef CPP_WINDOW_MESSAGES
    if(cpp_message_token(token))returned_sp=sp+4u+4u*cpp_message_arguments(token);
#endif
#ifdef CPP_IMPORT_CREATEWINDOWEXA
    if(token==CPP_IMPORT_CREATEWINDOWEXA)returned_sp=sp+52;
#endif
#ifdef CPP_IMPORT_DEFWINDOWPROCA
    if(token==CPP_IMPORT_DEFWINDOWPROCA)returned_sp=sp+20;
#endif
#endif
    cpp_pops[pop_key].token=token;cpp_pops[pop_key].pop=returned_sp-sp;cpp_pops[pop_key].kept=1;
    }
    row[6]=folded?row[6]*33u+result:result;row[7]=returned_sp;
    g_eax=result;g_esp=returned_sp;
}
/* Where a stutter's time went (hardware 2026-11-29: freezes of about 1.1 s with no shader work):
 * every import call is timed with the monotonic clock, and the graphics host reports a slow
 * frame's import total and its slowest call, with the file a handle names
 * (psynx_host_calls_take, d3d9_host.c). Nothing here reaches guest memory or the replay. */
#include <time.h>
/* Times in clock ticks (integers: two reads and an add per call; milliseconds only when a line is
 * printed). The double arithmetic per call was about 1.5% of the game thread (desktop, 2026-12-04). */
static struct {uint64_t total_ticks,slowest_ticks;uint32_t calls,slowest_token,slowest_arg,depth;char slowest_name[96];} cpp_frame_calls;
/* Two reads per import call, so the cheapest clock: the console's 19.2 MHz system counter (a
 * register), the desktop's coarse clock in nanoseconds (a few milliseconds; slow calls are tens of them). */
static uint64_t cpp_now_ticks(void){
#ifdef __SWITCH__
    uint64_t ticks;__asm__ volatile("mrs %0, cntpct_el0":"=r"(ticks));return ticks;
#elif defined(CLOCK_MONOTONIC_COARSE)
    struct timespec t;clock_gettime(CLOCK_MONOTONIC_COARSE,&t);return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec;
#else
    struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return (uint64_t)t.tv_sec*1000000000u+(uint64_t)t.tv_nsec;
#endif
}
static double cpp_ticks_ms(uint64_t ticks){
#ifdef __SWITCH__
    return (double)ticks/19200.0;
#else
    return (double)ticks/1e6;
#endif
}
static void cpp_service(void) {
    const uint32_t token=process_crt_target,arg=process_access(g_esp+4,4,1)?MEM32(g_esp+4):0u;
    const uint64_t began=cpp_now_ticks();
    cpp_frame_calls.depth++;
    cpp_service_body();
    cpp_frame_calls.depth--;
    const uint64_t ticks=cpp_now_ticks()-began;
    if(!cpp_frame_calls.depth){cpp_frame_calls.total_ticks+=ticks;cpp_frame_calls.calls++;}
    if(ticks<=cpp_frame_calls.slowest_ticks)return;
    cpp_frame_calls.slowest_ticks=ticks;cpp_frame_calls.slowest_token=token;cpp_frame_calls.slowest_arg=arg;
    cpp_frame_calls.slowest_name[0]=0;
    /* A file handle names its file; a string argument (CreateFileA, GetFileAttributesA) is the name. */
#ifdef SH2_WINDOW_CREATION
    const unsigned slot=(arg-0x0f080100u)/16u;
    if(arg>=0x0f080100u&&(arg-0x0f080100u)%16u==0&&slot<CPP_FILE_SLOTS&&cpp_files[slot].file)
        snprintf(cpp_frame_calls.slowest_name,sizeof cpp_frame_calls.slowest_name,"%s",cpp_files[slot].host);
    else
#endif
    if(arg&&process_access(arg,1,1)){
        unsigned n=0,ended=0,path=0;
        while(n+1<sizeof cpp_frame_calls.slowest_name&&process_access(arg+n,1,1)){
            const uint8_t c=MEM8(arg+n);
            if(!c){ended=1;break;}
            if(c<0x20||c>0x7e){n=0;break;} /* not a name */
            if(c=='\\'||c=='/'||c=='.')path=1;
            cpp_frame_calls.slowest_name[n++]=(char)c;
        }
        /* A name ends inside the buffer and looks like a path (hardware 2026-12-04 printed the
           bytes of a QueryPerformanceCounter result as "0ap{R"). */
        if(!ended||!path||n<3)n=0;
        cpp_frame_calls.slowest_name[n]=0;
    }
}
/* The import calls since the last take, as text for the stutter line; then starts over. */
void psynx_host_calls_take(char *out,size_t size){
    snprintf(out,size,"imports %u calls %.0f ms, slowest %08X(%08X)%s%s %.0f ms",cpp_frame_calls.calls,cpp_ticks_ms(cpp_frame_calls.total_ticks),
             cpp_frame_calls.slowest_token,cpp_frame_calls.slowest_arg,cpp_frame_calls.slowest_name[0]?" ":"",
             cpp_frame_calls.slowest_name,cpp_ticks_ms(cpp_frame_calls.slowest_ticks));
    const uint32_t depth=cpp_frame_calls.depth;
    memset(&cpp_frame_calls,0,sizeof cpp_frame_calls);
    cpp_frame_calls.depth=depth;
}
static void cpp_save(uint32_t *out) {
    /* Committed reservations sit outside the compared arena image; hash them instead. */
    for(unsigned i=0;i<process_commit_count;i++) {
        if(CPP_SERVICE_FULL())exit(91);
        uint32_t hash=2166136261u;
        for(uint32_t j=0;j<process_commits[i].size;j++)hash=(hash^MEM8(process_commits[i].va+j))*16777619u;
        uint32_t *row=CPP_SERVICE_ROW();
        row[0]=0xfffffff0u;row[1]=process_commits[i].va;row[2]=process_commits[i].size;row[3]=hash;
    }
#ifdef SH2_WINDOW_CREATION
    memcpy(out+2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+4+CPP_ICON_WIRE_WORDS+80,
           cpp_window_wire,sizeof cpp_window_wire);
    cpp_file_save(out+2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+4+CPP_ICON_WIRE_WORDS+80+CPP_WINDOW_WIRE_WORDS);
#endif
    memcpy(out,cpp_counts,sizeof cpp_counts);
    memcpy(out+2*CPP_FUNCTION_CAPACITY,cpp_services,sizeof cpp_services);
    out[2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY]=lock_block_count;
    out[2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+1]=cpp_block_hash;
    out[2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+3]=(uint32_t)g_fp_top&7u;
#ifdef CPP_LOADIMAGE
    memcpy(out+2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+4,cpp_icon_wire,sizeof cpp_icon_wire);
#endif
#ifdef CPP_REGISTERCLASS
    memcpy(out+2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+4+CPP_ICON_WIRE_WORDS,cpp_class_wire,sizeof cpp_class_wire);
#endif
#ifdef PROCESS_HEAP
    out[2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+2]=rt_heap_used();
#else
    out[2*CPP_FUNCTION_CAPACITY+8*CPP_SERVICE_CAPACITY+2]=0;
#endif
}
