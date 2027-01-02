# TH-D74 DSP DMR receiver patch.
#   make            -> dmr_hook.elf
#   make image      -> $(IMAGE): stock DATA_00E0 + patch + 3 CALLP redirects
#   make image EXTRA=-DDMR_STATUS=0   (no USB status packets)
#   make image EXTRA=-DDMR_TAP_BAND=1 (debug: USB = band B discriminator channel)
# Flash: python3 ../../tools/thd74flash.py flashseg --segment DATA_00E0 --image $(IMAGE) --port /dev/cu.usbmodemXXXX --execute
ROOT   := ../..
comma  := ,
T      ?= $(ROOT)/toolchain/bin/tic6x-elf
PY     ?= $(ROOT)/.venv/bin/python
STOCK  ?= $(ROOT)/re/v111/02_DATA_00E0_00e00000.bin
IMAGE  ?= $(ROOT)/build/dsp_dmr.bin
EXTRA  ?=
# DMR TX test: make image TXCALLP=--callp\ 1180bd8c=dmr_txmod
TXCALLP ?=
CFLAGS := -O3 -I../codec2 -ffast-math -mlong-calls -march=c674x -mlittle-endian -msdata=none \
          -ffreestanding -fno-common -Wall -Wno-unused-variable -Wno-unused-but-set-variable $(EXTRA)
# -msdata=none is mandatory: B14 is the stock firmware's data-page pointer.
OBJS   := entry.o hook.o dmr_rx.o dmr_tx.o t3.o ysf_rx.o ysf_tx.o golay24.o nxdn_rx.o nxdn_tx.o k5.o pocsag_rx.o m17.o m17_rx.o m17_tx.o voc.o agc.o ecc.o mini_libc.o p25_rx.o imbe.o p25_tx.o imbe_enc.o

# xombe (MIT, ../vocoder/xombe): the AMBE+2 receive decoder (voc.c) and the D-STAR -> AMBE+2 transcoder (xc.c), one
# partially linked object xombe.o exporting only the calls those make. XCODE=0 leaves the transcoder out.
XCODE  ?= 1
XO_DIR := ../vocoder/xombe/src
XO_SRC := $(addprefix $(XO_DIR)/,common/bits.c common/params.c common/tone_table.c common/version.c \
          common/voicing.c dec/conceal.c dec/decoder.c dec/model.c dec/dkern_float.c dec/enhance.c dec/smooth.c dec/synth_tone.c \
          dec/synth_unvoiced.c dec/synth_voiced.c dsp/biquad.c dsp/fft.c dsp/lcg.c dsp/window.c fec/golay.c \
          fec/interleave.c fec/pn.c fec/stats.c tables/dsp_tables.c tables/tables.c)
