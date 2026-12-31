/* ARM caller-ID + main-screen code (callerid.c, ui.c): unused padding of the FIRMWARE image
 * (loaded to RAM at boot); debug CAT code follows at 0xC01A0000 */
MEMORY {
  PAD (rwx) : ORIGIN = 0xC0170000, LENGTH = 0x30000
  /* main screen (skin*.c: code, fonts, two 240x180 frame buffers); the image's 0xFF padding runs to 0xC0280000 */
  SKIN (rwx) : ORIGIN = 0xC01C0000, LENGTH = 0xC0000
}
ENTRY(dmr_dsp_handler)
SECTIONS
{
  .skin : { skin*.o(.text .text.* .rodata .rodata.* .data .data.*) } > SKIN
  .skin_bss : { skin*.o(.bss .bss.* COMMON) } > SKIN
  .text : { *(.text .text.*) } > PAD
  /* the 8-byte gap moves the strings: a pointer to one at 0xC0175D5A read as CR LF under every programming key
     (thd74flash.py keycheck); if keycheck fails again after a change, change the gap */
  .rodata : { . = ALIGN(8); . += 8; *(.rodata .rodata.*) } > PAD
  .data : { *(.data .data.*) } > PAD
  .bss : { *(.bss .bss.* COMMON) } > PAD
  /DISCARD/ : { *(.comment) *(.ARM.attributes) *(.note*) }
}
