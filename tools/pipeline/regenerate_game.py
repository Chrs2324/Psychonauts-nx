#!/usr/bin/env python3
"""Offline whole-image discovery -> pinned SH2 translation -> incremental archives.

No generated body is execution validation. Unknown calls are nonreturning frontiers;
no upstream success/empty stubs or interpreter are used. Outputs stay ignored.
"""
import argparse,bisect,collections,csv,hashlib,importlib,inspect,json,re,struct,sys,time
from pathlib import Path
if __package__ in(None,''):sys.path.insert(0,str(Path(__file__).resolve().parents[2]))
from tools.validation import validate_recomp as V;from tools.validation import validate_real_function as R;from tools.validation import validate_sh2_backend as S
from tools.pipeline import prepare_executable as P;from tools.pipeline import automatic_worklist as A
SCHEMA=1
OBSERVED=V.ROOT/'manifests/functions/observed_entries.json'
DEFAULT=V.ROOT/'build/game-code/whole-game'
def digest(value):return hashlib.sha256(value).hexdigest()
def key(value):return digest(json.dumps(value,sort_keys=True,separators=(',',':')).encode())
def write(path,text):
 if not path.exists()or path.read_text()!=text:path.write_text(text)
def save(path,value):write(path,json.dumps(value,sort_keys=True,indent=2)+'\n')
def destination(path):
 path=Path(path).resolve()
 if not path.is_relative_to((V.ROOT/'build').resolve()):raise ValueError('Derived outputs must remain in ignored build/')
 path.mkdir(parents=True,exist_ok=True);return path
class Rejected(ValueError):
 def __init__(self,category,reason):self.category=category;super().__init__(reason)
def cfg_extent(pe,address,limit=65536):
 """The end of the last instruction reachable from `address` by following branches and
 fall-through (calls return; RET and out-of-range jumps end a path). None if a path leaves
 the bounded window, uses an indirect jump, or decodes nothing. The result is only a size to
 try: validate_range still checks the range completely."""
 import capstone as C
 md=C.Cs(C.CS_ARCH_X86,C.CS_MODE_32);md.detail=True;base=pe.OPTIONAL_HEADER.ImageBase
 raw=pe.get_data(address-base,limit);seen=set();todo=[address];end=address
 while todo:
  a=todo.pop()
  if a in seen:continue
  if not address<=a<address+limit:return None
  seen.add(a);decoded=list(md.disasm(raw[a-address:a-address+16],a,1))
  if not decoded:return None
  i=decoded[0];end=max(end,i.address+i.size)
  if i.group(C.CS_GRP_RET)or i.mnemonic in('int3','hlt','ud2'):continue
  if i.group(C.CS_GRP_JUMP):
   op=i.operands[0]
   if op.type!=C.x86.X86_OP_IMM:return None
   todo.append(op.imm)
   if i.mnemonic=='jmp':continue
  todo.append(i.address+i.size)
 return end-address
def code_immediates(pe,address,size,accepted):
 """(site, target) for every 32-bit immediate of a non-branch instruction in the function at
 `address` that equals the start of a structurally verified candidate beginning with a frame
 prologue (`push ebp; mov ebp, esp`, optionally after `mov edi, edi`) and preceded by padding
 or a return. The candidate has already passed validate_range; this is provenance only."""
 import capstone as C
 md=C.Cs(C.CS_ARCH_X86,C.CS_MODE_32);md.detail=True;base=pe.OPTIONAL_HEADER.ImageBase;found=[]
 for i in md.disasm(pe.get_data(address-base,size),address):
  if i.group(C.CS_GRP_CALL)or i.group(C.CS_GRP_JUMP):continue
  for op in i.operands:
   target=op.imm&0xffffffff if op.type==C.x86.X86_OP_IMM and op.size==4 else None
   if target not in accepted or target==address:continue
   raw=pe.get_data(target-base-1,6)
   if raw[0]in(0xcc,0xc3,0x90,0x00)and(raw[1:4]==bytes.fromhex('558bec')or raw[1:6]==bytes.fromhex('8bff558bec')):found.append((i.address,target))
 return found

