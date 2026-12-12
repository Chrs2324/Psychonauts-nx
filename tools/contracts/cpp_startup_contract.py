"""Bounded automatic C++ startup adapter for the existing differential pipeline."""
import copy
from collections import Counter
import os
import struct
from types import MethodType
from tools.contracts import c_initialization_contract as C;from tools.contracts import first_initializer_contract as F
from tools.contracts import initializer_spec as J;from tools.contracts import startup_spec as K;from tools.contracts import guest_process as P;from tools.contracts import initterm_oracle as O
from tools.contracts import crt_lock_contract as L;from tools.pipeline import function_manifest as M
from tools.contracts.dinput_contract import CALLS as DINPUT_CALLS
from tools.contracts import crt_ctype_contract as CTYPE


def commit_spans(commits):
    """Disjoint runs of committed bytes; a guest buffer may cross adjacent commits."""
    spans=[]
    for b,n in sorted(commits):
        if spans and b<=spans[-1][0]+spans[-1][1]:spans[-1]=(spans[-1][0],max(spans[-1][1],b+n-spans[-1][0]))
        else:spans.append((b,n))
    return spans


def commit_regions(regions,commits):
    regions[:]=[r for r in regions if r.get("name")!="virtual-commit"]+[{"address":b,"size":n,"permissions":3,"name":"virtual-commit","dynamic":True} for b,n in commit_spans(commits)]


def decommit_ranges(commits,reservations,base,size,kind):
    """Commit list after MEM_DECOMMIT, or None when the request is outside the proven contract."""
    end=base+size
    if kind!=0x4000 or not size or (base|size)&0xfff or not any(r<=base and end<=r+n for r,n in reservations):return None
    if any(not any(b<=page and page+0x1000<=b+n for b,n in commits) for page in range(base,end,0x1000)):return None
    kept=[]
    for b,n in commits:
        if b+n<=base or end<=b:kept.append((b,n));continue
        if b<base:kept.append((b,base-b))
        if end<b+n:kept.append((end,b+n-end))
    return kept if len(kept)<=64 else None

PROJECT_SERVICES = {
"sh2_guest_call.inc": r"""/* Calls guest function `va` with `nargs` stack arguments (the last pushed first) and a return
 * address guest code may read but never jumps to; the caller pops the arguments unless stdcall. */
static uint32_t guest_call(uint32_t va, int nargs, const uint32_t *args, int stdcall) {
    const recomp_func_t function = rt_resolve(va);
    for (int i = nargs; i > 0; i--) PUSH32(g_esp, args[i - 1]);
    PUSH32(g_esp, 0xFFFFFFF0u);
    function();
    if (!stdcall) g_esp += 4u * (uint32_t)nargs;
    return g_eax;
}
""",
"sh2_file_path.inc": r"""#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
/* The entry of directory `dir` ("" is the current one) whose name equals `name` without regard to
 * case, copied to `out`; 1 when there is one. */
static int match_ci(const char *dir, const char *name, char *out, size_t n) {
    DIR *folder = opendir(*dir ? dir : ".");
    if (!folder) return 0;
    int found = 0;
    for (struct dirent *entry; !found && (entry = readdir(folder));)
        if (!strcasecmp(entry->d_name, name)) { snprintf(out, n, "%s", entry->d_name); found = 1; }
    closedir(folder);
    return found;
}
""",
"sh2_file_read.inc": r"""/* Up to `n` bytes of `f` into guest memory at `va`; the count read. Through a host buffer: the
 * recorder write-protects guest pages to see host writes, and a read() straight into one fails
 * with EFAULT instead of faulting (it showed as a start-up mismatch). */
static size_t rt_fread(uint32_t va, size_t n, FILE *f) {
    static char buffer[1u << 16];
    size_t done = 0;
    while (done < n) {
        const size_t want = n - done < sizeof buffer ? n - done : sizeof buffer;
        const size_t got = fread(buffer, 1, want, f);
        memcpy((void *)XBOX_PTR(va + (uint32_t)done), buffer, got);
        done += got;
        if (got < want) break;
    }
    return done;
}
""",
"sh2_window_kernel.inc": r"""/* GetVersionExA(info): Windows XP, 5.1 build 2600, VER_PLATFORM_WIN32_NT, no service pack text.
 * The size field and the rest of the structure are left as the caller set them. */
static uint32_t GetVersionExA(void) {
    const uint32_t info = MEM32(g_esp + 4);
    MEM32(info + 4) = 5;
    MEM32(info + 8) = 1;
    MEM32(info + 12) = 2600;
    MEM32(info + 16) = 2;
    MEM8(info + 20) = 0;
    return 1;
}
""",
"sh2_window_crt.inc": r"""#include <strings.h>
/* _strnicmp(a, b, n), cdecl. */
static uint32_t c_strnicmp(void) {
    return (uint32_t)strncasecmp((const char *)XBOX_PTR(MEM32(g_esp + 4)), (const char *)XBOX_PTR(MEM32(g_esp + 8)), MEM32(g_esp + 12));
}
""",
}

