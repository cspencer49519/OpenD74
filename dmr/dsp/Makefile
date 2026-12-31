# TH-D74 DSP DMR receiver patch.
#   make            -> dmr_hook.elf
#   make image      -> $(IMAGE): stock DATA_00E0 + patch + 3 CALLP redirects
#   make image EXTRA=-DDMR_STATUS=0   (no USB status packets)
#   make image EXTRA=-DDMR_TAP_BAND=1 (debug: USB = band B discriminator channel)
# Flash: python3 ../../tools/thd74flash.py flashseg --segment DATA_00E0 --image $(IMAGE) --port /dev/cu.usbmodemXXXX --execute
ROOT   := ../..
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
OBJS   := entry.o hook.o dmr_rx.o dmr_tx.o ysf_rx.o ysf_tx.o golay24.o nxdn_rx.o nxdn_tx.o k5.o pocsag_rx.o m17.o m17_rx.o m17_tx.o voc.o mbelib.o ambe3600x2450.o ecc.o mini_libc.o p25_rx.o imbe.o p25_tx.o imbe_enc.o

# D-STAR -> AMBE+2 transcoder (GPL-2.0-or-later, mbelib-neo subset in ../vocoder/neo): XCODE=0 leaves it out.
XCODE  ?= 1
NEO    := ../vocoder/neo
XC_VISITS ?= 2
XC_SRC := ../vocoder/xcode/ambe_xcode.c ../vocoder/xcode/ambe_xcode_floor.c ../vocoder/xcode/ambe_xcode_search.c ../vocoder/xcode/ambe_xcode_encoder.c ../vocoder/xcode/xc_dsp.c \
          $(addprefix $(NEO)/src/,ambe_common.c ambe3600x2400.c ambe3600x2450.c dstar_frame.c ecc.c ecc_const.c mbelib.c)
XC_CFLAGS := $(filter-out -Wall,$(CFLAGS)) -w -DXC_SHARED_AMBE_TABLES -ffunction-sections -fdata-sections -D__thread= -DXC_REFINE_VISITS=$(XC_VISITS) \
          -I../vocoder/xcode/xc_sys -I$(NEO)/include -I$(NEO)/internal -I../vocoder
XC_KEEP := xc_init xc_set_model_only xc_model xc_set_gain xc_stats xc_busy xc_stage xc_start xc_step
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

ifeq ($(XCODE),1)
XCODE_O := xcode.o
CFLAGS += -DDMR_XCODE=1
endif
OBJS += $(XCODE_O) $(C2_O)
ifneq ($(M17),1)
CFLAGS += -DNO_M17
endif
vpath %.c .. ../vocoder

all: dmr_hook.elf

# -MMD -MP: header dependencies (a header change must rebuild every object that includes it - a stale object
# with an old struct layout corrupted memory on the radio, 2026-12-11)
%.o: %.c
	$(T)-gcc $(CFLAGS) -MMD -MP -ffunction-sections -c $< -o $@
# TX encoders for YSF / NXDN run once per frame (100 / 80 ms): size over speed (the DDR window is full)
ysf_tx.o nxdn_tx.o p25_tx.o imbe_enc.o: CFLAGS += -Os
entry.o: entry.S
	$(T)-as -mlittle-endian -march=c674x $< -o $@

xc/%.o: ../vocoder/xcode/%.c
	@mkdir -p xc
	$(T)-gcc $(XC_CFLAGS) -MMD -MP -c $< -o $@
xc/%.o: $(NEO)/src/%.c
	@mkdir -p xc
	$(T)-gcc $(XC_CFLAGS) -MMD -MP -c $< -o $@
XC_OBJS := $(addprefix xc/,$(notdir $(XC_SRC:.c=.o)))
xcode.o: $(XC_OBJS) xc_partial.ld
	$(T)-ld -r --gc-sections $(addprefix -u ,$(XC_KEEP)) -T xc_partial.ld -o xcode_full.o $(XC_OBJS)
	$(T)-objcopy $(addprefix --keep-global-symbol=,$(XC_KEEP)) xcode_full.o $@
	@$(T)-size $@

dmr_hook.elf: $(OBJS) link.ld
	$(T)-gcc -mlittle-endian -nostdlib -T link.ld -o $@ $(OBJS) -lgcc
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
	rm -rf *.o *.d *.elf xc c2 c2codec.o c2codec_full.o xcode_full.o
.PHONY: all image clean

-include $(wildcard *.d xc/*.d c2/*.d)