# Roadmap M6: the sound DLLs' optimised code leaves functions by tail jumps anywhere in a function
# (memset's jump to the SSE2 routine) and by indirect tail jumps (C++ forwarders: jmp to a vtable
# slot). tools/pipeline/regenerate_dll.py sets this; the lifter emits both (RECOMP_ITAIL, resolved at
# run time to a proven entry or a host token, or stopping). Off for the executable.
DLL_TAILS=False
def validate_range(pe,address,size,entries,path,quarantine=False):
 import capstone as C
 md=C.Cs(C.CS_ARCH_X86,C.CS_MODE_32);md.detail=True;base=pe.OPTIONAL_HEADER.ImageBase
 if not 0<size<=65536:raise Rejected('invalid_boundary','size outside bounded range')
 if not any(base+s.VirtualAddress<=address and address+size<=base+s.VirtualAddress+s.SizeOfRawData and s.Characteristics&0x20000000 for s in pe.sections):raise Rejected('invalid_boundary','not file-backed executable range')
 raw=pe.get_data(address-base,size);ins=list(md.disasm(raw,address));end=address+size
 if len(raw)!=size or sum(i.size for i in ins)!=size:raise Rejected('invalid_boundary','incomplete instruction decode')
 starts={i.address:i for i in ins};last=ins[-1];switches={};post_body_switches=False
 iat={i.address:dict(dll=d.dll.decode(),name=i.name.decode()if i.name else'#'+str(i.ordinal))for d in getattr(pe,"DIRECTORY_ENTRY_IMPORT",[])for i in d.imports}
 is_iat=lambda op:op.type==C.x86.X86_OP_MEM and not op.mem.base and not op.mem.index and not op.mem.segment and op.mem.disp in iat
 if any(i.mnemonic=='jmp'and i.operands[0].type==C.x86.X86_OP_MEM and i.operands[0].mem.index for i in ins):
  from tools.pipeline.bounded_switch import recover
  try:
   try:switches=recover(ins,pe,path)
   except ValueError:
    if not quarantine or not last.group(C.CS_GRP_RET):raise
    switches=recover(ins,pe,path,post_body=True)
    post_body_switches=True
  except ValueError as e:raise Rejected('unresolved_indirect_control_flow',str(e))
 tail=last.mnemonic=='jmp'and last.operands[0].type==C.x86.X86_OP_IMM and last.operands[0].imm in entries and not address<=last.operands[0].imm<end
 import_tail=len(ins)==1 and last.mnemonic=='jmp'and is_iat(last.operands[0])
 indirect_tail=DLL_TAILS and last.mnemonic=='jmp'and last.operands[0].type!=C.x86.X86_OP_IMM and last.address not in switches
 # A last call into a function that does not return (the C runtime's throw) followed by int3 padding.
 noreturn_call=DLL_TAILS and last.group(C.CS_GRP_CALL)and pe.get_data(end-base,1)==b'\xcc'
 if not(last.group(C.CS_GRP_RET)or tail or import_tail or indirect_tail or noreturn_call or(last.mnemonic=='jmp'and last.operands[0].type==C.x86.X86_OP_IMM and last.operands[0].imm in starts)):
  raise Rejected('invalid_boundary','no closed terminal return/tail/loop')
 nexts={};calls=[];indirect=[];imports=[];bindings=A.register_imports(ins,iat)
 for i in ins:
  op=i.operands[0]if i.operands else None;succ=[]
  if i.mnemonic in ('int3','ud2','hlt','iret','iretd'):raise Rejected('invalid_boundary','trap/privileged bytes inside candidate')
  if i.group(C.CS_GRP_CALL):
   if op.type==C.x86.X86_OP_IMM:calls.append(dict(site=i.address,target=op.imm))
   else:
    slot=op.mem.disp if is_iat(op)else bindings.get(i.address,(None,None))[1]
    if slot in iat:imports.append(dict(site=i.address,iat=slot,**iat[slot]))
    else:indirect.append(i.address)
  if i.group(C.CS_GRP_JUMP):
   if i.address in switches:succ+=switches[i.address]['targets']
   elif op.type==C.x86.X86_OP_IMM:
    if op.imm in starts:succ.append(op.imm)
    elif DLL_TAILS and op.imm in entries and not address<=op.imm<end:calls.append(dict(site=i.address,target=op.imm))  # tail jump, conditional or not
    elif not(i is last and tail):raise Rejected('invalid_boundary','branch escapes boundary or enters an instruction interior')
   elif import_tail:imports.append(dict(site=i.address,iat=op.mem.disp,**iat[op.mem.disp]))
   elif DLL_TAILS and i.mnemonic=='jmp':indirect.append(i.address)
   else:raise Rejected('unresolved_indirect_control_flow','unproved indirect jump')
  if not i.group(C.CS_GRP_RET)and i.mnemonic!='jmp'and not(i is last and noreturn_call):
   if i.address+i.size>=end:raise Rejected('invalid_boundary','fallthrough escapes boundary')
   succ.append(i.address+i.size)
  nexts[i.address]=succ
 scope=A.seh3_scope(ins,pe,base)or A.seh4_scope(ins,pe,base)or A.cxx_scope(ins,pe,base)
 if post_body_switches and (scope or any(address<=call['target']<end for call in calls)):
  raise Rejected('unresolved_indirect_control_flow','post-body switch requires a single entry')
 reached=set();todo=[address,*(scope['entries']if scope else[])]
 while todo:
  a=todo.pop()
  if a in reached:continue
  if a not in starts:raise Rejected('invalid_boundary','CFG enters undecoded byte')
  reached.add(a);todo+=nexts[a]
 # Same narrow dead-layout rule as discover_sh2_functions: only acyclic jumps
 # into reached code. Constants, padding and disconnected instruction islands fail.
 dead=set(starts)-reached;quarantined=set()
 for a in dead:
  visited=set();first=a
  while a not in reached:
   i=starts.get(a)
   if a in visited or i is None or i.mnemonic!='jmp'or i.operands[0].type!=C.x86.X86_OP_IMM:
    # quarantine (roadmap M2, --live-calls builds only): unreachable bytes that decode as
    # trap-free instructions whose every successor stays inside the range (both checked for
    # all instructions above) are kept as opaque bytes. Each gets a stop before it, so they
    # can never execute; the reachable code is fully checked as usual. This is the rule the
    # start-up build already applies to the Phase 46 island at 0x684E50.
    if not quarantine:raise Rejected('invalid_boundary','unreachable/embedded data bytes')
    quarantined.add(first);break
   visited.add(a);a=i.operands[0].imm
 return dict(address=address,size=size,sha256=digest(raw),instructions=len(ins),calls=calls,imports=imports,indirect_calls=indirect,closed_switches=switches,exception_entries=scope['entries']if scope else[],tail_target=last.operands[0].imm if tail else None,quarantined=sorted(quarantined),ret_pop=sorted({i.operands[0].imm if i.operands else 0 for i in ins if i.mnemonic=='ret'}),**({'post_body_switches':True}if post_body_switches else {}))
def crt_onexit_entry(pe):
 """Recover the callback registered by the CRT entry from its original PUSH/CALL."""
 base=pe.OPTIONAL_HEADER.ImageBase
 initializer,=struct.unpack('<I',pe.get_data(0x7004e0-base,4))
 start=pe.get_data(initializer-base,10)
 if len(start)!=10 or start[0]!=0x68 or start[5]!=0xe8:
  raise ValueError('Unrecognized CRT exit registration')
 callback,relative=struct.unpack_from('<Ixi',start,1)
 wrapper=initializer+10+relative
 # The wrapper passes its argument to the CRT's statically verified _onexit route.
 if wrapper!=0x6ed27b or pe.get_data(wrapper-base,13)!=bytes.fromhex('8bff558becff7508e84effffff'):
  raise ValueError('Unrecognized CRT exit registration wrapper')
 return callback,initializer

