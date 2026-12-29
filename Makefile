PSPDEV ?= $(HOME)/pspdev
export PATH := $(PSPDEV)/bin:$(PATH)

DESMUME := third_party/desmume/desmume/src
# Write a .d file per object so header edits rebuild what includes them.
DEPFLAGS := -MMD -MP
INCLUDES := -Isrc/core -Isrc/core/compat -Isrc/core/jit -I$(DESMUME) -I$(DESMUME)/libretro-common/include -I$(DESMUME)/frontend/modules

CORE_SRCS := \
	$(DESMUME)/armcpu.cpp \
	$(DESMUME)/arm_instructions.cpp \
	$(DESMUME)/bios.cpp \
	$(DESMUME)/cp15.cpp \
	$(DESMUME)/commandline.cpp \
	$(DESMUME)/common.cpp \
	$(DESMUME)/debug.cpp \
	$(DESMUME)/driver.cpp \
	$(DESMUME)/Database.cpp \
	$(DESMUME)/emufile.cpp \
	$(DESMUME)/encrypt.cpp \
	$(DESMUME)/FIFO.cpp \
	$(DESMUME)/firmware.cpp \
	$(DESMUME)/GPU.cpp \
	$(DESMUME)/mc.cpp \
	$(DESMUME)/mic.cpp \
	$(DESMUME)/path.cpp \
	$(DESMUME)/readwrite.cpp \
	$(DESMUME)/wifi.cpp \
	$(DESMUME)/MMU.cpp \
	$(DESMUME)/NDSSystem.cpp \
	$(DESMUME)/ROMReader.cpp \
	$(DESMUME)/render3D.cpp \
	$(DESMUME)/rtc.cpp \
	$(DESMUME)/saves.cpp \
	$(DESMUME)/slot1.cpp \
	$(DESMUME)/slot2.cpp \
	$(DESMUME)/SPU.cpp \
	$(DESMUME)/matrix.cpp \
	$(DESMUME)/gfx3d.cpp \
	$(DESMUME)/thumb_instructions.cpp \
	$(DESMUME)/movie.cpp \
	$(DESMUME)/frontend/modules/Disassembler.cpp \
	$(DESMUME)/utils/advanscene.cpp \
	$(DESMUME)/utils/datetime.cpp \
	$(DESMUME)/utils/guid.cpp \
	$(DESMUME)/utils/emufat.cpp \
	$(DESMUME)/utils/fsnitro.cpp \
	$(DESMUME)/utils/xstring.cpp \
	$(DESMUME)/utils/decrypt/crc.cpp \
	$(DESMUME)/utils/decrypt/decrypt.cpp \
	$(DESMUME)/utils/decrypt/header.cpp \
	$(DESMUME)/utils/task.cpp \
	$(DESMUME)/utils/vfat.cpp \
	$(DESMUME)/utils/dlditool.cpp \
	$(DESMUME)/utils/libfat/cache.cpp \
	$(DESMUME)/utils/libfat/directory.cpp \
	$(DESMUME)/utils/libfat/disc.cpp \
	$(DESMUME)/utils/libfat/fatdir.cpp \
	$(DESMUME)/utils/libfat/fatfile.cpp \
	$(DESMUME)/utils/libfat/filetime.cpp \
	$(DESMUME)/utils/libfat/file_allocation_table.cpp \
	$(DESMUME)/utils/libfat/libfat.cpp \
	$(DESMUME)/utils/libfat/libfat_public_api.cpp \
	$(DESMUME)/utils/libfat/lock.cpp \
	$(DESMUME)/utils/libfat/partition.cpp \
	$(DESMUME)/utils/tinyxml/tinystr.cpp \
	$(DESMUME)/utils/tinyxml/tinyxml.cpp \
	$(DESMUME)/utils/tinyxml/tinyxmlerror.cpp \
	$(DESMUME)/utils/tinyxml/tinyxmlparser.cpp \
	$(DESMUME)/utils/colorspacehandler/colorspacehandler.cpp \
	$(DESMUME)/addons/slot2_auto.cpp \
	$(DESMUME)/addons/slot2_mpcf.cpp \
	$(DESMUME)/addons/slot2_paddle.cpp \
	$(DESMUME)/addons/slot2_gbagame.cpp \
	$(DESMUME)/addons/slot2_none.cpp \
	$(DESMUME)/addons/slot2_rumblepak.cpp \
	$(DESMUME)/addons/slot2_guitarGrip.cpp \
	$(DESMUME)/addons/slot2_hcv1000.cpp \
	$(DESMUME)/addons/slot2_expMemory.cpp \
	$(DESMUME)/addons/slot2_piano.cpp \
	$(DESMUME)/addons/slot2_passme.cpp \
	$(DESMUME)/addons/slot1_none.cpp \
	$(DESMUME)/addons/slot1_r4.cpp \
	$(DESMUME)/addons/slot1_retail_nand.cpp \
	$(DESMUME)/addons/slot1_retail_auto.cpp \
	$(DESMUME)/addons/slot1_retail_mcrom.cpp \
	$(DESMUME)/addons/slot1_retail_mcrom_debug.cpp \
	$(DESMUME)/addons/slot1comp_mc.cpp \
	$(DESMUME)/addons/slot1comp_rom.cpp \
	$(DESMUME)/addons/slot1comp_protocol.cpp \
	$(DESMUME)/cheatSystem.cpp \
	$(DESMUME)/texcache.cpp \
	$(DESMUME)/rasterize.cpp \
	$(DESMUME)/metaspu/metaspu.cpp \
	$(DESMUME)/metaspu/SndOut.cpp \
	$(DESMUME)/metaspu/Timestretcher.cpp \
	$(DESMUME)/metaspu/SoundTouch/SoundTouch.cpp \
	$(DESMUME)/metaspu/SoundTouch/FIFOSampleBuffer.cpp \
	$(DESMUME)/metaspu/SoundTouch/RateTransposer.cpp \
	$(DESMUME)/metaspu/SoundTouch/TDStretch.cpp \
	$(DESMUME)/metaspu/SoundTouch/FIRFilter.cpp \
	$(DESMUME)/metaspu/SoundTouch/AAFilter.cpp \
	$(DESMUME)/filter/2xsai.cpp \
	$(DESMUME)/filter/bilinear.cpp \
	$(DESMUME)/filter/deposterize.cpp \
	$(DESMUME)/filter/epx.cpp \
	$(DESMUME)/filter/hq2x.cpp \
	$(DESMUME)/filter/hq3x.cpp \
	$(DESMUME)/filter/hq4x.cpp \
	$(DESMUME)/filter/lq2x.cpp \
	$(DESMUME)/filter/scanline.cpp \
	$(DESMUME)/filter/videofilter.cpp \
	$(DESMUME)/filter/xbrz.cpp \
	$(DESMUME)/version.cpp \
	$(DESMUME)/libretro-common/compat/compat_getopt.c \
	$(DESMUME)/libretro-common/file/file_path.c \
	$(DESMUME)/libretro-common/compat/compat_strl.c \
	$(DESMUME)/libretro-common/features/features_cpu.c \
	$(DESMUME)/libretro-common/file/retro_dirent.c \
	$(DESMUME)/libretro-common/file/retro_stat.c \
	$(DESMUME)/libretro-common/rthreads/async_job.c \
	$(DESMUME)/libretro-common/rthreads/rsemaphore.c \
	$(DESMUME)/libretro-common/rthreads/rthreads.c \
	$(DESMUME)/libretro-common/encodings/encoding_utf.c \
	src/core/emu.cpp \
	src/core/hw_mark.cpp \
	src/core/rom_pager.cpp \
	src/core/psp_offload.cpp \
	src/core/psp_mmu.cpp \
	src/core/op_hist.cpp \
	src/core/jit/mips_jit.cpp \
	src/core/compat/soundtouch_cpu.cpp

