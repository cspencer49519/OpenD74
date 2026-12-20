/* Partial links (xombe.o, c2codec.o): merge into uniquely named sections so link.ld's by-name L2 placement of
   the original mbelib's functions does not catch same-named ones in here; everything goes to DDR via the
   generic patterns, except the hot loops picked out below. */
SECTIONS
{
  /* xombe's per-sample loops (FFTs, voiced grains, output high-pass) and the biggest RX synthesis / FEC functions
     -> L2 by link.ld (2026-12-20: L2 freed by the IMBE rewrite; out of DDR, a step no longer stalls when the ARM
     loads data, e.g. the first menu open during a call clicked) */
  .text.xombe_l2 : { *(.text.xombe__irfft .text.xombe__rfft .text.xombe__rfft_packed .text.xombe__dk_add_grain
                       .text.xombe__dk_wavetable .text.xombe__hpf_step
                       .text.xombe__synth_voiced_a .text.xombe__synth_voiced_b .text.xombe__phases
                       .text.xombe__dk_unvoiced_inv .text.xombe__spectral_shape_ts .text.xombe__enhance
                       .text.xombe__golay23_decode) }
  .text.xcode   : { *(.text .text.*) }
  .rodata.xcode : { *(.rodata .rodata.* .const .const.*) }
  .data.xcode   : { *(.data .data.* .neardata .neardata.* .fardata .fardata.*) }
  .bss.xcode    : { *(.bss .bss.* .far .far.* COMMON) }
}