def discover(data,out,quarantine=False):
 import pefile
 start=time.monotonic();csv_path=R.DECOMP/'engine/functions.csv'
 dependency=[(str(f),V.digest(f))for f in [V.ROOT/'tools/pipeline/prepare_executable.py',V.ROOT/'tools/pipeline/automatic_worklist.py',V.ROOT/'tools/pipeline/bounded_switch.py',V.ROOT/'tools/pipeline/audit_initializers.py',csv_path]]
 import capstone
 fp=key([SCHEMA,digest(data),dependency,capstone.__version__,inspect.getsource(validate_range),inspect.getsource(discover),inspect.getsource(code_immediates),inspect.getsource(crt_onexit_entry),quarantine,
   OBSERVED.read_text() if quarantine and OBSERVED.exists() else None]);target=out/'discovery.json';meta=out/'discovery-key.json'
 if target.exists()and meta.exists()and json.loads(meta.read_text())==dict(key=fp,sha256=V.digest(target)):
  result=json.loads(target.read_text());return result,dict(cache_hit=True,seconds=time.monotonic()-start)
 prepared=out/'Psychonauts.xbe'
 if not prepared.exists()or not prepared.with_suffix('.json').exists()or json.loads(prepared.with_suffix('.json').read_text()).get('input_sha256')!=digest(data):P.prepare_file(R.EXE,prepared)
 pe=pefile.PE(data=data);base=pe.OPTIONAL_HEADER.ImageBase
 records={};sizes={};origins={}
 for row in csv.DictReader(csv_path.open()):
  a=int(row['address'],16);sizes.setdefault(a,set()).add(int(row['size']));origins.setdefault(a,[]).append(dict(source='pinned_decomp',origin=row['origin'],status=row['status'],name=row['name']))
 evidence_entry=base+pe.OPTIONAL_HEADER.AddressOfEntryPoint
 entries=set(sizes);ordered=sorted(entries);ends=[a+max(sizes[a])for a in ordered]
 evidence={a:list(origins[a])for a in entries}
 evidence.setdefault(evidence_entry,[]).append(dict(source='pe_entrypoint'))
 if quarantine:
  callback,initializer=crt_onexit_entry(pe)
  evidence.setdefault(callback,[]).append(dict(source='crt_onexit',site=initializer))
 # Pointers are evidence, never automatically verified entry points.
 executable=[(base+s.VirtualAddress,base+s.VirtualAddress+s.SizeOfRawData)for s in pe.sections if s.Characteristics&0x20000000]
 for section in pe.sections:
  if section.Characteristics&0x80000000 or section.Characteristics&0x20000000:continue
  raw=section.get_data();va=base+section.VirtualAddress
  for i in range(0,len(raw)-3,4):
   a=struct.unpack_from('<I',raw,i)[0]
   if any(lo<=a<hi for lo,hi in executable):
    clustered=any(0<=j<=len(raw)-4 and any(lo<=struct.unpack_from('<I',raw,j)[0]<hi for lo,hi in executable)for j in(i-4,i+4))
    evidence.setdefault(a,[]).append(dict(source='readonly_pointer'if section.Name.rstrip(b'\0')==b'.rdata'else'untyped_resource_dword',slot=va+i,clustered=clustered))
 rejected={};accepted={}
 for a in ordered:
  reasons=[];index=bisect.bisect_left(ordered,a);size=max(sizes[a])
  if len(sizes[a])!=1:reasons.append('conflicting mapped sizes')
  if index and ends[index-1]>a:
   # live-calls builds: a function overlapped by the end of the previous mapping keeps its own size.
   if not(quarantine and len(sizes[ordered[index-1]])==1):reasons.append('overlapping preceding mapped boundary')
  if index+1<len(ordered)and a+size>ordered[index+1]:
   # live-calls builds: a mapped size that runs into the next mapped start is clamped to end there,
   # then checked like any other range ("read_number" 0x6C2F30 runs 2 bytes into 0x6C3300).
   if quarantine and len(sizes[a])==1:size=ordered[index+1]-a
   else:reasons.append('overlapping following mapped boundary')
  try:
   if reasons:raise Rejected('invalid_boundary','; '.join(reasons))
   try:accepted[a]=validate_range(pe,a,size,entries,prepared,quarantine)
   except Rejected:
    # When the mapped size is wrong, measure the reachable extent instead and check that.
    extent=cfg_extent(pe,a) if quarantine and size!=next(iter(sizes[a])) else None
    if extent is None:raise
    size=extent;accepted[a]=validate_range(pe,a,size,entries,prepared,quarantine)
   if size!=next(iter(sizes[a])):accepted[a]['resized_from']=next(iter(sizes[a]))
  except (Rejected,ValueError)as e:rejected[a]=dict(category=getattr(e,'category','invalid_boundary'),reason=str(e))
 # Validated direct calls add evidence even where a mapping was rejected.
 for row in accepted.values():
  for call in row['calls']:evidence.setdefault(call['target'],[]).append(dict(source='direct_call',site=call['site'],owner=row['address']))
 # Recover only unowned seeds, using the established <=512-byte SH2 CFG proof.
 from tools.pipeline.audit_initializers import recover
 pending=sorted(set(evidence)-entries);handled=set(entries)
 for a in pending:
  handled.add(a)
  if all(e['source']=='untyped_resource_dword'for e in evidence[a]):rejected[a]=dict(category='uncertain_entry',reason='resource DWORDs are not code-pointer provenance');continue
  index=bisect.bisect_right(ordered,a)-1
  if index>=0 and a<ends[index]:rejected[a]=dict(category='invalid_boundary',reason='pointer/call enters mapped function interior');continue
  if not any(lo<=a<hi for lo,hi in executable):rejected[a]=dict(category='invalid_boundary',reason='target is not executable');continue
  next_index=bisect.bisect_right(ordered,a);ceiling=min(a+512,ordered[next_index]if next_index<len(ordered)else a+512)
  try:
   row=recover(prepared,a,ceiling)
   if not row['structural_boundary_closed']:raise Rejected('uncertain_boundary',row['status'])
   if not any(e['source']in('direct_call','pe_entrypoint','crt_onexit')or e.get('clustered')for e in evidence[a]):
    raw=pe.get_data(a-base,min(5,row['size']))
    if not(raw.startswith(bytes.fromhex('558bec'))or raw.startswith(bytes.fromhex('8bff558bec'))):raise Rejected('uncertain_entry','isolated untyped pointer lacks prologue or function-table provenance')
   accepted[a]=validate_range(pe,a,row['size'],entries|set(evidence),prepared,quarantine);accepted[a]['recovered']=True
   for call in accepted[a]['calls']:
    callee=call['target'];evidence.setdefault(callee,[]).append(dict(source='direct_call',site=call['site'],owner=a))
    if callee not in handled and callee not in pending:pending.append(callee)
  except (ValueError,IndexError)as e:rejected[a]=dict(category=getattr(e,'category','uncertain_boundary'),reason=str(e))
 # Reject overlapping recoveries too; accepting two overlapping decodes is unsafe.
 previous=None
 for a in sorted(accepted):
  if previous is not None and previous+accepted[previous]['size']>a:
   rejected[a]=dict(category='invalid_boundary',reason='overlapping recovered ranges')
  else:previous=a
 for a in list(accepted):
  if a in rejected:del accepted[a]
 # A gap label alone is not entry evidence. Require an independent pointer,
 # matching/code metadata or a call/tail rooted in such an entry.
 # observed entries (live-calls builds only): indirect-call targets that a replay-verified run
 # showed the original code calling. They anchor provenance; the structure is still checked.
 observed={int(row['address'],16)for row in json.loads(OBSERVED.read_text())['entries']}if quarantine and OBSERVED.exists()else set()
 anchored={a for a in accepted if a in observed or any(e['source']in('readonly_pointer','pe_entrypoint','crt_onexit')or(e['source']=='pinned_decomp'and(e.get('status')=='matching'or e.get('origin')=='code'))for e in evidence[a])}
 proven=set();pending=list(anchored)
 while pending:
  a=pending.pop()
  if a in proven or a not in accepted:continue
  proven.add(a);pending.extend(c['target']for c in accepted[a]['calls'])
  if accepted[a]['tail_target']is not None:pending.append(accepted[a]['tail_target'])
  # code immediates (live-calls builds only): a proven function that pushes or stores the
  # address of a structurally verified candidate is passing a code pointer (the engine's
  # static initializers register factory functions this way: 0x6EF5F8 pushes 0x4A31E0).
  if quarantine:
   for site,pointee in code_immediates(pe,a,accepted[a]['size'],accepted):
    evidence[pointee].append(dict(source='code_immediate',site=site,owner=a));pending.append(pointee)
 for a in set(accepted)-proven:
  rejected[a]=dict(category='uncertain_entry',reason='gap-only metadata has no anchored call/pointer/entry provenance');del accepted[a]
 candidates=[dict(address=a,evidence=ev,confidence='structurally_verified'if a in accepted else'candidate_only',rejection=rejected.get(a))for a,ev in sorted(evidence.items())]
 result=dict(schema=SCHEMA,input_sha256=digest(data),decomp_revision=R.MAP_REVISION,sh2_revision=S.PIN,candidates=candidates,functions=[accepted[a]for a in sorted(accepted)],rejected=[dict(address=a,**r)for a,r in sorted(rejected.items())],scope='Complete pinned mappings and readonly-pointer/direct-call seeds; strict bounded structural proof, not behavioral verification')
 save(target,result);save(meta,dict(key=fp,sha256=V.digest(target)));pe.close();return result,dict(cache_hit=False,seconds=time.monotonic()-start)