HOST_CXX := clang++
HOST_CC := clang
HOST_FLAGS := $(DEPFLAGS) -O2 -g -std=c++14 -DLSB_FIRST -DDESMUME_COCOA -I/usr/include $(INCLUDES)
HOST_CFLAGS := $(DEPFLAGS) -O2 -g -DLSB_FIRST $(INCLUDES)
HOST_OBJS := $(patsubst %,build/host/%.o,$(CORE_SRCS))

.PHONY: all oracle homebrew psp clean compare hwbench

all: oracle homebrew psp

oracle: build/pspnds-oracle

homebrew: testdata/homebrew_pattern.nds

psp: build/psp/EBOOT.PBP

build/host/%.cpp.o: %.cpp
	@mkdir -p $(dir $@)
	$(HOST_CXX) $(HOST_FLAGS) -c $< -o $@

build/host/%.c.o: %.c
	@mkdir -p $(dir $@)
	$(HOST_CC) $(HOST_CFLAGS) -c $< -o $@

build/pspnds-oracle: $(HOST_OBJS) build/host/src/frontend/host/oracle.cpp.o
	$(HOST_CXX) $(HOST_FLAGS) $^ -o $@ -lz -lpcap -lpthread -framework CoreFoundation

build/host/src/frontend/host/oracle.cpp.o: src/frontend/host/oracle.cpp
	@mkdir -p $(dir $@)
	$(HOST_CXX) $(HOST_FLAGS) -c $< -o $@

