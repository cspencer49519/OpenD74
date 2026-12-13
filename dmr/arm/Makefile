CC = arm-none-eabi-gcc
CFLAGS = -mcpu=arm926ej-s -mthumb -mthumb-interwork -Os -ffreestanding -fno-builtin -nostdlib -Wall $(EXTRA)
STOCK_FW ?= ../../re/v111/00_FIRMWARE_00200000.bin
# base image: the stock V1.11 FIRMWARE segment
BASE_FW ?= $(STOCK_FW)
OUT ?= ../../build/fw_callerid.bin

# power-on logo: full screen 240x180 (logo.c + tools/boot_logo.py --full). LOGO is boot_logo.py's source
# option: default boot_logo.jpg (OpenD74, 480x360 -> 240x180); LOGO="--image /path/logo.png" (240x180) or
# LOGO="--text N0CALL" to override; LOGO= keeps the stock KENWOOD logo
LOGO ?= --image boot_logo.jpg
LOGO_BIN ?= ../../build/logo_full.raw
PYV  ?= ../../.venv/bin/python
LOGO_OBJ   = $(if $(strip $(LOGO)),logo.o)
LOGO_PATCH = $(if $(strip $(LOGO)),--bl c006270e=boot_logo:c00a8c14)

callerid.elf: callerid.c ui.c menu.c sdlook.c version.c trim.c walk.c logo.c link.ld $(BASE_FW)
	$(if $(strip $(LOGO)),$(PYV) ../../tools/boot_logo.py --full $(LOGO_BIN) $(LOGO))
	$(if $(strip $(LOGO)),$(CC) $(CFLAGS) '-DLOGO_BIN="$(LOGO_BIN)"' -c logo.c -o logo.o)
	$(CC) $(CFLAGS) -DUI_LINES -c callerid.c -o callerid.o
	$(CC) $(CFLAGS) -c ui.c -o ui.o
	$(CC) $(CFLAGS) '-DMENU_SRC="$(BASE_FW)"' -c menu.c -o menu.o
	$(CC) $(CFLAGS) -c sdlook.c -o sdlook.o
	$(CC) $(CFLAGS) -c version.c -o version.o
	$(CC) $(CFLAGS) '-DMENU_SRC="$(BASE_FW)"' -c trim.c -o trim.o
	$(CC) $(CFLAGS) -c walk.c -o walk.o
	$(CC) -mcpu=arm926ej-s -mthumb -nostdlib -T link.ld -Wl,--no-warn-rwx-segments -o $@ callerid.o ui.o menu.o sdlook.o version.o trim.o walk.o $(LOGO_OBJ) -lgcc

# handler-table entry 92 (DSP-message handler) 0xc00c2cc9 -> dmr_dsp_handler
# main-screen layout (ui.c, see re/ui_layout_notes.md):
#  0xC013DB98 / 0xC013DBB8: INACTIVE region table, layout 1 (empty in stock) -> single-band strip regions
#  0xC013D384 / 3AC / 564 / 58C: ACTIVE A L4, A L5, B L4, B L5 idx 4 (empty) -> dual-mode call line
#  0xC002EDBC/C8/D4/E0: UI inactive-kind redraw entries 0xA..0xD (single-band panes) -> single_strip
#  0xC002ED50 + 12*(k-1), k = 1..9: inactive-kind redraw entries (dual mode) -> dual_inactive
UI_PATCHES = --word c013db98=strip_a:00000000 --word c013dbb8=strip_b:00000000 \
	--word c013d384=dv_call_a4:00000000 --word c013d3ac=dv_call_a5:00000000 \
	--word c013d564=dv_call_b4:00000000 --word c013d58c=dv_call_b5:00000000 \
	--ptr c002edbc=single_strip:c002ef3b --ptr c002edc8=single_strip:c002ef75 \
	--ptr c002edd4=single_strip:c002ef97 --ptr c002ede0=single_strip:c002efb9 \
	$(foreach a,c002ed50 c002ed5c c002ed68 c002ed74 c002ed80 c002ed8c c002ed98 c002eda4 c002edb0,--ptr $(a)=dual_inactive:c0053aa9)
# DMR ID / NXDN ID menu items (menu.c, see re/menu_notes.md option A): Configuration > System > 993 / 994 / 995 (DMR ID, NXDN ID, Pager RIC), new items 201..203
#  item table 0xC012F138 relocated: 6 literals + 2 adr->ldr (+ the old table's first word as their literal),
#  count bounds 201->202 / wrap 200->201, System subgroup 3->4 items; text-editor map via a literal; editor
#  descriptor 41; label getter 0xC0000238 hooked (ldr r3,[pc,#0]; bx r3; .word t0_label)
MENU_PATCHES = $(foreach a,c003ed58 c005f150 c0069a7c c0088034 c012ea2c c012ef2c,--word $(a)=menu_items:c012f138) \
	--half c012f0f0=4911:a111 --half c012f118=4807:a007 --word c012f138=menu_items:00050036 \
	--half c012f106=2dce:2dc9 --half c012ed3c=2dce:2dc9 --half c012ed42=22cd:22c8 --half c0150430=0008:0003 \
	--half c005e5f8=4b06:a306 --word c005e614=str_map:00010099 \
	--half c0060574=7f08:7f00 --ptr c0060578=dmrid_get:00000000 --ptr c006057c=dmrid_set:00000000 \
	--word c0060580=dig_cs1:00000000 --word c0060584=dig_cs2:00000000 \
	--half c0060588=7f05:7f00 --ptr c006058c=nxdnid_get:00000000 --ptr c0060590=nxdnid_set:00000000 \
	--word c0060594=dig_cs1:00000000 --word c0060598=dig_cs2:00000000 \
	--half c006059c=7f07:7f00 --ptr c00605a0=ric_get:00000000 --ptr c00605a4=ric_set:00000000 \
	--word c00605a8=dig_cs1:00000000 --word c00605ac=dig_cs2:00000000 \
	--half c0000238=4b00:b538 --half c000023a=4718:0004 --ptr c000023c=t0_label:f00f000d \
	--bl c005eba2=ed_key:c005f5c8