class RecordedMetadata(dict):
    """Track positive and negative translator metadata queries for cache closure."""
    def __init__(self,values):super().__init__(values);self.recording=False;self.queries=set();self.all_values=False
    def reset(self):self.queries.clear();self.all_values=False;self.recording=True
    def get(self,k,default=None):
        if self.recording:self.queries.add(k)
        return super().get(k,default)
    def __getitem__(self,k):
        if self.recording:self.queries.add(k)
        return super().__getitem__(k)
    def __contains__(self,k):
        if self.recording:self.queries.add(k)
        return super().__contains__(k)
    def items(self):
        if self.recording:self.all_values=True
        return super().items()
    def keys(self):
        if self.recording:self.all_values=True
        return super().keys()
    def values(self):
        if self.recording:self.all_values=True
        return super().values()
    def __iter__(self):
        if self.recording:self.all_values=True
        return super().__iter__()
    def closure(self):
        self.recording=False
        return dict(all=key(dict(self))if self.all_values else None,queries={str(k):key(dict.get(self,k))for k in sorted(self.queries)})
    def matches(self,closure):
        return (closure['all']is None or closure['all']==key(dict(self)))and all(key(dict.get(self,int(k)))==h for k,h in closure['queries'].items())
# Imported _setjmp3: a native setjmp in the calling frame, so the host's longjmp can
# unwind native frames back to it (runtime/guest/nonlocal_jump.h).
def setjmp_entries(data):
 """Addresses whose call means "call _setjmp3": the import slot itself and every 6-byte
 thunk `jmp dword ptr [slot]`. The native setjmp must sit in the frame that makes that call,
 never in a thunk, whose frame is gone before any longjmp."""
 import pefile
 pe=pefile.PE(data=data,fast_load=True)
 try:
  pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_IMPORT']])
  slots=[i.address for d in pe.DIRECTORY_ENTRY_IMPORT for i in d.imports if i.name==b'_setjmp3']
  base=pe.OPTIONAL_HEADER.ImageBase;thunks=set()
  for s in pe.sections:
   if not s.Characteristics&0x20000000:continue
   raw=s.get_data();start=base+s.VirtualAddress
   for slot in slots:
    needle=b'\xff\x25'+struct.pack('<I',slot);at=raw.find(needle)
    while at>=0:thunks.add(start+at);at=raw.find(needle,at+1)
  return set(slots),thunks
 finally:pe.close()

