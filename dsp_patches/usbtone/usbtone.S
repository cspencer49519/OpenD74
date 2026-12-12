; TH-D74 DSP test patch: replace USB-audio feeder input with a 2 kHz square wave.
; Entry (redirected callp from 0x11804c54 / 0x1180b790):
;   A4 = ring descriptor, B4 = 24 x s16 source samples, B3 = return address.
; We substitute B4 with our constant table and tail-jump to the original feeder.
        .text
        .global usbtone_entry
usbtone_entry:
        mvkl    .S2     tone_table, b4
        mvkh    .S2     tone_table, b4
        b       .S2     orig_feeder         ; original feeder 0x11815420 (returns via B3)
        nop     5

        .data
        .align  4
        .global tone_table
tone_table:
        .short  8000,8000,8000,8000,8000,8000,8000,8000,8000,8000,8000,8000
        .short  -8000,-8000,-8000,-8000,-8000,-8000,-8000,-8000,-8000,-8000,-8000,-8000