XO_KEEP := xombe__dec_init_dmr xombe__dec_init_model xombe_dec_half_step xombe_dec_set_errors xombe_dec_decision_get
ifeq ($(XCODE),1)
XO_SRC += $(wildcard $(XO_DIR)/dstar/*.c) $(wildcard $(XO_DIR)/enc/*.c) $(XO_DIR)/common/cquant.c \
          $(XO_DIR)/tables/dstar_tables.c $(XO_DIR)/tables/dstar_enc_tables.c ../vocoder/xc.c
XO_KEEP += xc_init xc_start xc_busy xc_step xc_set_model_only xc_set_gain_db xc_model xc_sub
CFLAGS += -DDMR_XCODE=1
endif
XO_OBJS := $(patsubst ../vocoder/%.c,xo/%.o,$(XO_SRC))
# Codec2 3200 (vendored subset ../codec2, LGPL-2.1) + staged decoder c2s (M17 voice): M17=0 leaves it out
M17    ?= 1
C2_SRC := $(addprefix ../codec2/,codec2.c quantise.c lsp.c interp.c phase.c sine.c nlp.c postfilter.c lpc.c kiss_fft.c \
          kiss_fftr.c codec2_fft.c codebookd.c pack.c c2s.c c2_alloc.c)
C2_CFLAGS := $(filter-out -Wall,$(CFLAGS)) -w -ffunction-sections -fdata-sections -DCODEC2_MODE_EN_DEFAULT=0 \
          -DCODEC2_MODE_3200_EN=1 -D__EMBEDDED__ -DC2_ARENA_BYTES=31232 -I../codec2/c2_sys -I../codec2 -I../vocoder
C2_KEEP := c2s_create c2s_reset c2s_push c2s_step c2s_render48 c2s_busy c2s_stat c2s_stage c2s_stage_kind c2s_enc_start c2s_enc_stop c2s_enc_pcm16k c2s_enc_step c2s_enc_stage c2s_enc_pop c2s_enc_stat c2s_enc_stage_kind
C2_OBJS := $(addprefix c2/,$(notdir $(C2_SRC:.c=.o)))
c2/%.o: ../codec2/%.c
	@mkdir -p c2
	$(T)-gcc $(C2_CFLAGS) -MMD -MP -c $< -o $@
c2codec.o: $(C2_OBJS) xc_partial.ld
	$(T)-ld -r --gc-sections $(addprefix -u ,$(C2_KEEP)) -T xc_partial.ld -o c2codec_full.o $(C2_OBJS)
	$(T)-objcopy $(addprefix --keep-global-symbol=,$(C2_KEEP)) c2codec_full.o $@
	@$(T)-size $@
ifeq ($(M17),1)
C2_O := c2codec.o
endif

OBJS += xombe.o $(C2_O)
CFLAGS += -I../vocoder/xombe/include
ifneq ($(M17),1)
CFLAGS += -DNO_M17
endif
vpath %.c .. ../vocoder

.DEFAULT_GOAL := all
all: dmr_hook.elf

# -MMD -MP: header dependencies (a header change must rebuild every object that includes it - a stale object
# with an old struct layout corrupted memory on the radio, 2026-12-11)
%.o: %.c
	$(T)-gcc $(CFLAGS) -MMD -MP -ffunction-sections -c $< -o $@
# TX encoders for YSF / NXDN run once per frame (100 / 80 ms): size over speed (the DDR window is full)
ysf_tx.o nxdn_tx.o p25_tx.o imbe_enc.o agc.o t3.o: CFLAGS += -Os
entry.o: entry.S
	$(T)-as -mlittle-endian -march=c674x $< -o $@

XO_CFLAGS := $(filter-out -Wall -O3,$(CFLAGS)) -O3 -w -std=gnu99 -ffunction-sections -fdata-sections -I../vocoder/dsp_sys \
          -I../vocoder/xombe/include -I../vocoder/xombe/src
xo/%.o: ../vocoder/%.c
	@mkdir -p $(dir $@)
	$(T)-gcc $(XO_CFLAGS) -MMD -MP -c $< -o $@
# --strip-unneeded: ld -r keeps the undefined symbols of the sections --gc-sections removed
xombe.o: $(XO_OBJS) xc_partial.ld
	$(T)-ld -r --gc-sections $(addprefix -u ,$(XO_KEEP)) -T xc_partial.ld -o xombe_full.o $(XO_OBJS)
	$(T)-objcopy --strip-unneeded $(addprefix --keep-global-symbol=,$(XO_KEEP)) xombe_full.o $@
	@$(T)-size $@

# --gc-sections drops unreferenced functions (mbelib's own synthesis, unused ECC variants: 8.5 KB, 2026-12-19); the CALLP
# targets are reached only through dsp_patch.py's redirects, so they are kept explicitly
CALLP_SYMS := dmr_hook dmr_txpack dstar_dec_a hr_hdr_w hr_end_w hr_loss_w af_gate_a af_gate_b
dmr_hook.elf: $(OBJS) link.ld
	$(T)-gcc -mlittle-endian -nostdlib -T link.ld -o $@ $(OBJS) -lgcc -Wl,--gc-sections $(addprefix -Wl$(comma)-u$(comma),$(CALLP_SYMS))
	@$(T)-nm $@ | grep -E "__l2_end|__ddr_end"
	@test "$$($(T)-objdump -d $@ | grep -cE '[ ,(*+-]b14([ ,)]|$$)')" = 0 || (echo "ERROR: B14 used"; exit 1)
	@test -z "$$($(T)-nm -u $@)" || (echo "ERROR: undefined symbols"; $(T)-nm -u $@; exit 1)

# 1180481c / 11804858: the mixer's band A / B AF-open getter calls -> entry.S af_gate_a / af_gate_b (our voice in the
# band AF input, research/mixer_inject.md); the third getter call 118049e0 (TX mic path) stays stock
image: dmr_hook.elf
	@mkdir -p $(dir $(IMAGE))
	$(PY) $(ROOT)/tools/dsp_patch.py $(STOCK) dmr_hook.elf $(IMAGE) \
	    --callp 11804c54=dmr_hook --callp 1180b790=dmr_hook --callp 11814ec0=dmr_txpack --callp 1180bb34=dstar_dec_a \
	    --callp 118115cc=hr_hdr_w --callp 11800498=hr_end_w --callp 11801880=hr_loss_w \
	    --callp 1180481c=af_gate_a --callp 11804858=af_gate_b $(TXCALLP)
	$(PY) $(ROOT)/tools/thd74flash.py flashseg --segment DATA_00E0 --image $(IMAGE) | head -1

clean:
	rm -rf *.o *.d *.elf c2 xo c2codec.o c2codec_full.o xombe_full.o
.PHONY: all image clean

-include $(wildcard *.d c2/*.d xo/*.d xo/*/*/*.d)