def is_setjmp_call(i,slots,thunks):
 """i is the lifter's own instruction object: string operand types, call_target for a direct call."""
 if i.mnemonic!='call':return False
 if getattr(i,'call_target',None):return i.call_target in thunks
 op=i.operands[0]if i.operands else None
 return op is not None and op.type=='mem'and not op.mem_base and not op.mem_index and (op.mem_disp&0xFFFFFFFF)in slots

SETJMP_FRAME_PRAGMA='#pragma GCC optimize ("O0")'
def setjmp_frames(body):
 """A function with a _setjmp3 call site is compiled without optimization (roadmap M4, hardware v16).
 It runs script coroutines (runtime/guest/nonlocal_jump.h): a finished script returns into it at the
 call that started the script, but on the host frame of the later call of the same function that
 resumed the script, which was stopped at another point. Optimized code may keep values in stack
 slots across that call (the Switch compiler kept thread-local offsets there), which the resuming
 call never wrote. Unoptimized code keeps only its declared locals in fixed slots and rebuilds
 every constant where it is used; the one local read after such a call, the guest frame pointer,
 is the same in both calls, as the game's own scheduler requires. Calls at C returns retire the
 native frame's contexts before its stack can be reused. Idempotent."""
 if 'recomp_setjmp_slot' not in body or SETJMP_FRAME_PRAGMA in body:return body
 body=body.replace('return;', '{ extern void recomp_setjmp_leave(void); recomp_setjmp_leave(); return; }')
 return '#pragma GCC push_options\n'+SETJMP_FRAME_PRAGMA+'\n'+body+'\n#pragma GCC pop_options\n'

def setjmp_wrap(lines):
 return ['{ int _sjv = setjmp(*recomp_setjmp_slot(MEM32(esp)));',
         '  if (_sjv) { ebp = g_seh_ebp; eax = (uint32_t)_sjv; } else {',*lines,'} } /* imported _setjmp3 */']

def script_stack_retirement(instruction, lines):
 """Observe the verified game's script-pool reset after it clears the object's state.

 The pool keeps the allocation at object +0x50 (size at +0x54) for its next script.
 Its translated frames expire at the reset, even when the CRT never sees a free.
 """
 if instruction.address != 0x005CA895:
  return lines
 if instruction.bytes_hex != 'c7404c00000000':
  raise ValueError('Unexpected original script-pool reset at 005CA895')
 return [*lines, '{ extern void recomp_script_stack_retired(uint32_t, uint32_t);',
         '  recomp_script_stack_retired(MEM32(eax + 0x50u), MEM32(eax + 0x54u)); }']

def translation_inputs():
 paths=[f for f in S.XR.rglob('*.py')if '__pycache__'not in str(f)]+[V.ROOT/'tools/pipeline/sh2_compat.py',V.ROOT/'tools/pipeline/prepare_executable.py']
 return [(str(f),V.digest(f))for f in sorted(paths)]
