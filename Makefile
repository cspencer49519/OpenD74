# OpenD74: build both firmware images from your own stock V1.11 segments (see README, "Build").
#
#   make            -> build/opend74_dsp.bin (DATA_00E0, DSP) + build/opend74_fw.bin (FIRMWARE, ARM)
#   make dsp | arm  -> one of them
#   make patch     -> firmware/opend74.patch from those two images (what install.py uses; no Kenwood code inside)
#   make editor    -> codeplug editor at http://127.0.0.1:7474 (editor/)
#   make flash-dsp PORT=/dev/cu.usbmodemXXXX   (radio in programming mode: PTT + 1 at power-on)
#   make flash-arm PORT=/dev/cu.usbmodemXXXX
#
# These are the settings the release was tested with on the air. The DSP is always built clean
# (stale objects have produced boot loops).
PY        ?= .venv/bin/python
DSP_IMAGE ?= build/opend74_dsp.bin
FW_IMAGE  ?= build/opend74_fw.bin
LOGO      ?= --image boot_logo.jpg

# DV-mode 4FSK modulator gain/DC/high-pass per band, DMR wake-up/header/slot settings, test default target.
# TX_SWEEP: number of key-ups (since power-on) allowed to be digital; the stock default (8) is a test limit.
# Never add the calibration switches (TX_WAKE_SWEEP, TX_SHIFT_SWEEP, TX_DL_SWEEP, TX_B_SWEEP) here.
DSP_FLAGS := '-DTX_DV_K=1.68f,1.68f,1.68f,1.68f,1.68f,1.68f,1.68f,1.68f' '-DTX_DV_DC=0,0,0,0,0,0,0,0' \
             '-DTX_HPC_MS=0,0,0,0,0,0,0,0' '-DTX_WAKE=40' '-DTX_NHDR=10' '-DTX_DUP=1' '-DTX_SWEEP=100000' \
             '-DTX_FLCO=3' '-DTX_DST=9990u'
DSP_CALLP := --callp 1180bd8c=dmr_txmod --callp 1180bd78=dmr_txmod_dv

all: dsp arm

dsp:
	$(MAKE) -C dmr/dsp clean
	$(MAKE) -C dmr/dsp image IMAGE=../../$(DSP_IMAGE) EXTRA="$(DSP_FLAGS) $(DSP_DBG)" TXCALLP="$(DSP_CALLP)"
	$(PY) tools/thd74flash.py keycheck $(DSP_IMAGE)

arm:
	$(MAKE) -C dmr/arm -B debugimage EXTRA=-DCALLERID_DEBUG=1 LOGO="$(LOGO)" \
	    OUT=../../build/fw_cid_dbg.bin DBG_OUT=../../$(FW_IMAGE)
	$(PY) tools/thd74flash.py keycheck $(FW_IMAGE)

flash-dsp:
	@test -n "$(PORT)" || { echo "give PORT=/dev/cu.usbmodemXXXX"; exit 1; }
	$(PY) tools/thd74flash.py flashseg --port $(PORT) --segment DATA_00E0 --image $(DSP_IMAGE) --execute

flash-arm:
	@test -n "$(PORT)" || { echo "give PORT=/dev/cu.usbmodemXXXX"; exit 1; }
	$(PY) tools/thd74flash.py flashstock --port $(PORT) --firmware $(FW_IMAGE) --execute

patch:
	$(PY) tools/od74patch.py make re/v111 $(FW_IMAGE) $(DSP_IMAGE) firmware/opend74.patch

editor:
	$(PY) editor/editor.py

clean:
	$(MAKE) -C dmr/dsp clean
	$(MAKE) -C dmr/arm clean

.PHONY: all dsp arm flash-dsp flash-arm patch editor clean