testdata/homebrew_pattern.nds: tools/make_homebrew_rom.py tools/homebrew/arm9.c tools/homebrew/arm7.c tools/homebrew/start.s
	python3 tools/make_homebrew_rom.py

PSP_CXX := psp-g++
PSP_CC := psp-gcc
# ARM7_ON_ME=1 builds the unfinished ARM7-on-Media-Engine path. Run make clean
# when switching, since objects from both builds do not mix.
ARM7_ON_ME ?= 0
ifeq ($(ARM7_ON_ME),1)
ME_FLAGS := -DPSPNDS_ARM7_ON_ME
endif
PSP_FLAGS := $(DEPFLAGS) $(ME_FLAGS) -O2 -G0 -std=c++14 -DPSP -DHAVE_JIT -DPSPNDS_USE_ME -DHOST_32 -DLSB_FIRST -D_GNU_SOURCE -ffast-math -fexceptions -fno-rtti -fpermissive -include strings.h -include src/core/jit/jit_compat.h $(INCLUDES) -Isrc/frontend/psp -I$(PSPDEV)/psp/include -I$(PSPDEV)/psp/sdk/include
PSP_HOT_FLAGS := $(DEPFLAGS) $(ME_FLAGS) -O3 -G0 -std=c++14 -DPSP -DHAVE_JIT -DPSPNDS_USE_ME -DHOST_32 -DLSB_FIRST -D_GNU_SOURCE -ffast-math -fexceptions -fno-rtti -fpermissive -include strings.h -include src/core/jit/jit_compat.h $(INCLUDES) -Isrc/frontend/psp -I$(PSPDEV)/psp/include -I$(PSPDEV)/psp/sdk/include
PSP_CFLAGS := $(DEPFLAGS) -O2 -G0 -DPSP -DHOST_32 -DLSB_FIRST $(INCLUDES) -I$(PSPDEV)/psp/include -I$(PSPDEV)/psp/sdk/include
PSP_CORE_SRCS := $(CORE_SRCS) src/core/jit/arm_jit.cpp src/core/jit/blockdecoder.cpp src/core/jit/jit_cycles.cpp src/core/jit/jit_hot.cpp src/core/jit/idle_skip.cpp src/core/jit/mips_code_emiter.cpp src/core/compat/pcap_stub.cpp src/frontend/psp/sound.cpp src/frontend/psp/gu_display.cpp src/frontend/psp/ge_render2d.cpp src/frontend/psp/ge_render3d.cpp src/frontend/psp/vfpu_ops.cpp src/frontend/psp/me_audio.cpp src/frontend/psp/me_worker.cpp src/frontend/psp/rom_browser.cpp src/frontend/psp/ui_config.cpp src/frontend/psp/pad_map.cpp src/frontend/psp/ui_draw.cpp src/frontend/psp/ui_settings.cpp src/frontend/psp/ui.cpp
PSP_ASM_SRCS := src/core/jit/DisableFPUExceptions.S src/core/jit/arm_jit_dispatch.S src/core/jit/arm_jit_run.S
PSP_OBJS := $(patsubst %,build/psp/%.o,$(PSP_CORE_SRCS)) $(patsubst %,build/psp/%.o,$(PSP_ASM_SRCS))