def translate(catalog,out,live_calls=False,dll=False):
 start=time.monotonic();config,xbe=P.configure(out/'Psychonauts.xbe');_,backend=S.load_backend()
 loader=importlib.import_module('_psychonauts_xboxrecomp.disasm.loader');abi_mod=importlib.import_module('_psychonauts_xboxrecomp.abi_analysis.analyzer')
 sections=[loader.SectionInfo(s.name,s.virtual_addr,s.virtual_size,s.raw_addr,s.raw_size,False,bool(s.flags&4),'RX')for s in xbe.sections]
 class AnalysisImage(loader.BinaryImage):
  def read_bytes_at_va(self,va,size,name_hint=None):return super().read_bytes_at_va(va,size)
 image=AnalysisImage(str(out/'Psychonauts.xbe'),xbe.raw_data,xbe.header.base_address,xbe.header.image_size,0,0,sections)
 rows=catalog['functions'];db={r['address']:dict(start=hex(r['address']),end=r['address']+r['size'],size=r['size'],_addr=r['address'],name='sub_%08X'%r['address'])for r in rows}
 analyzer=abi_mod.AbiAnalyzer(image,list(db.values()),{},False);abi={int(r['address'],16):r for r in analyzer.analyze_all()}
 save(out/'abi.json',dict(status='heuristic only; guest-register ABI retained; not audited signatures',functions=abi))
 db=RecordedMetadata(db);abi=RecordedMetadata(abi)
 ft=S.make_translator(xbe.raw_data,db,abi_db=abi)
 ft.protected_function_starts=set(db)
 flag_sites={}
 if dll:
  # The DLLs' statically linked C runtime (VC8 and later) has __SEH_prolog4/__SEH_epilog4, which
  # the lifter's detector (old __SEH_prolog: mov eax,fs:[0]; epilog ending leave/push ecx/ret)
  # does not recognise. Same contract: the prolog builds the caller's frame and returns with ESP
  # and EBP changed, the epilog tears it down. prolog4: push fs:[0] and lea ebp,[esp+10h];
  # epilog4: mov fs:[0],ecx and mov esp,ebp/pop ebp/push ecx/ret.
  prologs,epilog=set(ft.lifter.SEH_PROLOGS),ft.lifter.SEH_EPILOG
  to_offset=importlib.import_module('_psychonauts_xboxrecomp.recomp.config').va_to_file_offset
  for r in rows:
   offset=to_offset(r['address'])
   if offset is None:raise ValueError('function outside the image: 0x%08X'%r['address'])
   body=xbe.raw_data[offset:offset+r['size']]
   if r['size']<=128 and b'\x64\xff\x35\x00\x00\x00\x00' in body and b'\x8d\x6c\x24\x10' in body:prologs.add(r['address'])
   elif r['size']<=64 and b'\x64\x89\x0d\x00\x00\x00\x00' in body and body.endswith(b'\x8b\xe5\x5d\x51\xc3'):
    if epilog is not None and epilog!=r['address']:raise ValueError('two SEH epilogs')
    epilog=r['address']
  ft.lifter.SEH_PROLOGS=frozenset(prologs);ft.lifter.SEH_PROLOG=min(prologs)if prologs else None;ft.lifter.SEH_EPILOG=epilog
  ft.lifter.SEH_HELPERS=frozenset(prologs)|({epilog}if epilog is not None else set())
  # The C runtime's CPUID probe (the same bytes in both DLLs): xor eax,eax ... pushfd; pop eax;
  # mov ecx,eax; xor eax,200000h; push eax; popfd; pushfd; pop edx; sub edx,ecx; je; push ecx;
  # popfd. The lifter's constant pushfd would hide the ID bit and with it CPUID; these four sites
  # go to the runtime's flags model instead (sound_dll_fixture.h, psychonauts_sound_pushfd).
  probe=bytes.fromhex('33c0538945fc8945f48945f8539c588bc83500002000509d9c5a2bd1741f519d')
  for r in rows:
   offset=to_offset(r['address']);at=xbe.raw_data.find(probe,offset,offset+r['size'])
   if at>=0:
    va=r['address']+at-offset
    flag_sites.update({va+13:'pushfd',va+23:'popfd',va+24:'pushfd',va+31:'popfd'})
 # Unknown external/indirect transfers are explicit nonreturning boundaries.
 original=ft.lifter.lift_instruction
 from types import MethodType
 # live_calls (roadmap M2, decision D3): imported and indirect calls keep their ordinary
 # lifting and are resolved at run time through the single dispatch table, which fails
 # closed on anything that is not a proven function entry or a host token. Exception
 # entries stay explicit stops either way.
 boundary_sites={site for r in rows for site in [*([] if live_calls else [*r['indirect_calls'],*[x['site']for x in r['imports']]]),*r['exception_entries'],*r.get('quarantined',[])]}
 setjmp_slots,setjmp_thunks=setjmp_entries(R.verify_input())if live_calls else(set(),set())
 # dll (roadmap M6): forms the game's DLLs use and Psychonauts.exe does not. `repz ret` is the
 # old AMD return, the same as ret; `int` (the statically linked C runtime's fail-fast paths) is
 # a stop; ldmxcsr/stmxcsr go through the runtime's MXCSR model, which refuses what it does not model.
 fmt_mem=sys.modules[type(ft.lifter).__module__]._fmt_mem
 # dll: a quarantined island is a stop only in the function that quarantined it; the same bytes
 # can be another function's entry (a __finally block, which the parent calls like a function).
 quarantine_owner={site:r['address']for r in rows for site in r.get('quarantined',[])}if dll else{}
 def instruction(self,i):
  if i.address in boundary_sites and not(i.address in quarantine_owner and quarantine_owner[i.address]!=self.func_start):
   return (['g_ebp=ebp;g_seh_ebp=ebp;']if self.publishes_ebp else[])+['psychonauts_bulk_stop(0x%08Xu, 0x%08Xu);'%(i.address,i.address)]
  if i.address in flag_sites:
   if i.mnemonic!=flag_sites[i.address]:raise ValueError('CPUID probe changed at 0x%08X'%i.address)
   return ['PUSH32(esp, psychonauts_sound_pushfd(0x%08Xu));'%i.address]if i.mnemonic=='pushfd'else['psychonauts_sound_popfd(MEM32(esp), 0x%08Xu); esp += 4;'%i.address]
  if dll and i.mnemonic=='repz ret':
   import copy;j=copy.copy(i);j.mnemonic='ret';return original(j)
  if dll and i.mnemonic=='int' and not(i.operands and i.operands[0].type=='imm' and i.operands[0].imm==0x2D):
   return ['psychonauts_bulk_stop(0x%08Xu, 0x%08Xu); /* int %s */'%(i.address,i.address,i.op_str)]
  if dll and i.mnemonic in('ldmxcsr','stmxcsr')and i.operands and i.operands[0].type=='mem':
   where=fmt_mem(i.operands[0])
   return ['psychonauts_ldmxcsr(MEM32(%s), 0x%08Xu); /* ldmxcsr */'%(where,i.address)]if i.mnemonic=='ldmxcsr'else['MEM32(%s) = psychonauts_stmxcsr(); /* stmxcsr */'%where]
  if live_calls and i.mnemonic == 'cpuid':
   return [f'psychonauts_cpp_cpuid(0x{i.address:08X}u);']
  lines = original(i)
  if dll and(i.mnemonic=='leave'or(i.mnemonic=='pop'and i.op_str.strip()=='ebp')):
   # EBP is a C local; a callee's prologue saves g_ebp and a frameless callee inherits
   # g_seh_ebp. After `pop ebp` the caller's frame is EBP again, so publish it to both: a
   # frameless caller that then calls another function would otherwise hand it this callee's
   # dead frame (sound V1, sound-replay-v4 and v5).
   return [*lines,'g_ebp = ebp; g_seh_ebp = ebp; /* pop ebp: the caller\'s frame is current again */']
  if live_calls and i.mnemonic == 'rdtsc':
   site = f'0x{i.address:08X}u'
   return [f'psychonauts_timing_begin({site});', *lines, f'psychonauts_timing_end({site});']
  if live_calls and not dll:
   return script_stack_retirement(i,lines)
  return lines
 ft.lifter.lift_instruction=MethodType(instruction,ft.lifter)
 # Calls are lifted through _lift_call, not lift_instruction.
 original_call=ft.lifter._lift_call
 def call(self,i,ops):
  lines=original_call(i,ops)
  if dll and not self.publishes_ebp and'ebp'in self.used_registers:
   # Upstream publishes EBP before a call only in a function with a frame. A function that uses
   # EBP otherwise (as a general register, or its caller's frame) must hand its value on too: a
   # callee's prologue saves g_ebp, a frameless callee inherits g_seh_ebp (sound-dump-v1).
   lines=['g_ebp = ebp; g_seh_ebp = ebp; /* EBP for the callee */',*lines]
  if dll and i.address+i.size==self.func_end:
   # The function's last instruction is a call that does not return (validate_range, noreturn_call).
   lines=lines+['psychonauts_bulk_stop(0x%08Xu, 0x%08Xu); /* the call did return */'%(i.address,i.address)]
  return setjmp_wrap(lines)if live_calls and is_setjmp_call(i,setjmp_slots,setjmp_thunks)else lines
 ft.lifter._lift_call=MethodType(call,ft.lifter)
 # The registers the function being translated declares (the translator adds to this same set
 # after finding it: leave, tail jumps, SEH helper calls), for the call publication above.
 found_registers=ft._find_used_registers
 def used_registers(self,instructions):
  ft.lifter.used_registers=found_registers(instructions);return ft.lifter.used_registers
 ft._find_used_registers=MethodType(used_registers,ft)
 ft.lifter.used_registers=set()
 helper_state={k:sorted(v)if isinstance(v,(set,frozenset))else v for k,v in vars(ft.lifter).items()if k.upper()in('SEH_PROLOGS','SEH_EPILOGS','SETJMP_FNS','LONGJMP_FNS')}
 from tools.pipeline.fast_functions import fast_function,selected,hot_function,hot_selected,shadow_selected
 fast,fast_digest=selected();hot,hot_digest=hot_selected();shadow,shadow_digest=shadow_selected()
 env=key([SCHEMA,catalog['input_sha256'],translation_inputs(),inspect.getsource(translate),inspect.getsource(RecordedMetadata),helper_state,live_calls,
          inspect.getsource(setjmp_wrap),inspect.getsource(setjmp_entries),inspect.getsource(is_setjmp_call),inspect.getsource(setjmp_frames),inspect.getsource(script_stack_retirement),
          V.digest(V.ROOT/'tools/pipeline/fast_functions.py'),fast_digest,hot_digest]+([shadow_digest] if shadow else [])+([dll]if dll else[]));cache=destination(V.ROOT/'build/cache/translation-cache/whole-game');hits=misses=0;invalidations=collections.Counter();results=[];bodies=[]
 for r in rows:
  a=r['address'];k=key([env,r]);meta=cache/(k+'.json');source=cache/(k+'.c');record=None
  reason='no_matching_input_fingerprint'
  if meta.exists():
   try:candidate=json.loads(meta.read_text())
   except (ValueError,OSError):candidate={};reason='invalid_cache_metadata'
   if candidate.get('key')==k:
    if not db.matches(candidate['db_dependencies']):reason='queried_function_metadata_changed'
    elif not abi.matches(candidate['abi_dependencies']):reason='queried_abi_metadata_changed'
    elif candidate.get('status')=='translated'and(not source.exists()or V.digest(source)!=candidate.get('source_sha256')):reason='generated_body_missing_or_modified'
    else:record=candidate;hits+=1
  if record is None:
   invalidations[reason]+=1;misses+=1;record=dict(key=k,address=a,status='failed',category=None);db.reset();abi.reset()
   try:
    if r.get('post_body_switches'):
     end=a+r['size']
     instructions=ft.disasm.disassemble_function(ft._read_func_bytes(a,end),a,end)
     if len(instructions)!=r['instructions'] or instructions[-1].end_address!=end:
      raise Rejected('invalid_boundary','translator did not decode the certified switch body')
     ft._recovered_cfg[a]=dict(end=end,instructions=instructions,
         jump_tables={row['table']:row['targets'] for row in r['closed_switches'].values()})
    ft.lifter.unimplemented={};body=ft.translate_function(a,db[a])
    if ft._recovered_cfg.get(a,{}).get('end',a+r['size'])!=a+r['size']:raise Rejected('invalid_boundary','translator changed the certified range')
    if not body:raise Rejected('other_translation_failure','translator returned no body')
    if 'RECOMP_UNIMPL'in body or '/* FAILED:'in body:raise Rejected('unsupported_instruction',str(ft.lifter.unimplemented))
    if re.search(r'unknown flag|cannot (?:make|compute).*condition',body,re.I):raise Rejected('unsupported_flag_semantics','unresolved flag/condition output')
    body=setjmp_frames(body)
    if a in fast and not dll:body=fast_function(body,shadow=a in shadow)  # tools/pipeline/fast_functions.py
    if a in hot and not dll:body=hot_function(body,a)  # placement in the Switch build's hot code
    write(source,body);record.update(status='translated',source_sha256=V.digest(source),category=None)
   except Exception as e:record.update(category=getattr(e,'category','other_translation_failure'),reason=str(e))
   record['db_dependencies']=db.closure();record['abi_dependencies']=abi.closure();save(meta,record)
  result=dict(record,abi_status='heuristic',runtime_boundaries=[site for site in boundary_sites if a<=site<a+r['size']]);results.append(result)
  if record['status']=='translated':bodies.append((a,db[a]['name'],source.read_text()))
 # Missing direct targets get only a named nonreturning boundary, never replacement logic.
 targets={x['target']for r in rows for x in r['calls']}|{r['tail_target']for r in rows if r['tail_target']is not None}
 defined={a for a,_,_ in bodies};guards=[]
 for a in sorted(targets-defined):
  name='sub_%08X'%a;body='void %s(void){psychonauts_bulk_stop(0x%08Xu,0x%08Xu);}\n'%(name,a,a);guards.append((a,name,body))
 save(out/'translations.json',dict(functions=results,guarded_targets=[a for a,_,_ in guards],successes=len(bodies),failures=dict(collections.Counter(r['category']for r in results if r['status']!='translated')),environment_key=env,cache=dict(hits=hits,misses=misses,invalidation_reasons=dict(invalidations))))
 return bodies+guards,dict(seconds=time.monotonic()-start,hits=hits,misses=misses,invalidation_reasons=dict(invalidations),translated=len(bodies),guards=len(guards),generated_bytes=sum(len(s.encode())for _,_,s in bodies),failures=dict(collections.Counter(r['category']for r in results if r['status']!='translated')))
