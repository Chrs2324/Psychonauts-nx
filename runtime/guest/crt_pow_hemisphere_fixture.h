/* Reached finite power domain; compute with libm, do not replay captured results. */
static int cpp_pow_hemisphere_apply(double stack[8],int *top,uint16_t control){
 static const uint32_t inputs[]={CPP_POW_HEMI_INPUTS};
 if(*top<0||*top>7||control!=0x27f||stack[*top]!=1.5)return 0;
 unsigned base_index=(*top+1)&7;double base=stack[base_index];union{double d;uint64_t u;}bits={.d=base};if(bits.u>>63)return 0;int found=0;
 for(unsigned i=0;i<16;i++){union{uint32_t u;float f;}v={inputs[i]};if(base==(double)v.f){found=1;break;}}
 if(!found)return 0;
 double result=pow(base,1.5);stack[base_index]=result;*top=(int)base_index;return 1;
}
#ifdef SH2_WHOLE_GAME
/* _CIpow in general (roadmap decision D6): ST(1) raised to ST(0) with the host math
 * library, for a positive finite base, a finite exponent and a finite non-zero result, in
 * 53-bit precision. The result may differ from msvcr90 in the last bit. Zero, negative,
 * infinite and NaN operands, and results that overflow (or underflow, outside builds with the
 * sound DLLs: below), go through the Microsoft error path, which is not implemented: they are
 * refused here. */
#ifdef SH2_SOUND_DLLS
static uint32_t cpp_crt_errno; /* crt_config_fixture.h (a tentative definition of the same variable) */
#endif
static int cpp_pow_host_apply(double stack[8], int *top, uint16_t control) {
    if (*top < 0 || *top > 7 || control != 0x27f) return 0;
    const unsigned base_index = (unsigned)(*top + 1) & 7u;
    const double base = stack[base_index], exponent = stack[*top];
    if (!(base > 0.0) || !isfinite(base) || !isfinite(exponent)) return 0;
    const double result = pow(base, exponent);
#ifdef SH2_SOUND_DLLS
    /* Underflow (the game's sound decay at 0x6AE631 once sound is on): +0 (0.1 to the power 2087),
       or a subnormal result (0.1 to the power 312.19, after the console slept for 13 minutes:
       owner's Switch 0.5.9-fix1 log, 2026-12-14), with errno ERANGE, as C defines it. That caller
       stores the result as a float (fstp dword at 0x6AE636), where both are +0. The Microsoft
       error path is not measured, so this is answered only in builds with the sound DLLs;
       elsewhere it still stops. */
    if (result == 0.0 || fpclassify(result) == FP_SUBNORMAL) {
        cpp_crt_errno = 34;
        stack[base_index] = result;
        *top = (int)base_index;
        return 1;
    }
#endif
    if (!isnormal(result)) return 0;
    stack[base_index] = result;
    *top = (int)base_index;
    return 1;
}
#endif