class CppStartup(C.CInitialization):
    INSTRUCTION_BUDGET=3000
    evidence_notes={"oracle":"Original x86/Unicorn plus independent void x86 walker and scoped CRT contracts",
        "vendor_dll_comparison":False,"scope":"Bounded real C++ startup; next unselected callback stops before execution"}
    def __init__(self,plan,manifest,base):
        super().__init__()
        self.approved_indirect=plan.get("approved_indirect_edges",{})
        self.guest_keyboard_layout=plan.get("guest_keyboard_layout")
        self.d3dx_projection_services=plan.get("d3dx_projection_services",False)
        self.d3dx_inverse_services=plan.get("d3dx_inverse_services",False)
        self.d3dx_rotation_services=plan.get("d3dx_rotation_services",False)
        self.d3dx_vector_services=plan.get("d3dx_vector_services",False)
        self.d3dx_filter_services=plan.get("d3dx_filter_services",False)
        self.managed_texture_formats=plan.get("managed_texture_formats")
        self.d3d9_managed_textures=plan.get("d3d9_managed_textures",False)
        self.d3d9_shader_profile=plan.get("d3d9_shader_profile")
        self.d3d9_gamma=plan.get("d3d9_gamma",False)
        self.crt_trig_services=plan.get("crt_trig_services",False)
        self.crt_pow_hemisphere=plan.get("crt_pow_hemisphere",False)
        self.d3d9_buffers=plan.get("d3d9_buffers",False)
        self.d3d9_cubes=plan.get("d3d9_cubes",False)
        # ARM64 -O0 under QEMU exceeded 60 s on the expanded profile; a time limit is not a mismatch.
        self.NATIVE_TIMEOUT=600 if plan.get("expanded_startup") is True else 60 if self.d3d9_cubes else 2
        self.crt_exp_services=plan.get("crt_exp_services",False)
        self.crt_pow_services=plan.get("crt_pow_services",False)
        self.d3d9_textures=plan.get("d3d9_textures",False)
        self.d3d9_queries=plan.get("d3d9_queries",False)
        self.d3d9_device=plan.get("d3d9_device",False)
        self.d3d9_caps=plan.get("d3d9_caps",False)
        self.d3d9_identity=plan.get("d3d9_identity",False)
        self.d3d9_services=plan.get("d3d9_services",False)
        self.crt_config_services=plan.get("crt_config_services",False)
        self.dxdiag_profile=plan.get("dxdiag_profile")
        self.com_services=plan.get("com_services",False)
        self.dinput_services=plan.get("dinput_services",False)
        self.path_services=plan.get("path_services",False)
        self.guest_ui_language=plan.get("guest_ui_language")
        self.tls_services=plan.get("tls_services",False)
        self.userdata_services=plan.get("userdata_services",False)
        self.directory_services=plan.get("directory_services",False)
        self.engine_services=plan.get("engine_services",False)
        self.window_profile=plan.get("window_profile")
        self.window_wire_words=56 if self.window_profile else 0
        self.file_wire_words=72 if self.window_profile else 0
        self.steam_profile=plan.get("steam_profile")
        self.timing=bool(plan.get("timing_profile"))
        if self.timing:
            from tools.validation import validate_real_function as R
            volume=os.statvfs(R.EXE.parent)
            if volume.f_frsize<512 or volume.f_frsize%512:raise ValueError("Unsupported backing volume geometry.")
            self.volume_geometry=(volume.f_frsize//512,512,volume.f_bavail,volume.f_blocks)
            if not all(0<=x<=0xffffffff for x in self.volume_geometry):raise ValueError("Backing volume exceeds DWORD geometry.")

        self.continue_crt=bool(plan.get("continue_crt"))
        self.deferred_targets={i["target"] for f in plan["functions"] for i in f.get("deferred_calls",[])}
        self.compact_trace=plan.get("expanded_startup") is True
        self.plan=plan;self.manifest=manifest;self.base=base;self.imports=manifest["imports"]
        self.addresses=sorted(int(f["address"],16) for f in manifest["functions"].values())
        self.stack_probe=0x6ED330 in self.addresses
        if self.stack_probe:
            f=next(f for f in manifest["functions"].values()if int(f["address"],16)==0x6ED330)
            if f["size"]!=43 or f["sha256"]!="f8675b4976f7b8efc0bd917aebab734d11ca90222d20bcd2a166ce9914ed2b6e":
                raise ValueError("Stack-probe ABI contract requires the pinned original helper.")
        self.image_write_budget=plan["max_image_write_bytes"]
        self.exit_capacity=32 if len(plan["callbacks"])>1280 else 16
        self.slot_capacity=plan["slot_capacity"]
        self.function_capacity=max(64,len(self.addresses))
        if self.slot_capacity>1680 or self.function_capacity>(4096 if plan.get("expanded_startup") is True else 2048):raise ValueError("Explicit startup instrumentation budget exceeded.")
        self.cpp_wire_words=12+16*self.slot_capacity
        self.trace_offset=774+self.cpp_wire_words
        self.service_capacity=(1048576 if plan.get("expanded_startup") is True else 131072) if self.crt_trig_services else 70000 if self.crt_exp_services else 8 if len(plan["callbacks"])<=16 else 2*len(plan["callbacks"])
        self.icon_wire_words=2064 if "LoadImageA" in self.imports else 0
        self.class_wire_words=80 if "RegisterClassExA" in self.imports else 0
        self.output_words=self.trace_offset+2*self.function_capacity+8*self.service_capacity+4+self.icon_wire_words+self.class_wire_words+self.window_wire_words+self.file_wire_words
        self.has_heap="_aligned_malloc" in self.imports
        self.process=lambda:P.with_heap(C.process(),size=(256 if plan.get("expanded_startup") is True else 16 if self.d3d9_buffers else 8)<<20) if self.has_heap else C.process()
        self.EXTRA_WORDS=self.output_words-9
        self.INSTRUCTION_BUDGET=(128000000 if self.d3d9_cubes else 8000000 if self.managed_texture_formats else 2000000 if self.d3d9_shader_profile else 500000) if self.has_heap else 3000+100*len(plan["callbacks"])
        self.EMULATION_TIMEOUT_US=(1200000000 if self.d3d9_cubes else 60000000 if self.d3d9_shader_profile else 15000000) if self.has_heap else 1000000
        if plan.get("expanded_startup"):self.INSTRUCTION_BUDGET=512000000;self.EMULATION_TIMEOUT_US=7200000000
        self.base_addresses={int(f["address"],16) for f in base["functions"].values()}
        self.execution_summary={}
        self.unresolved={a for f in plan["functions"] for a in f["indirect_unresolved"]}
        self.function_pointer_sites={int(a):e for a,e in plan.get("function_pointer_sites",{}).items()}
        self.function_pointer_targets=set(self.addresses)
        self.unresolved-=set(self.function_pointer_sites)
        self.exception_stops={a for f in plan["functions"] for a in f["exception_entries"]}
        self.instruction_stops={i["address"]:i["mnemonic"] for f in plan["functions"] for i in f["instruction_frontiers"]}
        guarded={a for a,kind in self.instruction_stops.items()if kind=='quarantined_layout'}
        if guarded or plan.get('guarded_layouts'):
            from tools.pipeline.guarded_layout import verify
            from tools.validation import validate_real_function as R
            import pefile
            pe_guard=pefile.PE(data=R.verify_input());expected=set()
            try:
                nodes={f['address']:f for f in plan['functions']}
                for key,request in plan.get('guarded_layouts',{}).items():
                    address=int(key,0);node=nodes[address]
                    expected.update(verify(pe_guard.get_data(address-pe_guard.OPTIONAL_HEADER.ImageBase,node['size']),address,request,exception_entries=node['exception_entries']))
            finally:pe_guard.close()
            if guarded!=expected:raise ValueError('Quarantine runtime guards differ from certified layout')
    def verify_imports(self,data,m):
        if m!=self.manifest:raise ValueError("Automatic plan changed.")
        super().verify_imports(data,self.base)
        import pefile
        pe=pefile.PE(data=data)
        try:
            if self.d3dx_inverse_services or self.d3dx_vector_services:
                import capstone
                from tools.graphics.d3dx_inverse import verify_observability
                decoder=capstone.Cs(capstone.CS_ARCH_X86,capstone.CS_MODE_32)
                for function in m["functions"].values():
                    address=int(function["address"],16)
                    verify_observability(decoder.disasm(pe.get_data(address-pe.OPTIONAL_HEADER.ImageBase,function["size"]),address))
            actual={i.address:(d.dll.decode(),i.name.decode() if i.name else "#"+str(i.ordinal)) for d in pe.DIRECTORY_ENTRY_IMPORT for i in d.imports}
            for name,slot in self.plan.get("data_imports",{}).items():
                if actual.get(int(slot,16))!=("MSVCR90.dll",name):raise ValueError("CRT data IAT changed.")
            for name,imp in self.imports.items():
                if actual.get(int(imp["iat"],16))!=(imp["dll"],imp.get("import_name",name)):raise ValueError("IAT identity changed.")
        finally:pe.close()
    def config(self):
        macros={"DECODE":"_decode_pointer","ONEXIT":"_onexit","MAINARGS":"__getmainargs",
                "LOCK":"_lock","UNLOCK":"_unlock","DLLONEXIT":"__dllonexit", "ALIGNED_MALLOC":"_aligned_malloc","ALIGNED_FREE":"_aligned_free","STRRCHR":"strrchr","STRLWR":"_strlwr","LOADLIBRARYA":"LoadLibraryA","STRNCMP":"strncmp","GETTICKCOUNT":"GetTickCount","ISALPHA":"isalpha","ISDIGIT":"isdigit","ISSPACE":"isspace","ISALNUM":"isalnum","ISCNTRL":"iscntrl","ISLOWER":"islower","ISPUNCT":"ispunct","ISUPPER":"isupper","ISXDIGIT":"isxdigit","TOUPPER":"toupper","REALLOC":"realloc","FREE":"free","IOB_FUNC":"__iob_func","SETJMP3":"_setjmp3","MEMSET":"memset","STRNCPY":"strncpy","VIRTUALALLOC":"VirtualAlloc","VIRTUALFREE":"VirtualFree","QPF":"QueryPerformanceFrequency","QPC":"QueryPerformanceCounter","CISQRT":"_CIsqrt","STRSTR":"strstr","CREATEMUTEX":"CreateMutexA","LASTERROR":"GetLastError","LOADSTRING":"LoadStringA","LOADIMAGE":"LoadImageA","REGISTERCLASS":"RegisterClassExA"}
        text=super().config()+"#define SH2_CPP_AUTO 1\n"
        if self.window_profile:text+="#define SH2_WINDOW_CREATION 1\n#define CPP_WINDOW_PROC 0x%xu\n#define CPP_WINDOW_WIRE_WORDS 56u\n#define CPP_FILE_WIRE_WORDS 72u\n"%self.plan["window_callback"]["target"]
        if self.steam_profile:text+="#define SH2_STEAM_CLIENT_ABSENT 1\n"
        if self.timing:text+="#define SH2_GUEST_TIMING 1\n"
        if self.continue_crt:text+="#define SH2_CRT_CONTINUE 1\n"
        text+="#define CPP_ICON_WIRE_WORDS %du\n"%self.icon_wire_words
        text+="#define CPP_BLOCK_BUDGET 1024u\n"
        text+="#define CPP_EXIT_CAPACITY %du\n"%self.exit_capacity
        text+="#define INITTERM_MAX_SLOTS %du\n"%self.slot_capacity
        text+="#define CPP_SERVICE_CAPACITY %du\n"%self.service_capacity
        text+="#define CPP_CALLBACK_LIMIT %du\n"%len(self.plan["callbacks"])
        text+="#define CPP_FUNCTION_CAPACITY %du\n"%self.function_capacity
        text+="#define CPP_TRACE_OFFSET %du\n#define CPP_OUTPUT_WORDS %du\n"%(self.trace_offset,self.output_words)
        text+="#define CPP_NEXT 0x%xu\n"%self.plan["next_callback"]
        for name,imp in self.imports.items():
            if name=="#3" and imp["dll"].lower()=="audiodrv.dll":text+="#define CPP_AUDIODRV_RENDER "+imp["token"]+"u\n"
        text+="#define CPP_EXTRA_TOKENS "+",".join(i["token"]+"u" for name,i in self.imports.items() if name not in self.base["imports"])+"\n"
        text+="#define CPP_FUNCTIONS "+",".join("0x%xu"%a for a in self.addresses)+"\n"
        for macro,name in macros.items():
            if macro=="CISQRT" and not self.timing:continue
            if name not in self.imports:continue
            text+="#define CPP_%s %su\n"%(macro,self.imports[name]["token"])
        return text
    def prepare_runtime(self,destination):
        if self.directory_services:
            from tools.contracts.directory_contract import emit
            emit(self.plan["directory_snapshot"],destination)
        if self.window_profile:
            from tools.graphics.window_host import prepare
            prepare(destination)
            from tools.validation import validate_sh2_backend as S
            # Small services the window and file fixtures include, written for this project (they
            # were cut from SH2-NX's sources until 2026-11-20; roadmap R1, THIRD_PARTY.md).
            for name,text in PROJECT_SERVICES.items():(destination/name).write_text(text)
            rows=["{%du,%du,%du,%du}"%(e["site"],e["vtable"],e["slot"],e["target"])for e in self.approved_indirect.values()]
            (destination/"cpp_indirect.inc").write_text("static const uint32_t cpp_indirect_edges[][4]={"+",".join(rows)+"};\n")
        if not self.has_heap:return
        # The guest heap is runtime/guest/guest_heap.h (project code since 2026-11-20; roadmap R1).
        if self.timing:
            # Import metadata remains generated and fail closed. Keep new
            # service constants in the host-only include, not every function's
            # shared configuration header.
            import re
            aliases={};lines=["#define SH2_ENGINE_SERVICES 1"] if self.engine_services else []
            if self.d3d9_gamma:lines.append("#define SH2_D3D9_GAMMA_NOCAP 1")
            if self.crt_trig_services:
                from tools.contracts.crt_trig_contract import config
                from tools.contracts.crt_projection_math import config as projection_config
                lines.append(projection_config())
                if "_CIatan2" in self.imports:
                    from tools.contracts.crt_atan2_contract import config as atan2_config
                    lines.extend([atan2_config(),"#define CPP_CIATAN2 "+self.imports["_CIatan2"]["token"]+"u"])
                lines.extend((["#define SH2_CRT_TRIG_LIBM 1"] if self.plan.get("expanded_startup") is True else [])+["#define SH2_CRT_TRIG_SAMPLES 1",config(),"#define CPP_CISIN "+self.imports["_CIsin"]["token"]+"u","#define CPP_CICOS "+self.imports["_CIcos"]["token"]+"u","#define CPP_CITAN "+self.imports["_CItan"]["token"]+"u"])
            if self.crt_pow_hemisphere:
                from tools.contracts.crt_pow_hemisphere import config
                lines.extend(["#define SH2_CRT_POW_HEMISPHERE 1",config()])
            if self.d3d9_buffers:lines.append("#define SH2_D3D9_BUFFERS 1")
            if self.d3d9_cubes:lines.append("#define SH2_D3D9_CUBES 1")
            if self.crt_exp_services:
                from tools.contracts.crt_exp_contract import config
                lines.extend(["#define SH2_CRT_EXP_FINITE 1",config(),"#define CPP_CIEXP "+self.imports["_CIexp"]["token"]+"u"])
            if self.crt_pow_services:
                from tools.contracts.crt_pow_contract import config
                lines.extend(["#define SH2_CRT_POW_ONE 1",config(),"#define CPP_CIPOW "+self.imports["_CIpow"]["token"]+"u"])
            if self.guest_keyboard_layout is not None:lines.append("#define CPP_KEYBOARD_LAYOUT 0x%08xu"%self.guest_keyboard_layout)
            if self.d3dx_filter_services:lines.append("#define SH2_D3DX_BOX 1")
            if self.d3dx_projection_services:lines.append("#define SH2_D3DX_CAMERA_PROJECTION 1")
            if self.d3dx_inverse_services:lines.append("#define SH2_D3DX_TRANSLATION_INVERSE 1")
            if self.d3dx_rotation_services:lines.append("#define SH2_D3DX_IDENTITY_ROTATION 1")
            if self.d3dx_vector_services:lines.append("#define SH2_D3DX_VECTOR_TRANSFORM 1")
            if self.d3d9_caps:
                from tools.graphics.d3d9_caps import c_config
                lines.extend(c_config(self.d3d9_device,self.d3d9_shader_profile))
                if self.d3d9_managed_textures:lines.append("#define SH2_D3D9_MANAGED_TEXTURES 1")
                if self.managed_texture_formats:lines.extend(["#define SH2_D3D9_MANAGED_ARGB 1","#define CPP_DI_LIMIT %d"%(32768 if self.plan.get("expanded_startup") is True else 64)]+(["#define SH2_D3D9_DXT1 1","#define SH2_D3DX_BUFFER 1"] if self.plan.get("expanded_startup") is True else []))
                if self.d3d9_device:lines.append("#define SH2_D3D9_DEVICE 1")
                if self.d3d9_queries:lines.append("#define SH2_D3D9_QUERIES 1")
                if self.d3d9_textures:lines.append("#define SH2_D3D9_TEXTURES 1")
            if self.d3d9_identity:lines.append("#define SH2_D3D9_IDENTITY 1")
            if self.d3d9_services:lines.append("#define SH2_D3D9_SERVICES 1")
            if self.crt_config_services:lines.append("#define SH2_CRT_CONFIG 1")
            if self.dxdiag_profile:
                from tools.contracts.dxdiag_contract import CALLS as DX_CALLS
                lines.append("#define SH2_DXDIAG_PROFILE 1")
                lines.append("#define CPP_DXDIAG_CALLS "+",".join("{0x%xu,%du,%du,%du}"%(site,*meta[:3])for site,meta in sorted(DX_CALLS.items())))
            if self.com_services:lines.append("#define SH2_COM_SERVICES 1")
            if self.dinput_services:
                lines.append("#define SH2_DINPUT_SERVICES 1")
                lines.append("#define CPP_DINPUT_CALLS "+",".join("{0x%xu,%du,%du,%du}"%(site,*meta[:3])for site,meta in sorted(DINPUT_CALLS.items())))
            if self.path_services:lines.append("#define SH2_PATH_SERVICES 1")
            if self.guest_ui_language is not None:lines.append("#define CPP_USER_UI_LANGUAGE %du"%self.guest_ui_language)
            if self.tls_services:lines.append("#define SH2_TLS_SERVICES 1")
            if self.directory_services:lines.append("#define SH2_DIRECTORY_SERVICES 1")
            if self.userdata_services:
                import json
                from tools.validation.validate_recomp import ROOT
                lines.extend(["#define SH2_USERDATA_SERVICES 1", "#define PSYCHONAUTS_BUILD_ROOT "+json.dumps(str(ROOT/"build"))])
            for name,imp in self.imports.items():
                alias=re.sub("[^A-Z0-9_]","_",name.upper())
                if alias in aliases:raise ValueError("Import token alias collision: %s / %s"%(aliases[alias],name))
                aliases[alias]=name
                lines.append("#define CPP_IMPORT_%s %su"%(alias,imp["token"]))
            lines.append("static const uint32_t cpp_deferred_targets[]={"+",".join("0x%xu"%a for a in sorted(self.deferred_targets))+"};")
            lines.append("#define CPP_DEFERRED_COUNT %du"%len(self.deferred_targets))
            lines.append("static const uint32_t cpp_import_arity[][2]={"+",".join("{%su,%du}"%(imp["token"],imp["stack_arguments"]) for imp in self.imports.values())+"};")
            (destination/"cpp_imports.inc").write_text("\n".join(lines)+"\n")
    def preamble(self):
        text=super().preamble().replace("size==12u && scope==0x77bb30u && ret==0x6ed99fu",
            "(size==12u && scope==0x77bb30u && ret==0x6ed99fu) || (size==20u && scope==0x77bae8u && ret==0x6ed1e2u)")
        result=text+("void psychonauts_timing_begin(uint32_t);\nvoid psychonauts_timing_end(uint32_t);\n" if self.timing else "")+"""\nvoid psychonauts_cpp_cpuid(uint32_t);
static inline void psychonauts_cpp_epilog_call(uint32_t va,void (*fn)(void)) {
    if(getenv("PSYCHONAUTS_RAW_CPP_EPILOG")){RECOMP_ABI_CALL(va,fn);return;}
    uint32_t sp=g_esp,bp=g_seh_ebp,ret=MEM32(sp),eax=g_eax,edx=g_edx;
    uint32_t edi=MEM32(sp+4),esi=MEM32(sp+8),ebx=MEM32(sp+12);
    uint32_t parent=MEM32(bp),head=MEM32(bp-16);
    if(va!=0x6edb91u || ret!=0x6ed271u || MEM32(g_fs_base)!=bp-16u)exit(97);
    fn(); /* exact generated original epilogue; not a cdecl register contract */
    if(g_esp!=bp+4 || g_eax!=eax || g_edx!=edx || g_ecx!=ret ||
       g_edi!=edi || g_esi!=esi || g_ebx!=ebx || g_seh_ebp!=parent ||
       MEM32(g_fs_base)!=head || MEM32(bp)!=ret)exit(97);
}
"""
        if self.stack_probe:
            result+="""
static inline void psychonauts_stack_probe_call(uint32_t va,void(*fn)(void)) {
    if(getenv("PSYCHONAUTS_RAW_STACK_PROBE")){RECOMP_ABI_CALL(va,fn);return;}
    uint32_t sp=g_esp,n=g_eax,ret=MEM32(sp),cx=g_ecx,dx=g_edx,bx=g_ebx;
    uint32_t si=g_esi,di=g_edi,bp=g_ebp,seh=g_seh_ebp,fs=g_fs_base,head=MEM32(fs);
    int df=g_df,top=g_fp_top;
    fn(); /* all original probes, stack transfer, return copy and RET */
    if(va!=0x6ed330u || g_esp!=sp+4u-n || g_eax!=ret || MEM32(g_esp-4)!=ret ||
       g_ecx!=cx || g_edx!=dx || g_ebx!=bx || g_esi!=si || g_edi!=di ||
       g_ebp!=bp || g_seh_ebp!=seh || g_fs_base!=fs || MEM32(fs)!=head ||
       g_df!=df || g_fp_top!=top)exit(97);
}
"""
        if self.dinput_services:result+="void psychonauts_dinput_call(uint32_t,uint32_t,uint32_t);"+chr(10)
        if self.window_profile:result+="_Noreturn void psychonauts_instruction_stop(uint32_t);"+chr(10)
        if self.approved_indirect:result+="void psychonauts_checked_indirect(uint32_t,uint32_t,uint32_t,uint32_t);"+chr(10)
        if self.function_pointer_sites:result+="void psychonauts_checked_function_pointer(uint32_t,uint32_t);"+chr(10)
        if os.environ.get("PSYCHONAUTS_RECORD_STEPS") is not None:result+="void psychonauts_step(uint32_t);"+chr(10)
        return result


    def instrument(self,t):
        super().instrument(t)
        self.continuation_blocks=set();self.continuation_instruction_traces=set()
        if self.continue_crt:
            import capstone as CS
            root=self.manifest["functions"]["crt_c_initialization"]
            address=int(root["address"],16);p=self.process()
            raw=p["image"][address-p["base"]:address-p["base"]+root["size"]]
            decoder=CS.Cs(CS.CS_ARCH_X86,CS.CS_MODE_32);decoder.detail=True
            self.continuation_blocks=L.block_sites({address:list(decoder.disasm(raw,address))})
        lifter=t.lifter
        lifter.psychonauts_pre_instruction_stops=self.instruction_stops
        old=lifter._lift_call
        def call(s,i,ops):
            lines=old(i,ops)
            if self.stack_probe and i.call_target==0x6ED330:
                if sum(l.count("RECOMP_ABI_CALL(")for l in lines)!=1:raise ValueError("Unexpected stack-probe CALL emission.")
                return [l.replace("RECOMP_ABI_CALL(","psychonauts_stack_probe_call(")for l in lines]
            if i.address==0x6ED43A:
                # Ordinary callee frames can contain SEH helpers. Restore the
                # caller's SEH bridge once the actual call returns and FS agrees.
                return ["{ uint32_t _cpp_seh=g_seh_ebp,_cpp_head=MEM32(g_fs_base);",*lines,
                        "if(MEM32(g_fs_base)!=_cpp_head)exit(97); g_seh_ebp=_cpp_seh; }"]
            if i.address==0x6ED26C:
                if i.call_target!=K.SEH_EPILOG:raise ValueError("Epilogue call changed.")
                if sum(l.count("RECOMP_ABI_CALL(") for l in lines)!=1:raise ValueError("Unexpected epilogue emission.")
                return [l.replace("RECOMP_ABI_CALL(","psychonauts_cpp_epilog_call(") for l in lines]
            return lines
        lifter._lift_call=MethodType(call,lifter)
        old_instruction=lifter.lift_instruction
        def instruction(s,i):
            if self.instruction_stops.get(i.address)=='quarantined_layout':
                publish=["g_ebp=ebp; g_seh_ebp=ebp;"]if s.publishes_ebp else[]
                return [*publish,"psychonauts_instruction_stop(0x%xu);"%i.address]
            if self.instruction_stops.get(i.address)=="seto":
                if i.mnemonic!="seto":raise ValueError("Unsupported instruction boundary changed")
                publish=["g_ebp=ebp; g_seh_ebp=ebp;"]if s.publishes_ebp else[]
                return [*publish,"psychonauts_instruction_stop(0x%xu);"%i.address]
            if self.dinput_services and i.address in DINPUT_CALLS:
                if i.mnemonic!="call" or len(i.operands)!=1 or i.op_str!=DINPUT_CALLS[i.address][3]:raise ValueError("DirectInput call-site ABI changed")
                return ["g_ebp=ebp; g_seh_ebp=ebp;", "psychonauts_dinput_call(0x%xu,0x%xu,g_%s);"%(i.address,i.address+2,i.op_str)]
            if self.dinput_services and i.address in self.unresolved and i.mnemonic=="call" and i.size==2 and i.op_str in("eax","ecx","edx","ebx","esi","edi"):
                return ["g_ebp=ebp; g_seh_ebp=ebp;", "psychonauts_dinput_call(0x%xu,0x%xu,g_%s);"%(i.address,i.address+2,i.op_str)]
            lines=old_instruction(i)
            prefix=[]
            if self.stack_probe and i.address==0x6ED357:
                # TEST's flags are dead on the loop backedge. Its stack-page
                # read must still fault when uncommitted, including at O2.
                if i.mnemonic!="test":raise ValueError("Original stack probe changed.")
                prefix.append("(void)*(volatile uint32_t*)XBOX_PTR(g_eax);")
            if i.address in self.continuation_blocks:
                self.continuation_instruction_traces.add(i.address)
                prefix=['RECOMP_TRACE_ESP("crt-continuation", "block 0x%08X");'%i.address]
            if i.mnemonic=="rdtsc" and self.timing:
                return [*prefix,"psychonauts_timing_begin(0x%xu);"%i.address,*lines,"psychonauts_timing_end(0x%xu);"%i.address]
            if i.mnemonic=="cpuid" and any(f["address"]<=i.address<f["address"]+f["size"] for f in self.plan["functions"]):
                return [*prefix,"psychonauts_cpp_cpuid(0x%xu);"%i.address]
            if i.address in self.function_pointer_sites:
                e=self.function_pointer_sites[i.address]
                expression="MEM32(0x%xu)"%e["disp"]if e["register"]is None else "g_"+e["register"]if e["disp"]is None else "MEM32(g_%s+(%d))"%(e["register"],e["disp"])
                guard="psychonauts_checked_function_pointer(0x%xu,%s);"%(i.address,expression)
                publications=[n for n,line in enumerate(lines)if line.strip().startswith("g_seh_ebp =")]
                if len(publications)!=1:raise ValueError("Checked function-pointer CALL requires a published caller frame")
                at=publications[0]+1
                return [*prefix,*lines[:at],guard,*lines[at:]]
            if i.address in self.approved_indirect:
                edge=self.approved_indirect[i.address]
                guard="psychonauts_checked_indirect(0x%xu,g_%s,g_%s,g_%s);"%(i.address,edge["table_register"],edge["target_register"],edge["object_register"])
                publications=[n for n,line in enumerate(lines)if line.strip().startswith("g_seh_ebp =")]
                if len(publications)!=1:raise ValueError("Checked vtable CALL requires a published caller frame")
                at=publications[0]+1
                return [*prefix,*lines[:at],guard,*lines[at:]]
            if (os.environ.get("PSYCHONAUTS_WHOLE_GAME") and i.address in self.unresolved and i.mnemonic=="call"
                    and i.address not in self.exception_stops and i.address not in self.instruction_stops):
                # Roadmap M2: with the whole game linked, the indirect call dispatches through the
                # lookup chain, which runs only proven function entries or host tokens and makes a
                # recorded stop for anything else. No stop before the call.
                return [*prefix,*lines]
            if i.address in self.unresolved or i.address in self.exception_stops or i.address in self.instruction_stops:
                trace='RECOMP_TRACE_ESP("automatic", "unresolved call 0x%08X");'%i.address
                if i.address in self.unresolved:
                    publications=[n for n,line in enumerate(lines)if line.strip().startswith("g_seh_ebp =")]
                    if len(publications)>1:raise ValueError("Ambiguous indirect-call frame publication")
                    if publications:
                        at=publications[0]+1
                        return [*prefix,*lines[:at],trace,*lines[at:]]
                return [trace,*prefix,*lines]
            return [*prefix,*lines]
        # Replay tooling. Both switches are PSYCHONAUTS_* variables, so every cache keys on them
        # and a build made with either can never be reused as a normal build.
        plant=os.environ.get("PSYCHONAUTS_PLANT_ERROR");plant=int(plant,0) if plant else None
        steps=os.environ.get("PSYCHONAUTS_RECORD_STEPS") is not None
        from tools.pipeline.regenerate_game import is_setjmp_call,script_stack_retirement,setjmp_entries,setjmp_wrap
        from tools.validation import validate_real_function as RF
        setjmp_slots,setjmp_thunks=setjmp_entries(RF.verify_input()) if os.environ.get("PSYCHONAUTS_WHOLE_GAME") else (set(),set())
        # Calls are lifted through _lift_call, not lift_instruction.
        lifted_call=lifter._lift_call
        def setjmp_call(s,i,ops):
            lines=lifted_call(i,ops)
            return setjmp_wrap(lines) if is_setjmp_call(i,setjmp_slots,setjmp_thunks) else lines
        lifter._lift_call=MethodType(setjmp_call,lifter)
        def checked(s,i):
            lines=instruction(s,i)
            if setjmp_slots:lines=script_stack_retirement(i,lines)
            # Self-test of the checker: a deliberately wrong translation of one instruction.
            if plant==i.address:lines=[*lines,"g_eax ^= 1u; /* planted error: replay self-test */"]
            # Narrowing a mismatch: report the register state before every instruction.
            if steps:lines=["psychonauts_step(0x%xu);"%i.address,*lines]
            return lines
        lifter.lift_instruction=MethodType(checked,lifter)
    def make_case(self,index):
        c=super().make_case(index)
        if self.timing:
            # A fresh Windows startup has stack space for the application.
            # The inherited prefix corpus also contains a 512-byte remaining
            # stack stress case; keep that as a separate explicit fault control.
            c["esp"]=K.ESP-16*(index%8)
        return c
    def make_vector(self,c,index):
        r,f,cw,m=super().make_vector(c,index);m=bytearray(m)
        for imp in self.imports.values():struct.pack_into("<I",m,int(imp["iat"],16)-self.process()["base"],int(imp["token"],16))
        # Process-owned exit list. No preinitialized game globals or callback results.
        P.write32(self.process(),m,J.CRT+0x100,0)
        for a in range(J.CRT+0x104,J.CRT+0x104+4*self.exit_capacity,4):P.write32(self.process(),m,a,0)
        if "QueryPerformanceCounter" in self.imports:
            # A declared, reproducible first-clock sample, not elapsed-time
            # emulation. A second read or RDTSC still stops before execution.
            counter=1_000_000_000+index*1_000_003
            P.write32(self.process(),m,J.CRT+0x300,counter&0xffffffff)
            P.write32(self.process(),m,J.CRT+0x304,counter>>32)
        if self.timing:
            from tools.contracts import guest_timing as GT
            GT.write(self.process(),m,c.get("timing_profile",self.plan["timing_profile"]),index)
            offset=P.memory_offset(self.process(),J.CRT+0x600,260,P.R|P.W)
            m[offset:offset+260]=b"C:\\Psychonauts\0"+bytes(245)
            P.write32(self.process(),m,J.CRT+0x720,c.get("windows_profile",1))
            for n,value in enumerate(c.get("volume_geometry",self.volume_geometry)):
                P.write32(self.process(),m,J.CRT+0x740+4*n,value)
        if self.steam_profile:
            # Provider facts, not an injected API return: the client registry key
            # is absent and no steamclient module is loaded. Other contexts stop.
            for i,value in enumerate((0x53544D30,2,0,0)):
                P.write32(self.process(),m,J.CRT+0x760+4*i,value)
        if self.continue_crt:
            text=c.get("command_line",'"Psychonauts.exe"' if index&1 else "Psychonauts.exe")
            # The game's own audio-off switch; no audio backend exists yet, except in programs
            # built with the translated sound DLLs (roadmap M6, PSYCHONAUTS_SOUND_DLLS).
            if self.plan.get("expanded_startup") is True and not os.environ.get("PSYCHONAUTS_SOUND_DLLS"):text+=" -nosound"
            if index&2:text+="  "
            raw=text.encode("ascii")+b"\0"
            if len(raw)>256:raise ValueError("Command line exceeds owned storage.")
            slot=int(self.plan["data_imports"]["_acmdln"],16)
            struct.pack_into("<I",m,slot-self.process()["base"],J.CRT+0x8e0)
            P.write32(self.process(),m,J.CRT+0x8e0,J.CRT+0x900)
            off=P.memory_offset(self.process(),J.CRT+0x900,256,P.R|P.W)
            m[off:off+256]=raw+bytes(256-len(raw))
        p=self.process()
        expected=p["size"]+K.STACK_SIZE+len(p.get("thread_image",b""))+len(p.get("crt_image",b""))+p.get("heap_size",0)
        if len(m)!=expected:raise ValueError("Startup memory wire does not match bounded process backing.")
        if "desktop_bounds" in c:
            bounds=c["desktop_bounds"]
            if len(bounds)!=4 or any(type(x)is not int for x in bounds) or bounds[:2]!=[0,0] or not all(0<x<=16384 for x in bounds[2:]):
                raise ValueError("Unsupported single-display desktop bounds.")
            for i,value in enumerate([0x44534b31,*bounds]):
                P.write32(self.process(),m,J.CRT+0xb00+4*i,value)
        if self.window_profile:
            from tools.contracts.window_contract import initialize
            m=initialize(self,m,c)
        return r,f,cw,bytes(m)
    def instrument_body(self,body,start,ins):
        # Preserve the reviewed base CFG trace. Automatic nodes have per-function
        # entry/return counts plus complete memory and callback observations.
        if self.continue_crt and start==0x6ED480:
            import re
            expected=L.block_sites({start:ins})
            labels={int(x,16) for x in re.findall(r"(?m)^loc_([0-9A-F]{8}): ;",body)}
            traced=self.continuation_instruction_traces
            if labels-expected or labels|traced!=expected:
                raise ValueError("Continuation block trace is incomplete: labels=%s traces=%s expected=%s"%(sorted(labels),sorted(traced),sorted(expected)))
            # SH2 can emit a conditional fallthrough inline without a C label.
            # Trace that exact decoded instruction; require complete independent
            # block coverage instead of assuming every block has a C label.
            return re.sub(r"(?m)^(loc_([0-9A-F]{8}): ;)",
                lambda m:m[1] if int(m[2],16) in traced else m[1]+chr(10)+'    RECOMP_TRACE_ESP("crt-continuation", "block 0x'+m[2]+'");',body)
        return super().instrument_body(body,start,ins) if start in self.base_addresses else body
    def oracle_extension(self,u,ids,p):
        from unicorn import x86_const as X
        ref=super().oracle_extension(u,ids,p)
        old_start=ref.start_cpp;old_code=ref.code_hook;old_memory=ref.memory_access
        old_frontier=ref.frontier_hook;old_snapshot=ref.snapshot
        self.last_reference=ref
        ref.heap_top=0x10000000;ref.allocations={};ref.virtual_reservation=None;ref.virtual_reservations=[];ref.virtual_commits=[];ref.virtual_next=0x08000000;ref.counter_reads=0;ref.plain_allocations={};ref.mutex_objects=[];ref.mutex_handles={};ref.icon_wire=[0]*self.icon_wire_words;ref.class_wire=[0]*self.class_wire_words;ref.desktop=None
        from tools.contracts.tls_contract import TLS
        ref.tls=TLS()
        ref.strtok_next=0
        if self.directory_services:
            from tools.contracts.directory_contract import Search
            ref.searches=Search(self.plan["directory_snapshot"])
            ref.directory_events=[]
        ref.image_write_bytes=set()
        ref.service_owners=[]
        ref.cpp_services=[];ref.function_counts={a:[0,0] for a in self.addresses}
        def owner(s,name,**fields):
            completed=bool(s.cpp and s.entry[6])
            phase=("application" if s.function_counts.get(0x465FC0,[0])[0] else "crt") if completed else "cpp_initializer"
            return dict(name=name,phase=phase,**({"callback":s.completed+1} if not completed else {}),**fields)
        def start(self):
            old_start()
            self.allow_unresolved_targets=True
            self.max_slots=self_adapter.slot_capacity
            self.targets=set(self_adapter.addresses)|{self_adapter.plan["next_callback"]}
            u.reg_write(X.UC_X86_REG_EIP,self.symbols["walker_void_reference"])
        self_adapter=self
        ref.start_cpp=MethodType(start,ref)
        def execute(s,a):
            if not s.cpp:return True
            s.callback_stop_reason=10 if s.completed>=len(self.plan["callbacks"]) else 9
            return s.completed<len(self.plan["callbacks"]) and a in self.addresses
        ref.execute_callback=MethodType(execute,ref)
        ref.cpp_cpuid_pending=None
        def code(self,a):
            if self.cpp_cpuid_pending is not None:
                self.cpp_cpuid_pending.extend(u.reg_read(ids[i]) for i in (0,3,1,2))
                self.cpp_cpuid_pending=None
            if a in self_adapter.cpuid_sites and u.reg_read(ids[0])<=1:
                row=[a,u.reg_read(ids[4]),u.reg_read(ids[0]),u.reg_read(ids[1])]
                self.cpp_services.append(row);self.service_owners.append(owner(self,"cpuid",site=hex(a)))
                self.cpp_cpuid_pending=row
            if a in self.function_counts:self.function_counts[a][0]+=1
            return old_code(a)
        ref.code_hook=MethodType(code,ref)
        absolute=[op for f in self.plan["functions"] for op in f["absolute_memory"]]
        def memory(s,a,n,write):
            if self.has_heap and p["heap"]<=a and a+n<=p["heap"]+p["heap_size"] and 0<n<=16:return True
            if 0<n<=16 and any(b<=a and a+n<=b+size for b,size in commit_spans(s.virtual_commits)):return True
            if p["base"]<=a and a+n<=p["base"]+p["size"] and 0<n<=16:
                if P.accessible(p["regions"],a,n,P.R|P.W) and write:
                    s.image_write_bytes.update(range(a,a+n))
                    if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget")
                    return True
                if not write and P.accessible(p["regions"],a,n,P.R):return True
            # Stack accesses retain the inherited flag-slot bookkeeping and
            # outer stack/SEH checks. They cannot match image absolute operands;
            # avoid rescanning every discovered operand on every stack access.
            if K.STACK<=a and a+n<=K.STACK+K.STACK_SIZE:return old_memory(a,n,write)
            return old_memory(a,n,write) or any(op["address"]<=a and a+n<=op["address"]+op["size"] and op["write" if write else "read"] for op in absolute)
        ref.memory_access=MethodType(memory,ref)
        specs={int(i["token"],16):(name,i) for name,i in self.imports.items() if name not in self.base["imports"]}
        ref.continue_crt=self.continue_crt
        ref.timing_index=0;ref.modeled_rdtsc=[]
        def clock(s,site,kind):
            from tools.contracts import guest_timing as GT
            d=GT.read(u);value=GT.value(d,s.timing_index,kind)
            row=[site,u.reg_read(ids[4]),s.timing_index,kind,value&0xffffffff,value>>32,0,0]
            s.cpp_services.append(row);s.service_owners.append(owner(s,"rdtsc" if kind==2 else "qpc_sample",site=hex(site)))
            s.timing_index+=1
            return value
        # Independent model of runtime/guest/guest_heap.h, byte for byte: a buddy heap whose free
        # blocks carry {class, previous, 0, next} headers, a 4096-slot/64 MiB FIFO quarantine, and
        # buddies joined as blocks leave it. Freeness is kept here, never read from guest bytes.
        heap_lo,heap_size=p.get("heap",0),p.get("heap_size",0)  # groups without a heap never allocate
        top=heap_size.bit_length()-1
        if heap_size and 1<<top!=heap_size:raise ValueError("heap_size")
        ref.heap_free_head={};ref.heap_free=set();ref.heap_high=0
        ref.heap_quarantine=__import__("collections").deque();ref.heap_quarantine_bytes=0;ref.heap_started=False
        def header(block):return list(struct.unpack("<4I",u.mem_read(block,16)))
        def set_word(block,index,value):u.mem_write(block+4*index,struct.pack("<I",value))
        def push(block,cls):
            nxt=ref.heap_free_head.get(cls,0)
            u.mem_write(block,struct.pack("<4I",cls,0,0,nxt))
            if nxt:set_word(nxt,1,block)
            ref.heap_free_head[cls]=block;ref.heap_free.add((block,cls))
        def unlink(block,cls):
            _,previous,_,nxt=header(block)
            if previous:set_word(previous,3,nxt)
            else:ref.heap_free_head[cls]=nxt
            if nxt:set_word(nxt,1,previous)
            ref.heap_free.discard((block,cls))
        def start():
            if not heap_size:raise ValueError("heap_budget")
            if not ref.heap_started:ref.heap_started=True;push(heap_lo,top)
        def release(block):
            cls=header(block)[0]
            while cls<top:
                buddy=heap_lo+((block-heap_lo)^(1<<cls))
                if (buddy,cls) not in ref.heap_free:break
                unlink(buddy,cls);block=min(block,buddy);cls+=1
            push(block,cls)
        def take(cls):
            c=cls
            while c<=top and not ref.heap_free_head.get(c,0):c+=1
            if c>top:return 0
            block=ref.heap_free_head[c];unlink(block,c)
            while c>cls:c-=1;push(block+(1<<c),c)
            return block
        def raw_alloc(s,size):
            if not 0<size<=0x100000:raise ValueError("allocation_size")
            cls=max(5,(size+15).bit_length())
            start()
            block=take(cls)
            if not block:
                while ref.heap_quarantine:
                    old=ref.heap_quarantine.popleft();ref.heap_quarantine_bytes-=1<<header(old)[0];release(old)
                block=take(cls)
                if not block:raise ValueError("heap_budget")
            ref.heap_high=max(ref.heap_high,block-heap_lo+(1<<cls))
            raw=block+16
            u.mem_write(block,struct.pack("<4I",cls,size,0x53483248,0))
            u.mem_write(raw,bytes(size))
            return block,cls,raw
        ref.guest_allocate=lambda size:raw_alloc(ref,size)[2]
        def raw_release(address):
            if not P.accessible(p['regions'],address-16,16,P.R|P.W)or ref.read(address-8)!=0x53483248:raise ValueError('guest heap release pointer')
            u.mem_write(address-8,bytes(4))
            block=address-16;size=1<<ref.read(block)
            while ref.heap_quarantine and (len(ref.heap_quarantine)==4096 or ref.heap_quarantine_bytes+size>64<<20):
                old=ref.heap_quarantine.popleft();ref.heap_quarantine_bytes-=1<<header(old)[0];release(old)
            if ref.heap_quarantine_bytes+size>64<<20:release(block)
            else:ref.heap_quarantine.append(block);ref.heap_quarantine_bytes+=size
        ref.guest_release=raw_release
        def bounded_string(address,limit=260):
            data=bytearray()
            for i in range(limit):
                if not P.accessible(p["regions"],address+i,1,P.R):raise ValueError("string_pointer")
                value=u.mem_read(address+i,1)[0]
                if not value:return bytes(data)
                data.append(value)
            raise ValueError("unterminated_string")
        def frontier(s,a,finish):
            if a in self.approved_indirect:
                edge=self.approved_indirect[a]
                regs={name:u.reg_read(ids[n])for n,name in enumerate(("eax","ecx","edx","ebx","esp","ebp","esi","edi"))}
                table,fn,obj=(regs[edge[k]]for k in("table_register","target_register","object_register"))
                if (table!=edge["vtable"]or fn!=edge["target"]or not P.accessible(p["regions"],obj,4,P.R)
                    or s.read(obj)!=table or s.read(edge["slot"])!=fn):
                    finish(9,a);return True
            if self.window_profile and getattr(s,"window_frontier",lambda *a:False)(a,finish):return True
            if a in self.deferred_targets:finish(9,a);return True
            if self.timing and a in self.instruction_stops and self.instruction_stops[a]=="rdtsc":
                try:value=clock(s,a,2)
                except ValueError as error:s.clock_fault=str(error);finish(9,a);return True
                # Model the external counter event only; execute the remaining
                # original instructions in Unicorn, with all other state intact.
                before=[u.reg_read(r) for r in ids]+[u.reg_read(X.UC_X86_REG_EFLAGS)]
                u.reg_write(ids[0],value&0xffffffff);u.reg_write(ids[2],value>>32)
                after=[u.reg_read(r) for r in ids]+[u.reg_read(X.UC_X86_REG_EFLAGS)]
                if any(before[i]!=after[i] for i in (1,3,4,5,6,7,8)):s.fault("rdtsc_state");return True
                s.modeled_rdtsc.append(a);u.reg_write(X.UC_X86_REG_EIP,a+self.rdtsc_lengths[a])
                return True
            if a in self.function_pointer_sites:
                e=self.function_pointer_sites[a];value=0 if e["register"]is None else u.reg_read(ids[("eax","ecx","edx","ebx","esp","ebp","esi","edi").index(e["register"])])
                if e["disp"] is not None:
                    cell=(value+e["disp"])&0xffffffff
                    if not P.accessible(p["regions"],cell,4,P.R):finish(9,a);return True
                    value=s.read(cell)
                if value not in self.function_pointer_targets:finish(9,a);return True
            if a in self.unresolved or a in self.exception_stops or a in self.instruction_stops:finish(9,a);return True
            if a in self.cpuid_sites and u.reg_read(ids[0])>1:finish(9,a);return True
            if a not in specs:return old_frontier(a,finish)
            name,imp=specs[a];s.service_owners.append(owner(s,name,token=hex(a)))
            sp=u.reg_read(ids[4]);ret=s.read(sp);argc=imp["stack_arguments"]
            args=list(struct.unpack("<"+"I"*argc,u.mem_read(sp+4,4*argc))) if argc else []
            row=[a,sp,ret,*(args+[0]*3)[:3],0,0];s.cpp_services.append(row);folded=False
            if name=="_stricmp" and len(s.cpp_services)>1 and s.cpp_services[-2][0]==a:
                # Same fold as the native row: quadratic sorts stay bounded, every call compared.
                s.cpp_services.pop();s.service_owners.pop();row=s.cpp_services[-1];folded=True
                row[1:5]=[(row[1]*33+sp)&0xffffffff,(row[2]*33+ret)&0xffffffff,(row[3]*33+args[0])&0xffffffff,(row[4]*33+args[1])&0xffffffff]
            if a==int(os.environ.get("PSYCHONAUTS_CPP_STOP_TOKEN","0"),0) or (name in ("_snprintf","_vsnprintf","vsprintf_s","GetFileAttributesA") and not self.engine_services) or (name in ("FindFirstFileA","FindNextFileA","FindClose","_stricmp") and not self.directory_services) or (name in("_CIsin","_CIcos","_CItan","_CIatan2")and not self.crt_trig_services) or (name=="_CIexp" and not self.crt_exp_services) or (name=="_CIpow" and not self.crt_pow_services) or name not in ("sprintf","#3","strrchr","_strlwr","LoadLibraryA","strncmp","GetTickCount","isalpha","isdigit","isspace","isalnum","iscntrl","islower","ispunct","isupper","isxdigit","toupper","__iob_func","_setjmp3","realloc","free","_CIsin","_CIcos","_CItan","_CIatan2","_CIexp","_CIpow","_stricmp","FindFirstFileA","FindNextFileA","FindClose","_snprintf","_vsnprintf","vsprintf_s","GetFileAttributesA","_decode_pointer","_onexit","__getmainargs","_aligned_malloc","_aligned_free","memset","strncpy","VirtualAlloc","VirtualFree","QueryPerformanceFrequency","QueryPerformanceCounter","_CIsqrt","_getcwd","GetModuleHandleA","GetProcAddress","GetDiskFreeSpaceA","_ismbblead","SteamAPI_Init","SteamAPI_RegisterCallback","strstr","strtok","CreateMutexA","GetLastError","LoadStringA","LoadImageA","RegisterClassExA","GetDesktopWindow"):
                finish(8,a);return True
            result=0
            if name=="_stricmp":
                from tools.contracts.directory_contract import ascii_stricmp
                try:result=ascii_stricmp(bounded_string(args[0],260),bounded_string(args[1],260))
                except ValueError:finish(8,a);return True
            elif name in ("FindFirstFileA","FindNextFileA","FindClose"):
                if name!="FindClose" and not P.accessible(p["regions"],args[1],320,P.R|P.W):s.fault("find_data_pointer");return True
                try:
                    if name=="FindFirstFileA":
                        if self.userdata_services:
                            from tools.contracts.userdata_contract import guard_enumeration
                            guard_enumeration(bounded_string(args[0],260))
                        result,error,entry=s.searches.first(bounded_string(args[0],260))
                    elif name=="FindNextFileA":result,error,entry=s.searches.next(args[0])
                    else:result,error=s.searches.close(args[0]);entry=None
                except ValueError:finish(8,a);return True
                if error is not None:u.mem_write(K.TIB+0x34,struct.pack("<I",error))
                s.directory_events.append(dict(operation=name,handle=result if name=="FindFirstFileA"else args[0],error=error,name=entry["name"]if entry else None,directory=entry["directory"]if entry else None))
                if entry is not None:
                    writes=s.searches.writes(entry)
                    for offset,raw in writes:
                        dest=args[1]+offset
                        if p["base"]<=dest< p["base"]+p["size"]:s.image_write_bytes.update(range(dest,dest+len(raw)))
                    if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                    for offset,raw in writes:u.mem_write(args[1]+offset,raw)
            elif name=="GetFileAttributesA":
                import pathlib
                name_bytes=bounded_string(args[0],260);cwd=bounded_string(J.CRT+0x600,260)
                if self.path_services:
                    from tools.contracts.directory_contract import normalize
                    try:name_bytes=cwd+b"\\"+normalize(name_bytes,cwd).encode('ascii')
                    except ValueError:finish(8,a);return True
                prefix=cwd+b"\\"
                if not name_bytes.lower().startswith(prefix.lower()):finish(8,a);return True
                leaf=name_bytes[len(prefix):]
                if not leaf or leaf in (b".",b"..") or any(b in leaf for b in b"/:\\*?") or any(b<32 or b>=128 for b in leaf):finish(8,a);return True
                if self.userdata_services:
                    from tools.contracts.userdata_contract import resolve
                    _,exists=resolve(name_bytes)
                    if exists:
                        result=0x20
                        row[6:8]=[result,sp+8];u.reg_write(ids[0],result);u.reg_write(ids[4],sp+8);u.reg_write(X.UC_X86_REG_EIP,ret)
                        return True
                root=pathlib.Path(os.environ.get("PSYCHONAUTS_GAME_ROOT","game"))
                try:matches=[x for x in root.iterdir()if x.name.lower()==leaf.decode().lower()]
                except OSError:finish(8,a);return True
                if matches:finish(8,a);return True
                u.mem_write(K.TIB+0x34,struct.pack("<I",2));result=0xffffffff
                s.file_events.append(dict(operation="attributes",name=leaf.decode(),exists=False,error=2))
            elif name=="sprintf":
                # Same formatter as the bounded family; output is limited to its 64 KiB budget.
                from tools.contracts.legacy_snprintf import render,Unsupported
                if not self.engine_services:finish(8,a);return True
                cursor=sp+12
                def next_argument():
                    nonlocal cursor
                    if cursor>0xfffffffb or not P.accessible(p["regions"],cursor,4,P.R):raise ValueError("format argument span")
                    value=s.read(cursor);cursor+=4;return value
                def next_byte(address):
                    if address>0xffffffff or not P.accessible(p["regions"],address,1,P.R):raise ValueError("format string span")
                    return u.mem_read(address,1)[0]
                try:
                    raw=render(bounded_string(args[1],1024),next_argument,next_byte);emitted=raw+b"\0"
                    if len(raw)>=65536:raise Unsupported("output budget")
                    if not P.accessible(p["regions"],args[0],len(emitted),P.R|P.W):raise ValueError("format destination span")
                    if p["base"]<=args[0]<p["base"]+p["size"]:
                        s.image_write_bytes.update(range(args[0],args[0]+len(emitted)))
                        if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                    u.mem_write(args[0],emitted);result=len(raw)
                except Unsupported:finish(8,a);return True
                except ValueError:s.fault("snprintf_pointer");return True
            elif name in ("_snprintf","_vsnprintf","vsprintf_s"):
                from tools.contracts.legacy_snprintf import render,bounded,secure,Unsupported
                cursor=sp+16 if name=="_snprintf" else args[3]
                def format_argument():
                    nonlocal cursor
                    if cursor>0xfffffffb or not P.accessible(p["regions"],cursor,4,P.R):raise ValueError("format argument span")
                    value=s.read(cursor);cursor+=4;return value
                def format_byte(address):
                    if address>0xffffffff or not P.accessible(p["regions"],address,1,P.R):raise ValueError("format string span")
                    return u.mem_read(address,1)[0]
                try:
                    if args[1]>65536:raise Unsupported("count")
                    raw=render(bounded_string(args[2],1024),format_argument,format_byte)
                    result,emitted=secure(raw,args[1]) if name=="vsprintf_s" else bounded(raw,args[1],query=args[0]==0 and args[1]==0);result&=0xffffffff
                    if emitted:
                        if not P.accessible(p["regions"],args[0],len(emitted),P.R|P.W):raise ValueError("format destination span")
                        if p["base"]<=args[0]<p["base"]+p["size"]:
                            s.image_write_bytes.update(range(args[0],args[0]+len(emitted)))
                            if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                        u.mem_write(args[0],emitted)
                    if name!="vsprintf_s" and len(raw)>=args[1] and not(args[0]==0 and args[1]==0):u.mem_write(J.CRT+0xf80,struct.pack("<I",34))
                except Unsupported:finish(8,a);return True
                except ValueError:s.fault("snprintf_pointer");return True
            elif name=="GetDesktopWindow":
                profile=[s.read(J.CRT+0xb00+4*i)for i in range(5)]
                if not self.timing or profile[0]!=0x44534b31 or profile[1:3]!=[0,0] or not all(0<x<=16384 for x in profile[3:]):
                    finish(8,a);return True
                if s.desktop is None:s.desktop=dict(handle=0x0f070100,bounds=profile[1:])
                if s.desktop["bounds"]!=profile[1:]:finish(8,a);return True
                result=s.desktop["handle"]
            elif name=="RegisterClassExA":
                if not P.accessible(p["regions"],args[0],48,P.R):
                    s.fault("window_class_pointer");return True
                definition=list(struct.unpack("<12I",u.mem_read(args[0],48)))
                size,style,proc,extra_class,extra_window,instance,icon,cursor,brush,menu,classname,small=definition
                if (size,style,extra_class,extra_window,instance,cursor,brush,menu)!=(48,0x40,0,0,p["base"],0,0,0):
                    finish(8,a);return True
                if not P.accessible(p["regions"],proc,1,P.R|P.X):
                    s.fault("window_class_procedure");return True
                if not s.icon_wire or s.icon_wire[0]!=1 or s.icon_wire[1032]!=1 or icon!=s.icon_wire[1] or small!=s.icon_wire[1033]:
                    finish(8,a);return True
                name_bytes=bounded_string(classname,256)
                if not name_bytes or any(b>=128 for b in name_bytes):finish(8,a);return True
                if s.class_wire[0]:
                    existing=struct.pack("<64I",*s.class_wire[16:]).split(bytes(1))[0]
                    if existing!=name_bytes:finish(8,a);return True
                    result=0;u.mem_write(K.TIB+0x34,struct.pack("<I",1410))
                else:
                    result=0xc001
                    s.class_wire[:16]=[1,result,*definition,len(name_bytes),0]
                    s.class_wire[16:]=struct.unpack("<64I",name_bytes+bytes(256-len(name_bytes)))
                # Registration retains the live original WNDPROC. Windows does
                # not invoke it merely to register/unregister this class.
            elif name=="LoadImageA":
                dimension=32 if args[1]==142 else 16 if args[1]==143 else 0
                icon_slot=0 if not s.icon_wire[0] else 1 if not s.icon_wire[1032] else 2
                if not dimension or args!=[p["base"],args[1],1,dimension,dimension,0x40] or icon_slot==2:
                    finish(8,a);return True
                # Independent resource-tree/struct decoding. A real owned icon
                # object is created only after validating and decoding its bitmap.
                import pefile
                from tools.validation import validate_real_function as R
                pe=pefile.PE(data=R.verify_input())
                try:
                    def resource(typ,identifier):
                        root=next(e for e in pe.DIRECTORY_ENTRY_RESOURCE.entries if e.id==typ)
                        entry=next(e for e in root.directory.entries if e.id==identifier)
                        lang=next(e for e in entry.directory.entries if e.id==1033)
                        return bytes(u.mem_read(p["base"]+lang.data.struct.OffsetToData,lang.data.struct.Size))
                    group=resource(14,args[1])
                    if len(group)!=20 or struct.unpack_from("<HHH",group)!=(0,1,1):
                        raise ValueError("icon_group_format")
                    width,height,colors,reserved,planes,bits,nbytes,resource_id=struct.unpack_from("<BBBBHHIH",group,6)
                    raw=resource(3,resource_id)
                    header=struct.unpack_from("<IiiHHIIiiII",raw)
                    color_bytes=dimension*dimension*3
                    if (width,height,colors,reserved,planes,bits)!=(dimension,dimension,0,0,1,24) or len(raw)!=nbytes or len(raw)!=40+color_bytes+4*dimension or header!=(40,dimension,2*dimension,1,24,0,color_bytes,0,0,0,0):
                        raise ValueError("icon_bitmap_format")
                    rgba=bytearray()
                    for y in range(dimension):
                        source_row=dimension-1-y
                        for x in range(dimension):
                            b,g,r=raw[40+source_row*dimension*3+x*3:43+source_row*dimension*3+x*3]
                            alpha=0 if raw[40+color_bytes+source_row*4+x//8]&(0x80>>(x&7)) else 255
                            rgba.extend((r,g,b,alpha))
                finally:pe.close()
                result=0x0f060100+16*icon_slot # opaque handle for an actual decoded object
                offset=1032*icon_slot
                s.icon_wire[offset:offset+8]=[1,result,p["base"],args[1],dimension,dimension,dimension//2,dimension//2]
                s.icon_wire[offset+8:offset+8+len(rgba)//4]=struct.unpack("<%dI"%(len(rgba)//4),rgba)
                # LastError on successful LoadImage is not specified. This
                # portable provider preserves it; failure is still unsupported.
            elif name=="LoadStringA":
                module,identifier,dest,capacity=args
                if module!=p["base"] or identifier not in (109,110,111) or not 1<=capacity<=4096:
                    finish(8,a);return True
                # Independent pefile tree/UTF-16 decoding, not the native parser.
                import pefile
                from tools.validation import validate_real_function as R
                pe=pefile.PE(data=R.verify_input())
                try:
                    typ=next(e for e in pe.DIRECTORY_ENTRY_RESOURCE.entries if e.id==6)
                    block=next(e for e in typ.directory.entries if e.id==(identifier>>4)+1)
                    lang=next(e for e in block.directory.entries if e.id==1033)
                    data=bytes(u.mem_read(p["base"]+lang.data.struct.OffsetToData,lang.data.struct.Size))
                finally:pe.close()
                off=0
                for index in range(16):
                    length=struct.unpack_from("<H",data,off)[0];off+=2
                    text=data[off:off+2*length].decode("utf-16-le");off+=2*length
                    if index==identifier&15:break
                if any(ord(char)>=128 for char in text):finish(8,a);return True
                result=min(len(text),capacity-1);raw=text[:result].encode("ascii")+bytes(1)
                if not P.accessible(p["regions"],dest,len(raw),P.R|P.W):
                    s.fault("loadstring_pointer");return True
                u.mem_write(dest,raw)
                if p["base"]<=dest<p["base"]+p["size"]:s.image_write_bytes.update(range(dest,dest+len(raw)))
                if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
            elif name=="CreateMutexA":
                if args[0]:finish(8,a);return True
                name_bytes=bounded_string(args[2]) if args[2] else None
                if name_bytes is not None:
                    if name_bytes.startswith(b"Local"+bytes([92])):name_bytes=name_bytes[6:]
                    rest=name_bytes[7:] if name_bytes.startswith(b"Global"+bytes([92])) else name_bytes
                    if not rest or bytes([92]) in rest:
                        u.mem_write(K.TIB+0x34,struct.pack("<I",123));result=0
                        row[6:8]=[result,sp+16];u.reg_write(ids[0],result);u.reg_write(ids[4],sp+16);u.reg_write(X.UC_X86_REG_EIP,ret);return True
                obj=next((obj for obj in s.mutex_objects if name_bytes is not None and obj["name"]==name_bytes),None)
                existed=obj is not None
                if obj is None:
                    if len(s.mutex_objects)>=16:finish(8,a);return True
                    obj=dict(name=name_bytes,owner=s.read(K.TIB+0x24) if args[1] else 0,count=int(bool(args[1])),references=0)
                    s.mutex_objects.append(obj)
                if len(s.mutex_handles)>=32:finish(8,a);return True
                result=0x0F050400+16*len(s.mutex_handles);s.mutex_handles[result]=obj;obj["references"]+=1
                u.mem_write(K.TIB+0x34,struct.pack("<I",183 if existed else 0))
            elif name=="GetLastError":result=s.read(K.TIB+0x34)
            elif name=="strtok":
                cursor=args[0] or s.strtok_next
                delimiters=set(bounded_string(args[1]))
                if not cursor:result=0
                else:
                    text=bounded_string(cursor,4096)
                    if not P.accessible(p["regions"],cursor,len(text)+1,P.R|P.W):s.fault("strtok_readonly_buffer");return True
                    first=0
                    while first<len(text) and text[first] in delimiters:first+=1
                    if first==len(text):result=0;s.strtok_next=cursor+len(text)
                    else:
                        last=first
                        while last<len(text) and text[last] not in delimiters:last+=1
                        result=cursor+first;s.strtok_next=cursor+last+(last<len(text))
                        if last<len(text):u.mem_write(cursor+last,b"\0")
            elif name=="strstr":
                haystack=bounded_string(args[0]);needle=bounded_string(args[1]);index=haystack.find(needle)
                result=args[0]+index if index>=0 else 0
            elif name=="SteamAPI_RegisterCallback":
                # Verified owned DLL registration after its real no-client Init
                # failure: record local callback ownership, no client or event.
                if self.steam_profile!="client-unavailable" or [s.read(J.CRT+0x760+4*i)for i in range(4)]!=[0x53544D30,2,0,0]:
                    finish(8,a);return True
                callback,identifier=args;registry=J.CRT+0xe00;count=s.read(registry)
                if callback%4 or not P.accessible(p["regions"],callback,12,P.R|P.W) or count>=32:
                    finish(8,a);return True
                if any(s.read(registry+4+8*i)==callback for i in range(count)):
                    finish(8,a);return True # duplicate registration is outside this bounded provider
                flags=u.mem_read(callback+4,1)[0]
                u.mem_write(callback+4,bytes([flags|1]));u.mem_write(callback+8,struct.pack("<I",identifier))
                u.mem_write(registry+4+count*8,struct.pack("<II",callback,identifier));u.mem_write(registry,struct.pack("<I",count+1))
                u.mem_write(K.TIB+0x34,bytes(4));result=0 # void ABI; no success value is claimed
            elif name=="SteamAPI_Init":
                profile=[s.read(J.CRT+0x760+4*i)for i in range(4)]
                if self.steam_profile!="client-unavailable" or profile!=[0x53544D30,2,0,0]:
                    finish(8,a);return True
                if bounded_string(J.CRT+0x600)!=b"C:\\Psychonauts":
                    finish(8,a);return True
                # Independent DLL execution establishes this failure-only
                # contract. No client/session/ownership capability is supplied.
                u.mem_write(K.TIB+0x34,struct.pack("<I",126));result=0
            elif name=="_ismbblead":
                if not self.continue_crt or not 0<=args[0]<128:finish(8,a);return True
                result=0 # ASCII cannot be a lead byte in the supported profile.
            elif name=="GetDiskFreeSpaceA":
                # NULL: the root of the current directory (runtime/guest/cpp_startup_fixture.h).
                try:root=bounded_string(args[0]).upper() if args[0] else bounded_string(J.CRT+0x600).upper()[:3]
                except ValueError as exc:s.fault(str(exc));return True
                values=[s.read(J.CRT+0x740+4*i) for i in range(4)]
                if not self.timing or root!=b"C:\\" or not values[0] or not values[1] or values[2]>values[3] or not values[3]:
                    finish(8,a);return True
                if any(not P.accessible(p["regions"],a,4,P.R|P.W) for a in args[1:]):
                    s.fault("disk_geometry_pointer");return True
                for pointer,value in zip(args[1:],values):
                    u.mem_write(pointer,struct.pack("<I",value))
                    if p["base"]<=pointer<p["base"]+p["size"]:s.image_write_bytes.update(range(pointer,pointer+4))
                if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                result=1
            elif name=="GetProcAddress" and args[0]==0x0f030000:
                from tools.contracts.guest_openal import token as openal_token
                try:result=openal_token(bounded_string(args[1]))
                except ValueError as exc:s.fault(str(exc));return True
                if result is None:finish(8,a);return True
            elif name=="GetProcAddress":
                if not self.timing or s.read(J.CRT+0x720)!=1:finish(8,a);return True
                try:export=bounded_string(args[1])
                except ValueError as exc:s.fault(str(exc));return True
                if args[0]!=0x0F020000 or export not in (b"IsTransgaming",b"TGGetOS"):
                    finish(8,a);return True
                # An explicit native-Windows profile has no TransGaming export.
                # Unknown exports do not share this absence contract.
                u.mem_write(K.TIB+0x34,struct.pack("<I",127));result=0
            elif name=="GetModuleHandleA":
                if not self.timing or s.read(J.CRT+0x720)!=1:finish(8,a);return True
                try:module=bounded_string(args[0]).lower() if args[0] else None
                except ValueError as exc:s.fault(str(exc));return True
                if module is None:result=p["base"]
                elif module==b"ntdll.dll":result=0x0F020000
                else:finish(8,a);return True
            elif name=="_getcwd":
                if not self.timing or args!=[0,0]:finish(8,a);return True
                try:
                    path=bounded_string(J.CRT+0x600)
                    if len(path)<3 or path[1:3]!=b":\\":raise ValueError("cwd_profile")
                    block,cls,result=raw_alloc(s,len(path)+1)
                except ValueError as exc:s.fault(str(exc));return True
                u.mem_write(result,path+b"\0");s.plain_allocations[result]=(block,cls,len(path)+1)
            elif name in("_CIsin","_CIcos","_CItan"):
                from tools.contracts.crt_trig_contract import reference
                top=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7
                try:value=reference({'_CIsin':'sin','_CIcos':'cos','_CItan':'tan'}[name],u.reg_read(getattr(X,'UC_X86_REG_FP'+str(top))),u.reg_read(X.UC_X86_REG_FPCW),general=self.plan.get('expanded_startup') is True)
                except ValueError:
                    from tools.contracts.crt_projection_math import reference as projection_reference
                    try:value=projection_reference('tan',u.reg_read(getattr(X,'UC_X86_REG_FP'+str(top))),u.reg_read(X.UC_X86_REG_FPCW))if name=='_CItan'else None
                    except ValueError:finish(8,a);return True
                    if value is None:finish(8,a);return True
                u.reg_write(getattr(X,'UC_X86_REG_FP'+str(top)),value)
                tag=1 if value[0]==0 and value[1]&0x7fff==0 else 0
                tags=u.reg_read(X.UC_X86_REG_FPTAG);u.reg_write(X.UC_X86_REG_FPTAG,(tags&~(3<<(2*top)))|(tag<<(2*top)))
                result=0
            elif name=="_CIatan2":
                from tools.contracts.crt_atan2_contract import reference
                top=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7;second=(top+1)&7
                try:value=reference(u.reg_read(getattr(X,'UC_X86_REG_FP'+str(second))),u.reg_read(getattr(X,'UC_X86_REG_FP'+str(top))),u.reg_read(X.UC_X86_REG_FPCW))
                except ValueError:finish(8,a);return True
                u.reg_write(getattr(X,'UC_X86_REG_FP'+str(second)),value)
                tag=1 if value[0]==0 and value[1]&0x7fff==0 else 0
                tags=u.reg_read(X.UC_X86_REG_FPTAG);u.reg_write(X.UC_X86_REG_FPTAG,(tags&~(3<<(2*second)))|(tag<<(2*second)))
                # Same captured one-pop x87 convention as _CIpow, result in ST(1).
                row[6:8]=[0,sp+4]
                u.reg_write(X.UC_X86_REG_EIP,s.symbols['crt_pow_one_reference']);return True
            elif name=="_CIexp":
                from tools.contracts.crt_exp_contract import reference
                top=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7
                try:value=reference(u.reg_read(getattr(X,'UC_X86_REG_FP'+str(top))),u.reg_read(X.UC_X86_REG_FPCW))
                except ValueError:finish(8,a);return True
                u.reg_write(getattr(X,'UC_X86_REG_FP'+str(top)),value)
                result=0
            elif name=="_CIpow":
                from tools.contracts.crt_pow_contract import admitted
                top=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7
                exponent=u.reg_read(getattr(X,'UC_X86_REG_FP'+str(top)))
                base=u.reg_read(getattr(X,'UC_X86_REG_FP'+str((top+1)&7)))
                if not admitted(exponent,base,u.reg_read(X.UC_X86_REG_FPCW)):
                    if not self.crt_pow_hemisphere:finish(8,a);return True
                    from tools.contracts.crt_pow_hemisphere import reference
                    try:value=reference(exponent,base,u.reg_read(X.UC_X86_REG_FPCW))
                    except ValueError:finish(8,a);return True
                    u.reg_write(getattr(X,'UC_X86_REG_FP'+str((top+1)&7)),value)
                row[6:8]=[0,sp+4]
                # Execute the independently captured one-pop x87 convention.
                # Non-identity results have already been placed in ST(1).
                u.reg_write(X.UC_X86_REG_EIP,s.symbols['crt_pow_one_reference']);return True
            elif name=="_CIsqrt":
                # Admit the original1.0 domain and independently captured projection
                # inputs. Actual x86 FSQRT remains the independent oracle.
                top=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7
                mant,exponent=u.reg_read(getattr(X,"UC_X86_REG_FP"+str(top)))
                if not self.timing:finish(8,a);return True
                from tools.contracts.crt_sqrt import admitted as sqrt_admitted
                if self.plan.get("expanded_startup") is True and sqrt_admitted(mant,exponent,u.reg_read(X.UC_X86_REG_FPCW)):pass
                elif (mant,exponent)!=(0x8000000000000000,0x3fff):
                    if not self.crt_trig_services:finish(8,a);return True
                    from tools.contracts.crt_projection_math import reference
                    try:reference('sqrt',(mant,exponent),u.reg_read(X.UC_X86_REG_FPCW))
                    except ValueError:finish(8,a);return True
                row[6:8]=[0,sp+4]
                u.reg_write(X.UC_X86_REG_EIP,s.symbols["crt_sqrt_reference"])
                return True
            elif name in ("QueryPerformanceFrequency","QueryPerformanceCounter"):
                dest=args[0]
                if not P.accessible(p["regions"],dest,8,P.R|P.W):
                    s.fault("performance_counter_pointer");return True
                if self.timing:
                    from tools.contracts import guest_timing as GT
                    try:
                        d=GT.read(u)
                        value=d["qpc_hz"] if name=="QueryPerformanceFrequency" else clock(s,ret-6,1)
                    except ValueError:finish(8,a);return True
                    if name=="QueryPerformanceCounter":s.counter_reads+=1
                elif name=="QueryPerformanceFrequency":value=1_000_000_000
                else:
                    if s.counter_reads:finish(8,a);return True
                    value=s.read(J.CRT+0x300)|(s.read(J.CRT+0x304)<<32)
                    s.counter_reads+=1
                u.mem_write(dest,struct.pack("<Q",value))
                if p["base"]<=dest and dest+8<=p["base"]+p["size"]:
                    s.image_write_bytes.update(range(dest,dest+8))
                    if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                result=1
            elif name=="VirtualFree":
                if args[:3] == [0, 0, 0x8000]:
                    u.mem_write(K.TIB+0x34, struct.pack("<I", 487))
                    result = 0
                else:
                    # MEM_DECOMMIT of fully committed, page-aligned pages in one reservation only.
                    kept=decommit_ranges(s.virtual_commits,s.virtual_reservations,args[0],args[1],args[2])
                    if kept is None:finish(8,a);return True
                    u.mem_write(args[0],bytes(args[1]));u.mem_protect(args[0],args[1],0);s.virtual_commits[:]=kept
                    commit_regions(p["regions"],s.virtual_commits)
                    result=1
            elif name=="VirtualAlloc":
                if args[0] and args[2:]==[0x1000,4]:
                    # MEM_COMMIT|PAGE_READWRITE inside an earlier reservation.
                    base=args[0]&~0xfff;end=(args[0]+args[1]+0xfff)&~0xfff
                    if not args[1] or not any(r<=base and end<=r+n for r,n in s.virtual_reservations) or len(s.virtual_commits)==64:
                        finish(8,a);return True
                    u.mem_protect(base,end-base,3);s.virtual_commits.append((base,end-base))
                    commit_regions(p["regions"],s.virtual_commits)
                    result=base
                    row[6:8]=[result,sp+20];u.reg_write(ids[0],result);u.reg_write(ids[4],sp+20);u.reg_write(X.UC_X86_REG_EIP,ret)
                    return True
                # Single reserve-only startup request. No pages are committed,
                # and no guest reads/writes are authorized by this reservation.
                if args[0] or not 0<args[1]<=0x700000 or args[2:]!=[0x2000,4]:
                    finish(8,a);return True
                result=(s.virtual_next+0xffff)&~0xffff
                size=(args[1]+0xfff)&~0xfff
                if len(s.virtual_reservations)>=16 or result+size>0x08800000:
                    finish(8,a);return True
                if any(r["address"]<result+size and result<r["address"]+r["size"] for r in p["regions"]):
                    s.fault("virtual_reservation_overlap");return True
                u.mem_map(result,size,0);s.virtual_reservations.append((result,size));s.virtual_next=result+size
                if s.virtual_reservation is None:s.virtual_reservation=(result,size)
            elif name=="_decode_pointer":
                if ret!=0x6ED1F0:s.fault("decode_frame");return True
                result=args[0]^s.read(J.CRT+16)
            elif name=="_onexit":
                count=s.read(J.CRT+0x100)
                if ret!=0x6ED202 or count>=self.exit_capacity or not P.accessible(p["regions"],args[0],1,P.X):s.fault("onexit_frame");return True
                u.mem_write(J.CRT+0x104+4*count,struct.pack("<I",args[0]))
                u.mem_write(J.CRT+0x100,struct.pack("<I",count+1));result=args[0]
            elif name=="strncpy":
                dest,src,size=args
                if size>0x100000 or (size and not P.accessible(p["regions"],dest,size,P.R|P.W)):
                    s.fault("strncpy_profile");return True
                copied=bytearray()
                for i in range(size):
                    if not P.accessible(p["regions"],src+i,1,P.R):s.fault("strncpy_source");return True
                    value=u.mem_read(src+i,1)[0]
                    if not value:break
                    copied.append(value)
                copied.extend(bytes(size-len(copied)))
                if p["base"]<=dest and dest+size<=p["base"]+p["size"]:
                    s.image_write_bytes.update(range(dest,dest+size))
                    if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                if size:u.mem_write(dest,bytes(copied))
                result=dest
            elif name=="memset":
                dest,fill,size=args
                if size>0x100000 or (size and not P.accessible(p["regions"],dest,size,P.R|P.W)):
                    s.fault("memset_profile");return True
                if p["base"]<=dest and dest+size<=p["base"]+p["size"]:
                    s.image_write_bytes.update(range(dest,dest+size))
                    if len(s.image_write_bytes)>self.image_write_budget:s.fault("image_write_budget");return True
                if size:u.mem_write(dest,bytes([fill&255])*size)
                result=dest
            elif name in CTYPE.NAMES:
                result=CTYPE.result(name,args[0])
                if result is None:finish(8,a);return True
            elif name=="#3":
                # AudioDrv.dll RetrieveISACTRenderInterface: no interface, which the game branches on.
                from tools.contracts.guest_openal import CONTEXT as OPENAL_CONTEXT
                if imp["dll"].lower()!="audiodrv.dll" or list(struct.unpack("<2I",u.mem_read(sp+4,8)))!=[OPENAL_CONTEXT,0x100]:finish(8,a);return True
                result=0
            elif name=="LoadLibraryA":
                # Audio is deferred: OpenAL loads as a silent device; see tools/contracts/guest_openal.py.
                from tools.contracts.guest_openal import MODULE as OPENAL_MODULE
                try:module=bounded_string(args[0])
                except ValueError as exc:s.fault(str(exc));return True
                if module!=b"OpenAL32.dll":finish(8,a);return True
                result=OPENAL_MODULE
            elif name=="strncmp":
                from tools.contracts.crt_strncmp import compare
                try:result=compare(args[0],args[1],args[2],lambda address,n:bytes(u.mem_read(address,n)),lambda address,n,flags:P.accessible(p["regions"],address,n,flags))
                except ValueError:finish(8,a);return True
            elif name=="GetTickCount":
                from tools.contracts import guest_timing as GT
                if not self.timing:finish(8,a);return True
                try:result=GT.tick_ms(GT.read(u),s.timing_index)
                except ValueError:finish(8,a);return True
            elif name=="_strlwr":
                # Default "C" locale only: ASCII folding, nothing written unless the whole string is proven.
                text=bytearray()
                for i in range(65536):
                    cell=args[0]+i
                    if cell>0xffffffff or not P.accessible(p["regions"],cell,1,P.R|P.W) or p["base"]<=cell<p["base"]+p["size"]:finish(8,a);return True
                    value=u.mem_read(cell,1)[0]
                    if value>=0x80:finish(8,a);return True
                    if not value:break
                    text.append(value+32 if 65<=value<=90 else value)
                else:
                    finish(8,a);return True
                u.mem_write(args[0],bytes(text));result=args[0]
            elif name=="strrchr":
                needle=args[1]&255;result=0
                for i in range(65536):
                    cell=args[0]+i
                    if cell>0xffffffff or not P.accessible(p["regions"],cell,1,P.R):finish(8,a);return True
                    value=u.mem_read(cell,1)[0]
                    if value==needle:result=cell
                    if not value:break
                else:
                    finish(8,a);return True
            elif name=="__iob_func":
                # Opaque zeroed FILE[20]; any stdio operation on it remains a guarded stop.
                if not hasattr(s,"iob"):
                    try:s.iob=raw_alloc(s,640)[2]
                    except ValueError as exc:s.fault(str(exc));return True
                result=s.iob
            elif name=="_setjmp3":
                # First return only; any later longjmp import stays a guarded stop.
                buffer,count=args
                if count or not P.accessible(p["regions"],buffer,40,P.R|P.W):finish(8,a);return True
                registration=s.read(K.TIB)
                try_level=0xffffffff if registration==0xffffffff else s.read(registration+12)
                u.mem_write(buffer,struct.pack("<10I",u.reg_read(ids[5]),u.reg_read(ids[3]),u.reg_read(ids[7]),u.reg_read(ids[6]),sp,ret,registration,try_level,0x56433230,0))
                result=0
            elif name=="realloc":
                ptr,size=args
                if size>0x100000 or not(ptr or size):finish(8,a);return True
                try:
                    if not size:raw_release(ptr);result=0
                    else:
                        block,cls,result=raw_alloc(s,size)
                        if ptr:
                            if not P.accessible(p["regions"],ptr-16,16,P.R)or s.read(ptr-8)!=0x53483248:raise ValueError("realloc_pointer")
                            u.mem_write(result,bytes(u.mem_read(ptr,min(s.read(ptr-12),size))));raw_release(ptr)
                except ValueError as exc:s.fault(str(exc));return True
            elif name=="free":
                result=0
                if args[0]:
                    try:raw_release(args[0])
                    except ValueError as exc:s.fault(str(exc));return True
                    s.plain_allocations.pop(args[0],None)
            elif name=="_aligned_malloc":
                size,alignment=args
                if not 0<size<=0x100000 or not 4<=alignment<=4096 or alignment&(alignment-1):
                    s.fault("aligned_allocation_profile");return True
                requested=size+alignment+4
                try:block,cls,raw=raw_alloc(s,requested)
                except ValueError as exc:s.fault(str(exc));return True
                result=(raw+4+alignment-1)&-alignment
                u.mem_write(result-4,struct.pack("<I",raw))
                s.allocations[result]=(block,cls,requested)
            elif name=="_aligned_free":
                ptr=args[0]
                if ptr:
                    if ptr not in s.allocations:s.fault("unknown_aligned_pointer");return True
                    block,cls,requested=s.allocations.pop(ptr)
                    raw_release(block+16)
            else:
                if ret!=0x6ED46B or args!=[0x795DE4,0x795DEC,0x795DE8,0,0x795DF8] or s.read(args[4])!=0:
                    s.fault("mainargs_profile");return True
                # Independently construct typed, NULL-terminated guest vectors.
                u.mem_write(J.CRT+0x200,struct.pack("<II",J.CRT+0x220,0))
                u.mem_write(J.CRT+0x210,struct.pack("<I",0))
                u.mem_write(J.CRT+0x220,b"Psychonauts.exe\0")
                for pointer,value in zip(args[:3],(1,J.CRT+0x200,J.CRT+0x210)):
                    u.mem_write(pointer,struct.pack("<I",value))
            returned_sp=sp+(12 if name in ("FindFirstFileA","FindNextFileA") else 8 if name=="FindClose" else 8 if name=="RegisterClassExA" else 28 if name=="LoadImageA" else 20 if name=="LoadStringA" else 16 if name=="CreateMutexA" else 24 if name=="GetDiskFreeSpaceA" else 20 if name=="VirtualAlloc" else 16 if name=="VirtualFree" else 12 if name=="GetProcAddress" else 8 if name in ("LoadLibraryA","QueryPerformanceFrequency","QueryPerformanceCounter","GetModuleHandleA","GetFileAttributesA") else 4)
            row[6:8]=[((row[6]*33+result)&0xffffffff)if folded else result,returned_sp]
            u.reg_write(ids[0],result);u.reg_write(ids[4],returned_sp);u.reg_write(X.UC_X86_REG_EIP,ret)
            return True
        ref.frontier_hook=MethodType(frontier,ref)
        def snapshot(s):
            snap=old_snapshot()
            # old base_wire is captured in C14's code; reconstruct the full live
            # C++ events directly with the unchanged ReferenceWalker wire method.
            snap["cpp_wire"]=O.ReferenceWalker.wire(s)
            snap["heap_used"]=s.heap_high
            snap["fp_top"]=(u.reg_read(X.UC_X86_REG_FPSW)>>11)&7
            snap["image_write_bytes"]=len(s.image_write_bytes)
            snap["timing_events_consumed"]=s.timing_index
            snap["modeled_rdtsc"]=list(s.modeled_rdtsc)
            if not getattr(s,"virtual_commit_rows",False) and s.virtual_commits:
                # Same hash as the native writer: committed pages are outside the compared image.
                s.virtual_commit_rows=True
                for base,size in s.virtual_commits:
                    h=2166136261
                    for byte in bytes(u.mem_read(base,size)):h=((h^byte)*16777619)&0xffffffff
                    s.cpp_services.append([0xfffffff0,base,size,h,0,0,0,0])
            snap["cpp_services"]=s.cpp_services
            snap["service_owners"]=s.service_owners
            snap["function_counts"]=s.function_counts
            snap["icon_wire"]=list(s.icon_wire)
            snap["class_wire"]=list(s.class_wire)
            return snap
        ref.snapshot=MethodType(snapshot,ref)
        if self.window_profile:
            from tools.contracts.window_contract import extend
            extend(self,ref,u,ids,p)
        return ref
    def oracle(self,code,instructions,vector,case,index):
        import capstone as CS
        self.cpuid_sites={i.address for a,seq in instructions.items() if a not in self.base_addresses for i in seq if i.mnemonic=="cpuid"}
        self.rdtsc_lengths={i.address:i.size for seq in instructions.values() for i in seq if i.mnemonic=="rdtsc"}
        self.instructions=instructions
        self.com_indirect_sites={i.address:(('eax','ecx','edx','ebx','esp','ebp','esi','edi').index(i.op_str),i.size)for seq in instructions.values()for i in seq if i.address in self.unresolved and i.mnemonic=='call'and i.size==2 and i.op_str in('eax','ecx','edx','ebx','esi','edi')}
        o=super().oracle(code,instructions,vector,case,index)
        if "error" not in o:
            o["requested_stop"]=int(os.environ.get("PSYCHONAUTS_CPP_STOP_TOKEN","0"),0)
            # Actual entry and RET instruction observations, independent of generated trace hooks.
            hits=Counter(o["trace"].counts) if hasattr(o["trace"],"counts") else Counter(o["trace"])
            for a,ins in instructions.items():
                o["function_counts"][a][1]=sum(hits[i.address] for i in ins if i.mnemonic=="ret")
            # Ignore only base CFG block events for auto functions, matching native instrumentation.
            base_sites=L.block_sites({a:s for a,s in instructions.items() if a in self.base_addresses})
            o["blocks"]=[a for a in o["blocks"] if a in base_sites]
            self.execution_summary={"executed":sum(bool(v[0]) for v in o["function_counts"].values()),
                "returned":sum(bool(v[1]) for v in o["function_counts"].values()),
                "executed_addresses":[hex(a) for a,v in o["function_counts"].items() if v[0]],
                "returned_addresses":[hex(a) for a,v in o["function_counts"].items() if v[1]],
                 "callbacks_completed":o["cpp_wire"][9],"stop":o["stop"][:2],
                "cpp_walker_returned":bool(o["cpp_wire"][6]),
                "all_callbacks_returned":o["cpp_wire"][9]==1648 and bool(o["cpp_wire"][6]),
                "crt_return_reached":0x6ED53D in hits,
                "crt_state":self.last_reference.read(L.STATE),
                "startup_lock":hex(self.last_reference.read(L.LOCK_WORD)),
                "application_wrapper_executed":0x465FC0 in hits,
                "application_call_executed":0x6ED5BB in hits,
                "instructions_observed":len(set(o["trace"])),"instructions_executed":len(o["trace"]),
                "runtime_blocked":o["stop"][0]!=10,
                "batch_completed":o["cpp_wire"][9]==len(self.plan["callbacks"]) and (o["stop"][0]==10 or bool(o["cpp_wire"][6])),
                 "image_write_bytes":o["image_write_bytes"],"base_block_events":len(o["blocks"]),
                "fp_top":o["fp_top"],
                "executed_fp_operations":dict(Counter(i.mnemonic for seq in instructions.values() for i in seq if i.address in hits and i.mnemonic.startswith("f"))),
                "executed_sse_registers":sorted({i.reg_name(op.reg) for seq in instructions.values() for i in seq if i.address in hits for op in i.operands if op.type==CS.x86.X86_OP_REG and i.reg_name(op.reg).startswith("xmm")}),
                "heap_used":o["heap_used"],"exit_registrations":self.last_reference.read(J.CRT+0x100)}
            if o["stop"][0]==9:
                self.execution_summary["blocker"]={"category":"unsupported_instruction" if o["stop"][1] in self.instruction_stops else "unsupported_exception_entry" if o["stop"][1] in self.exception_stops else "unresolved_target","address":hex(o["stop"][1]),**({"mnemonic":self.instruction_stops[o["stop"][1]]} if o["stop"][1] in self.instruction_stops else {})}
            if getattr(self.last_reference,"com_blocker",None):self.execution_summary["blocker"].update(self.last_reference.com_blocker)
            if getattr(self.last_reference,"clock_fault",None):self.execution_summary["blocker"].update(category="external_input_exhausted",service="clock",reason=self.last_reference.clock_fault)
            if o["stop"][0]==8:
                imp=next((dict(name=name,**i) for name,i in self.imports.items() if int(i["token"],16)==o["stop"][1]),None)
                self.execution_summary["blocker"]={"category":"unresolved_import",**imp,"return_address":hex(self.last_reference.read(o["state"][4])),
                    "arguments":[hex(self.last_reference.read(o["state"][4]+4+4*i)) for i in range(imp["stack_arguments"])]}
                ret=self.last_reference.read(o["state"][4])
                actual=[i.address for seq in instructions.values() for i in seq if i.mnemonic=="call" and i.address+i.size==ret]
                if len(actual)==1:
                    self.execution_summary["blocker"]["declared_site"]=self.execution_summary["blocker"]["site"]
                    self.execution_summary["blocker"]["site"]=hex(actual[0])
                    self.execution_summary["blocker"]["executed_call_site"]=hex(actual[0])
            self.execution_summary["live_optional_callback"]=hex(self.last_reference.read(0x796150))
            if o["stop"][0]==9 and o["stop"][1] in self.deferred_targets:
                ret=self.last_reference.read(o["state"][4])
                self.execution_summary["blocker"]={"category":"untranslated_direct_target","address":hex(o["stop"][1]),"return_address":hex(ret)}
                sites=[i.address for seq in instructions.values() for i in seq if i.mnemonic=="call" and i.address+i.size==ret]
                if len(sites)==1:self.execution_summary["blocker"]["executed_call_site"]=hex(sites[0])
            if "blocker" in self.execution_summary:
                if getattr(self.last_reference,"dinput_fault",None):self.execution_summary["blocker"]["reason"]=self.last_reference.dinput_fault
                if self.last_reference.events and not self.last_reference.entry[6]:
                    row=self.last_reference.events[-1]
                    self.execution_summary["blocker"].update(callback=self.last_reference.completed+1,
                        callback_address=hex(row[1]),table_slot=hex(row[0]))
                else:self.execution_summary["blocker"]["phase"]="application" if 0x465FC0 in hits else "crt"
        else:
            ref=self.last_reference
            self.execution_summary={"executed":sum(bool(v[0]) for v in ref.function_counts.values()),
                "returned":0,"callbacks_completed":ref.completed if ref.cpp else 0,
                "fault_pc":ref.u.reg_read(__import__("unicorn").x86_const.UC_X86_REG_EIP),
                "unverified_attempt":True,"error":o.get("details",o.get("error"))}
        if self.d3d9_caps:
            self.execution_summary['device_creation']=getattr(self.last_reference,'device_creation',None)
            self.execution_summary['device_calls']=getattr(self.last_reference,'device_calls',[])
            self.execution_summary['caps_reads']=getattr(self.last_reference,'caps_reads',[])
            self.execution_summary['d3d9_calls']=getattr(self.last_reference,'d3d9_calls',[])
        if self.window_profile:
            for item in getattr(self.last_reference,"file_handles",[]):
                if item.get("file"):item["file"].close();item["file"]=None
        if self.window_profile and getattr(self.last_reference,"window_client",None):
            self.last_reference.window_client.close();self.last_reference.window_client=None
        return o
    def coverage(self,instructions):
        return {"not_executed_before_dependencies":[],"required_conditional_edges":[],
                "observational":True,"reason":"Observed actual startup coverage is reported; inactive discovered error branches are not required or claimed as executed."}
    def compare(self,n,o,v,c,index):
        if "error" in n or "error" in o:return ["execution_error"]
        errors=[]
        if any(n["registers"][i]!=o["state"][i] for i in (0,1,2,3,4,6,7)):errors.append("registers")
        a,b=bytearray(n["memory"]),bytearray(o["memory"])
        for slot in o["undefined_flag_slots"]:
            off=P.memory_offset(self.process(),slot);a[off]&=0xEF;b[off]&=0xEF
        if a!=b:errors.append("complete_defined_memory")
        if n["df"]!=((o["state"][8]>>10)&1):errors.append("df")
        actual=n["registers"]+[n["df"]]+n["extra"]
        # Preserve all existing import/table/CPU/frame observations. Architectural
        # EBP and aggregate native host depth are not part of the exported ABI.
        expected=[*o["state"][:8],n["df"],*actual[9:13],1]+o["startup"]+[0]*32
        e=v[0][4];rets=o["after_returns"]
        helper_entries=sum(o["function_counts"][a][0] for a in (K.SEH_PROLOG,K.SEH_EPILOG))
        frames=[K.CRT_HANDOFF,e,o["nested_epilog_entry"][0],*o["nested_epilog"],helper_entries,helper_entries]
        # Application code can install its own genuine SEH record. Compare
        # the live original-x86 head rather than assuming the CRT frame is top.
        expected += [K.TIB,P.read32(self.process(),o["memory"],K.TIB),o["state"][5],*frames]+rets[0]
        events=o["events"]
        expected += [len(events),len(rets),len(o["blocks"]),0]
        expected += [x for row in events for x in row]+[0]*(144-12*len(events))
        expected += [x for row in rets for x in row]+[0]*(96-12*len(rets))
        expected += o["blocks"][:64]+[0]*max(0,64-len(o["blocks"]))+o["stop"]+o["initializer"]
        services=o["crt_services"]
        expected += [len(services),o["fp_control"]]+[x for row in services for x in row]+[0]*(64-8*len(services))
        expected += o["advance"]+o["cpp_wire"]
        expected += [x for a in self.addresses for x in o["function_counts"][a]]+[0]*(2*self.function_capacity-2*len(self.addresses))
        expected += [x for row in o["cpp_services"] for x in row]+[0]*(8*self.service_capacity-8*len(o["cpp_services"]))
        block_hash=2166136261
        for va in o["blocks"]:block_hash=((block_hash^va)*16777619)&0xFFFFFFFF
        expected += [len(o["blocks"]),block_hash,o["heap_used"],o["fp_top"]]
        expected += o.get("icon_wire",[])+o.get("class_wire",[])+o.get("window_wire",[])+o.get("file_wire",[])
        if len(o["blocks"])>1024:errors.append("block_trace_budget")
        if len(expected)!=self.output_words:raise ValueError("C++ observation layout changed.")
        # XOR's AF remains undefined at the reviewed saved PUSHFD-derived slots.
        for offset in (729,731):actual[offset]&=~0x10;expected[offset]&=~0x10
        # Native EBP is a documented frame bridge, not architectural post-return EBP.
        expected[5]=actual[5]
        if actual!=expected:
            errors.append("native_full_execution_trace")
            self.last_wire_differences=[(i,a,b) for i,(a,b) in enumerate(zip(actual,expected)) if a!=b][:30]
        post={**F.expected_data(c),0x79614C:1}
        full_return=bool(o["cpp_wire"][6]) and len(self.plan["callbacks"])==1648
        if full_return:
            post[L.STATE]=2;post[L.LOCK_WORD]=c["owner"] if c["mode"]=="own" else 0
            if o["cpp_wire"][9]!=1648 or 0x6ED53D not in o["trace"] or 0x6ED53F not in o["trace"]:
                errors.append("missing_original_CRT_completion")
            wire=o["cpp_wire"];rows=[wire[12+16*i:28+16*i] for i in range(wire[8])]
            if len(rows)!=1649 or [r[0] for r in rows]!=list(range(0x7004DC,0x701EA0,4)):
                errors.append("complete_original_CPP_table_order")
            if [r[1] for r in rows if r[1]]!=self.plan["callbacks"] or any(r[1] and (r[11]!=1 or r[12]!=wire[0]) for r in rows):
                errors.append("complete_original_CPP_callback_returns")
            if wire[4:7]!=[wire[0]+4,0,1] or wire[11]:errors.append("CPP_original_return_frame")
        for address,value in post.items():
            if P.read32(self.process(),n["memory"],address)!=value or P.read32(self.process(),o["memory"],address)!=value:errors.append("independent_C_postcondition");break
        if o.get("requested_stop"):
            if o["stop"][:2]!=[8,o["requested_stop"]]:errors.append("requested_import_stop")
        elif o["stop"][0]==8:
            known={int(i["token"],16):name for name,i in self.imports.items()}
            if o["stop"][1] not in known or known[o["stop"][1]] in ("_decode_pointer","_onexit","__getmainargs","_aligned_malloc","_aligned_free","memset","strncpy"):
                errors.append("unexpected_import_stop")
        elif o["stop"][0]==9:
            if o["stop"][1] in self.addresses and o["stop"][1] not in (self.unresolved|set(self.function_pointer_sites)|self.exception_stops|set(self.instruction_stops)|self.cpuid_sites):
                errors.append("unexpected_target_stop")
        else:
            count=len(self.plan["callbacks"]);wire=o["cpp_wire"]
            if full_return:
                if (not self.continue_crt and o["stop"][:2]!=[5,0x6ED555]) or wire[9:12]!=[1648,1,0] or wire[8]!=1649 or wire[4:7]!=[wire[0]+4,0,1]:
                    errors.append("genuine_CPP_table_return")
            elif o["stop"][0]!=10 or wire[9:12]!=[count,1,1] or wire[8]>self.slot_capacity:
                errors.append("bounded_CPP_completion")
            targets=[wire[12+16*i+1] for i in range(wire[8])]
            slots=[wire[12+16*i] for i in range(wire[8])]
            if slots!=[0x7004DC+4*i for i in range(wire[8])]:errors.append("original_CPP_slot_order")
            for i in range(wire[8] if full_return else wire[8]-1):
                row=wire[12+16*i:28+16*i]
                if row[1] and (row[11]!=1 or row[12]!=wire[0]):errors.append("original_CPP_callback_return");break
            # Explicit launch data/registration postconditions catch a shared model
            # accidentally constructing incomplete vectors or skipping registration.
            values={0x795DE4:1,0x795DEC:J.CRT+0x200,0x795DE8:J.CRT+0x210,
                    0x795DF4:0,J.CRT+0x200:J.CRT+0x220,J.CRT+0x204:0,
                    J.CRT+0x210:0,J.CRT+0x104:0x6EDC4C}
            for address,value in values.items():
                if P.read32(self.process(),n["memory"],address)!=value or P.read32(self.process(),o["memory"],address)!=value:
                    errors.append("independent_CPP_data_contract");break
            if P.read32(self.process(),n["memory"],J.CRT+0x100)<1:errors.append("exit_registration_missing")
            offset=P.memory_offset(self.process(),J.CRT+0x220,16)
            if n["memory"][offset:offset+16]!=b"Psychonauts.exe\0":errors.append("terminated_guest_argv")
        return errors

INITIALIZER=None
