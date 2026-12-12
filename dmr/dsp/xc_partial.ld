/* Partial link of the transcoder (mbelib-neo subset): merge into uniquely named sections so link.ld's
   by-name L2 placement of the original mbelib's functions (e.g. .text.mbe_decodeAmbe2450Parms) does not
   catch mbelib-neo's same-named functions; everything goes to DDR via the generic patterns. */
SECTIONS
{
  .text.xcode   : { *(.text .text.*) }
  .rodata.xcode : { *(.rodata .rodata.* .const .const.*) }
  .data.xcode   : { *(.data .data.* .neardata .neardata.* .fardata .fardata.*) }
  .bss.xcode    : { *(.bss .bss.* .far .far.* COMMON) }
}
