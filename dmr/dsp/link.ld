/* TH-D74 DSP patch layout.
 *  L2FREE  0x11834000-0x1183FFFF : verified unused L2 SRAM (fast)  -> RX, hook, entry, synth render, osc banks, libgcc
 *  DDRFREE 0xC2026000-0xC209FFDF : unused tail of the DSP image window (loaded at boot) -> mbelib decode, tables
 *  HIFREE  0xC20B8000-0xC20BFFFF : DDR above the image window, never written by stock code (2026-12-13: the whole
 *          0xC20A0000-0xC20C7FFF still held its power-up content after hours of use, no stock pointers into
 *          0xC20A0000-0xC20BFFFF in the ARM or DSP image) -> the two stacks only (no load, no zeroing needed).
 *  HIBSS   0xC20B0000-0xC20B7FFF : same window -> the Codec2 arena (c2_alloc.c zeroes what it hands out).
 *  HIRX    0xC20A0000-0xC20AFFFF : same window, not loaded or zeroed -> state whose init clears or fills it in full
 *          before any use (all from init_all): the DMR/YSF/NXDN/M17/P25/POCSAG receivers, the Golay and BCH
 *          tables (built on first use). 2026-12-20: moved out of DDRFREE, which was full; the former canary
 *          0xC20A0000-0xC20A7FFF is now part of it.
 * Cross-region calls use -mlong-calls. */
MEMORY
{
  L2FREE  (rwx) : ORIGIN = 0x11834000, LENGTH = 0xC000
  DDRFREE (rwx) : ORIGIN = 0xC2026000, LENGTH = 0x79FE0
  HIRX    (rw)  : ORIGIN = 0xC20A0000, LENGTH = 0x10000
  HIBSS   (rw)  : ORIGIN = 0xC20B0000, LENGTH = 0x8000
  HIFREE  (rw)  : ORIGIN = 0xC20B8000, LENGTH = 0x8000
}
ENTRY(dmr_hook)
orig_feeder = 0x11815420;
SECTIONS
{
  .l2text : {
    *entry.o(.text) *hook.o(.text .text.*) *dmr_rx.o(.text .text.*) *(.l2text)
    /* per-frame vocoder code: cold L1P from DDR cost ~50k cycles/stage -> keep in L2 */
    *(.text.mbe_decodeAmbe2450Parms) *(.text.mbe_spectralAmpEnhance) *(.text.mbe_moveMbeParms)
    *(.text.mbe_useLastMbeParms)
    *(.text.xombe_l2)    /* xombe's per-sample loops (xc_partial.ld) */
    *mini_libc.o(.text .text.m_sincosf .text.m_sinf .text.m_cosf)
    /* m_powf / m_logf / m_expf / m_sqrtf / m_fabsf / m_rand: per voice frame (not per block) -> DDR */
  } > L2FREE
  .l2rodata : { *dmr_rx.o(.rodata .rodata.* .const*) } > L2FREE     /* hook.o's constants: DDR (L2 is full) */
  .l2data   : { } > L2FREE
  /* data placement (L2 vs DDR) measured to make no difference (2026-12-11); L2 is kept for per-block code */
  .l2bss (NOLOAD) : { *entry.o(.bss) *(.l2bss) } > L2FREE
  __l2_end = .;

  .ddrtext   : { *(.ddrtext) *(.text .text.*) } > DDRFREE
  .ddrrodata : { *(.rodata .rodata.* .const .const.*) } > DDRFREE
  .ddrdata   : { *(.data .data.* .neardata .neardata.* .fardata .fardata.*) } > DDRFREE
  .ddrbss (NOLOAD) : { *(.ddrbss) *(.bss .bss.* .far .far.* COMMON) } > DDRFREE
  __ddr_end = .;
  .hirx (NOLOAD) : { *(.hirx) } > HIRX
  .hibss (NOLOAD) : { *(.hibss) } > HIBSS
  .histack (NOLOAD) : { *(.histack) } > HIFREE
  dmr_stack_top = dmr_stack + 0x4000;
  dmr_txstack_top = dmr_txstack + 0x4000;
  /DISCARD/ : { *(.comment) *(.c6xabi.attributes) *(.note*) }
}
