orig_feeder = 0x11815420;
SECTIONS
{
  . = 0x1183F000;
  .text : { *(.text) }
  . = 0x1183F100;
  .data : { *(.data) }
}
