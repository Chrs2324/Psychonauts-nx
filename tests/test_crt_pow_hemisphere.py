import json,os,subprocess,unittest,time
from pathlib import Path
from tools.contracts import crt_pow_hemisphere as C
from tools.pipeline.arm64_audit import target_settings
ROOT=Path(__file__).resolve().parents[1]
class HemispherePower(unittest.TestCase):
 def test_windows_reference_and_exact_domain_rejection(self):
  self.assertEqual(C.CAPTURE['hemisphere_cases'],'00000010')
  for value,i in C.ROWS.items():
   k=str(i).zfill(3);r=C.CAPTURE;bits=int(r['hemi_double_hi_'+k]+r['hemi_double_lo_'+k],16);mant=(((bits&((1<<52)-1))|(1<<52))<<11)if bits else 0;exponent=(((bits>>52)&2047)-1023+16383)if bits else 0
   self.assertEqual(C.reference((0xc000000000000000,0x3fff),value,0x27f),(mant,exponent))
  with self.assertRaises(ValueError):C.reference((0x8000000000000000,0x3fff),(0,0),0x27f)
 def test_native_arm64_results_stack_and_negatives(self):
  out=ROOT/'build/fixtures/phase49/pow-hemisphere';out.mkdir(exist_ok=True);r=C.CAPTURE;config=C.config()+'\n'
  config+='#define CPP_HEMI_FLOATS '+','.join('0x'+r['hemi_result_'+str(i).zfill(3)]+'u'for i in range(16))+'\n'
  config+='#define CPP_HEMI_DOUBLES '+','.join('0x'+r['hemi_double_hi_'+str(i).zfill(3)]+r['hemi_double_lo_'+str(i).zfill(3)]+'ull'for i in range(16))+'\n';header=out/'config.h';header.write_text(config);records=[];start=time.monotonic()
  for target in(('native','aarch64')if os.environ.get('PSYCHONAUTS_RUN_ARM64_TESTS')=='1'else('native',)):
   cc,flags,ld,runner=target_settings(target)
   for opt in('O0','O2'):
    binary=out/(target+'-'+opt);cmd=[cc,*flags,'-'+opt,'-std=c11','-include',str(header),'-I',str(ROOT/'tests/recomp'),str(ROOT/'tests/recomp/crt_pow_hemisphere_probe.c'),*ld,'-lm','-o',str(binary)]
    p=subprocess.run(cmd,capture_output=True,text=True);self.assertEqual(p.returncode,0,p.stderr);p=subprocess.run([*runner,str(binary)],capture_output=True,text=True,timeout=15);self.assertEqual(p.returncode,0,p.stdout+p.stderr);records.append(dict(target=target,opt=opt,command=cmd))
  (out/'result.json').write_text(json.dumps(dict(seconds=time.monotonic()-start,cases=records),indent=2)+'\n')
 def test_host_power_underflow(self):
  """Whole-game builds with the sound DLLs: a pow result that underflows (subnormal or +0) is
  answered with ERANGE; overflow and operands outside the domain still stop (crt_pow_host_probe.c)."""
  out=ROOT/'build/fixtures/phase49/pow-host';out.mkdir(parents=True,exist_ok=True);header=out/'config.h';header.write_text(C.config()+'\n')
  for target in(('native','aarch64')if os.environ.get('PSYCHONAUTS_RUN_ARM64_TESTS')=='1'else('native',)):
   cc,flags,ld,runner=target_settings(target)
   for opt in('O0','O2'):
    binary=out/(target+'-'+opt);cmd=[cc,*flags,'-'+opt,'-std=c11','-include',str(header),'-I',str(ROOT/'tests/recomp'),str(ROOT/'tests/recomp/crt_pow_host_probe.c'),*ld,'-lm','-o',str(binary)]
    p=subprocess.run(cmd,capture_output=True,text=True);self.assertEqual(p.returncode,0,p.stderr)
    p=subprocess.run([*runner,str(binary)],capture_output=True,text=True,timeout=15);self.assertEqual(p.returncode,0,'%s %s: exit %d %s'%(target,opt,p.returncode,p.stdout+p.stderr))