# SD DMR-ID lookup (sdlook.c): Fs task main loop's dispatcher call -> fs_hook (handles 0x01208001, else stock)
SD_PATCHES = --bl c01644b8=fs_hook:c007fef0
# digital TX frequency trim (trim.c): TX-on frequency call, list editor 130 for menu item 204 (996)
#  bl @ 0xC00C561E (TX on: c00632c4(hz, band)) -> tx_freq; item->editor lookup c003dea0 and T1 option text c0003d54
#  replaced (ldr r3,[pc,#0]; bx r3; .word fn); list-editor descriptor table 0xC003ED5C relocated (5 literals)
TRIM_PATCHES = --bl c00c561e=tx_freq:c00632c4 --bl c00c582c=tx_off:c00c5898 \
	--half c003dea0=4b00:b430 --half c003dea2=4718:0001 --ptr c003dea4=le_lookup:00102200 \
	--half c0003d54=4b00:b538 --half c0003d56=4718:0004 --ptr c0003d58=t1_text:f00b000d \
	$(foreach a,c003e180 c003e354 c003e808 c003e86c c003ed50,--word $(a)=le_desc:c003ed5c) \
	--half c003eb28=4b8c:a38c --half c003ecec=481b:a01b --word c003ed5c=le_desc:5f000700
#  (two functions address the table with adr: they become ldr from the old table's first word, which now holds le_desc)
# stock beeps on digital channels (walk.c): count tone-on / tone-off in the DSP-control task (handlers 151 / 152 of
# table 0xC0119EE8) so the DSP can re-create beeps its speaker override would erase
BEEP_PATCHES = --ptr c011a144=beep_on:c00c2d21 --ptr c011a148=beep_off:c00c2d33
# version shown on the radio (version.c): version getter c006a72c -> ldr r3,[pc,#0]; bx r3; .word fw_version
VER_PATCHES = --half c006a72c=4b00:b57f --half c006a72e=4718:0006 --ptr c006a730=fw_version:24092500 \
	--bytes c00000a0=56302e303162202020202020202020:56312e31312e303030202020202020 \
	--bl c002b0d2=stock_version:c0027a50 --bl c00b6200=stock_version:c0027a50
# (header version field "V1.11.000" -> "V0.01b": bootloader "Current Version" + update-protocol compare;
#  CAT FV and c00b6200 keep reading "V1.11.000" through stock_version)
image: callerid.elf
	python3 ../../tools/arm_patch.py $(BASE_FW) callerid.elf $(OUT) --ptr c011a058=dmr_dsp_handler:c00c2cc9 $(UI_PATCHES) $(MENU_PATCHES) $(SD_PATCHES) $(VER_PATCHES) $(TRIM_PATCHES) $(BEEP_PATCHES) $(LOGO_PATCH)

clean:
	rm -f callerid.o ui.o menu.o sdlook.o version.o trim.o walk.o logo.o callerid.elf debugcat.o debugcat.elf
.PHONY: image clean

# ---- debug CAT commands (ZV ZR ZW ZS ZT ZK ZE), installed on top of the caller-ID image
# relocated CAT table: dispatchers D1 (0xc002a6cc) / D2 (0xc002a798) load its address from the old table's first
# word (adr -> ldr literal, same offset) and compare against CAT_N (70 = 0x46); see re/cat_dispatch_notes.md
DBG_OUT ?= ../../build/fw_debugcat.bin
debugcat.elf: debugcat.c cat_stock.h debugcat.ld callerid.elf
	$(CC) $(CFLAGS) -c debugcat.c -o debugcat.o
	$(CC) -mcpu=arm926ej-s -mthumb -nostdlib -T debugcat.ld -Wl,--no-warn-rwx-segments -Wl,--just-symbols=callerid.elf -o $@ debugcat.o -lgcc

debugimage: image debugcat.elf
	python3 ../../tools/arm_patch.py $(OUT) debugcat.elf $(DBG_OUT) \
	    --half c002a71a=2d46:2d35 --half c002a720=4842:a042 \
	    --half c002a7d6=2c46:2c35 --half c002a7dc=4813:a013 \
	    --word c002a82c=cat_table:c00650d9
.PHONY: debugimage