def artifact_metrics(out,target,optimizations):
 from tools.pipeline.arm64_audit import target_settings
 compiler=target_settings(target)[0];metrics={}
 for opt in optimizations:
  linked=out/('psychonauts-'+target+'-'+opt+'.o');archive=out/('libpsychonauts-'+target+'-'+opt+'.a')
  size_tool=V.command([compiler,'-print-prog-name=size'],out).strip();nm=V.command([compiler,'-print-prog-name=nm'],out).strip()
  sections={}
  for line in V.command([size_tool,'-A',linked],out).splitlines():
   fields=line.split()
   if len(fields)==3 and fields[0].startswith('.')and fields[1].isdigit():sections[fields[0]]=int(fields[1])
  undefined=sorted({line.split()[-1]for line in V.command([nm,'-u',linked],out).splitlines()if line.strip()})
  metrics[opt]=dict(archive_bytes=archive.stat().st_size,relocatable_bytes=linked.stat().st_size,sections=sections,undefined_symbols=undefined,limitation='Reusable static objects, not a whole-game executable/NRO. Host runtime and explicit stop boundaries still require integration; text size is not execution validation.')
 return metrics
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('--output',type=Path,default=DEFAULT);p.add_argument('--discover-only',action='store_true');p.add_argument('--translate-only',action='store_true');p.add_argument('--targets',nargs='+',choices=('native','aarch64','switch'),default=['native','aarch64']);p.add_argument('--optimizations',nargs='+',choices=('O0','O2'),default=['O2']);p.add_argument('--feedback-only',action='store_true');p.add_argument('--trace-engine',action='store_true');p.add_argument('--advance-engine',action='store_true');p.add_argument('--validate-engine',action='store_true');p.add_argument('--engine-profile',type=Path);p.add_argument('--unit-bytes',type=int,default=16384);p.add_argument('--live-calls',action='store_true',help='keep imported and indirect calls as run-time dispatch instead of stops (roadmap M2); use with a separate --output');args=p.parse_args()
 if args.live_calls and args.output.resolve()==DEFAULT.resolve():p.error('--live-calls must not overwrite the preserved whole-game build; give --output')
 out=destination(args.output);began=time.monotonic()
 for repo,pin in ((R.DECOMP,R.MAP_REVISION),(S.SH2,S.PIN)):
  if V.command(['git','-C',repo,'rev-parse','HEAD'],V.ROOT).strip()!=pin:raise ValueError('Pinned reference changed')
 data=R.verify_input();catalog,discovery=discover(data,out,quarantine=args.live_calls);report=dict(candidates=len(catalog['candidates']),verified_entries=len(catalog['functions']),rejections=dict(collections.Counter(r['category']for r in catalog['rejected'])),discovery=discovery,executed_coverage=None)
 if not args.discover_only and not args.feedback_only:
  bodies,report['translation']=translate(catalog,out,live_calls=args.live_calls)
  if not args.translate_only:
   from tools.validation import validate_sh2_calls as C
   preamble='\n_Noreturn void psychonauts_bulk_stop(uint32_t site,uint32_t target);\n'
   if args.live_calls:
    preamble += (
        'void psychonauts_cpp_cpuid(uint32_t site);\n'
        'void psychonauts_timing_begin(uint32_t site);\n'
        'void psychonauts_timing_end(uint32_t site);\n'
    )
   report['compilation']={}
   for target in args.targets:
    stage=time.monotonic();C.compile_group(bodies,S.load_backend()[1],out/'objects','',target=target,preamble=preamble,incremental=True,library=True,unit_bytes=args.unit_bytes,optimizations=tuple(args.optimizations),keep_going=True)
    stats=json.loads((out/'objects'/('build-cache-'+target+'.json')).read_text());stats.pop('object_keys',None);stats.pop('source_keys',None);stats['wall_seconds']=time.monotonic()-stage
    translated_addresses={a for a,_,_ in bodies[:report['translation']['translated']]}
    stats['recompiled_functions']={opt:len(set(addresses)&translated_addresses)for opt,addresses in stats.get('recompiled_function_addresses',{}).items()};stats['successfully_compiled_functions']={opt:len(set(addresses)&translated_addresses)for opt,addresses in stats['compiled_addresses'].items()};stats['artifacts']=artifact_metrics(out/'objects',target,args.optimizations);report['compilation'][target]=stats
 from tools.pipeline import runtime_inventory as inventory
 feedback=None
 if args.trace_engine or args.advance_engine or args.feedback_only:
  from tools.pipeline.engine_feedback import run
  feedback=run(out,catalog,advance=args.advance_engine,validate=args.validate_engine,profile=args.engine_profile);report['executed_coverage']=feedback['compiled_coverage_vs_executed']
 dependencies=inventory.imports(catalog,out,feedback);graphics=inventory.graphics(out);report['dependencies']=dict(imports=len(dependencies['imports']),observed=dependencies['observed_api_count']);report['graphics']=dict(ambiguous_shader_candidates=graphics['unknown_or_ambiguous_candidates'])
 report['wall_seconds']=time.monotonic()-began;save(out/('report-engine.json'if args.feedback_only else'report.json'),report);print(json.dumps({k:v for k,v in report.items()if k!='compilation'},indent=2))
if __name__=='__main__':main()