build/psp/%.cpp.o: %.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/GPU.cpp.o: third_party/desmume/desmume/src/GPU.cpp third_party/desmume/desmume/src/GPU_Operations.cpp third_party/desmume/desmume/src/GPU_Operations.h
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/rasterize.cpp.o: third_party/desmume/desmume/src/rasterize.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/arm_instructions.cpp.o: third_party/desmume/desmume/src/arm_instructions.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/thumb_instructions.cpp.o: third_party/desmume/desmume/src/thumb_instructions.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/MMU.cpp.o: third_party/desmume/desmume/src/MMU.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/NDSSystem.cpp.o: third_party/desmume/desmume/src/NDSSystem.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/jit/arm_jit.cpp.o: src/core/jit/arm_jit.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/jit/blockdecoder.cpp.o: src/core/jit/blockdecoder.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/jit/jit_cycles.cpp.o: src/core/jit/jit_cycles.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/jit/idle_skip.cpp.o: src/core/jit/idle_skip.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/jit/jit_hot.cpp.o: src/core/jit/jit_hot.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/third_party/desmume/desmume/src/armcpu.cpp.o: third_party/desmume/desmume/src/armcpu.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/core/psp_offload.cpp.o: src/core/psp_offload.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/src/frontend/psp/me_worker.cpp.o: src/frontend/psp/me_worker.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_HOT_FLAGS) -c $< -o $@

build/psp/%.c.o: %.c
	@mkdir -p $(dir $@)
	$(PSP_CC) $(PSP_CFLAGS) -c $< -o $@

build/psp/%.S.o: %.S
	@mkdir -p $(dir $@)
	$(PSP_CC) $(PSP_CFLAGS) -c $< -o $@

build/psp/src/frontend/psp/ui_draw.cpp.o: src/frontend/psp/ui_draw.cpp src/frontend/psp/ui_font.h
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_FLAGS) -c $< -o $@

build/psp/src/frontend/psp/main.cpp.o: src/frontend/psp/main.cpp
	@mkdir -p $(dir $@)
	$(PSP_CXX) $(PSP_FLAGS) -c $< -o $@

build/psp/pspnds.elf: $(PSP_OBJS) build/psp/src/frontend/psp/main.cpp.o
	$(PSP_CXX) $(PSP_FLAGS) $^ -o $@ -L$(PSPDEV)/psp/sdk/lib -lpspdebug -lpspgu -lpspgum -lpspge -lpspctrl -lpspdisplay -lpspaudio -lpspvfpu -lme-core -lpsppower -lpsprtc -lpspsdk -lpthread -lz

build/psp/EBOOT.PBP: build/psp/pspnds.elf
	psp-fixup-imports $<
	mksfoex -d MEMSIZE=1 "PSPNDS" build/psp/PARAM.SFO
	pack-pbp $@ build/psp/PARAM.SFO NULL NULL NULL NULL NULL $< NULL

compare: oracle homebrew
	./build/pspnds-oracle testdata/homebrew_pattern.nds --frames 30 --out build/oracle-out

hwbench: psp homebrew
	./tools/psp/pack_hwbench.sh

-include $(HOST_OBJS:.o=.d) build/host/src/frontend/host/oracle.cpp.d
-include $(PSP_OBJS:.o=.d) build/psp/src/frontend/psp/main.cpp.d

# version.cpp wants this header on macOS. DeSmuME's own build scripts generate
# it, so a fresh clone does not have one.
build/host/gen/scmrev.h:
	mkdir -p $(dir $@)
	printf '#define SCM_DESC_STR "pspnds"\n#define SCM_BRANCH_STR ""\n#define SCM_REV_STR ""\n#define SCM_COMMITS_AHEAD_MASTER 0\n' > $@

build/host/third_party/desmume/desmume/src/version.cpp.o: build/host/gen/scmrev.h
build/host/third_party/desmume/desmume/src/version.cpp.o: HOST_FLAGS += -Ibuild/host/gen

clean:
	rm -rf build testdata/homebrew_pattern.nds
