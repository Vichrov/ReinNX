ifeq ($(strip $(DEVKITPRO)),)
$(error Set DEVKITPRO to the devkitPro installation directory)
endif
export DEVKITA64 ?= $(DEVKITPRO)/devkitA64
export PATH := $(DEVKITPRO)/tools/bin:$(DEVKITA64)/bin:$(PATH)
TOPDIR := $(abspath .)
include $(DEVKITPRO)/libnx/switch_rules
NAME := rein-nx
VERSION := $(strip $(file <VERSION))
OUT := build
PORT := $(DEVKITPRO)/portlibs/switch
NX := $(DEVKITPRO)/libnx
ARCH := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
BASE := $(ARCH) -ffile-prefix-map=$(TOPDIR)=/src/rein-nx -ffile-prefix-map=$(DEVKITPRO)=/opt/devkitpro -O2 -g -ffunction-sections -fdata-sections -D__SWITCH__ -Inative -Iruntime/include -Ivendor/nghttp2 -Ivendor/nghttp2/include -I$(NX)/include -I$(PORT)/include -I$(PORT)/include/SDL2
CXXFLAGS := $(BASE) -std=gnu++17
$(OUT)/native/main.o: CXXFLAGS += -DREIN_VERSION='"$(VERSION)"'
$(OUT)/native/main.o: VERSION
CFLAGS := $(BASE) -DHAVE_ARPA_INET_H=1 -DHAVE_NETINET_IN_H=1 -DHAVE_SYS_TIME_H=1 -DHAVE_UNISTD_H=1 -DHAVE_CLOCK_GETTIME=1
CPP := $(wildcard native/*.cpp runtime/source/*.cpp)
C := native/pad/controller_actions.c native/pad/controller_rules.c $(wildcard vendor/nghttp2/*.c) vendor/vln-audio/opensles.c
OBJECTS := $(OUT)/native/apb_switch.o $(CPP:%.cpp=$(OUT)/%.o) $(C:%.c=$(OUT)/%.o)
LIBS := -lmbedcrypto -llz4 -lSDL2_ttf -lSDL2_mixer -lSDL2 -lopusfile -lopus -lFLAC -lvorbisidec -logg -lmpg123 -lmodplug -lfreetype -lharfbuzz -lpng -lbz2 -lz -lminizip -lEGL -lGLESv2 -lglapi -ldrm_nouveau -lnx -lm
ICON := $(NX)/default_icon.jpg
FIXTURES := $(addprefix romfs/probe/,libprobe_base.so libprobe_plugin.so libprobe_tls.so)
.PHONY: all clean fixture
.DEFAULT_GOAL := all
all: $(OUT)/$(NAME).nro
fixture: $(FIXTURES)
$(FIXTURES) &: tools/build_fixture.sh $(wildcard tests/arm64/*)
	bash tools/build_fixture.sh
$(OUT)/%.o: %.cpp
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -MMD -MP -c $< -o $@
$(OUT)/%.o: %.c
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@
$(OUT)/$(NAME).elf: $(OBJECTS)
	$(CXX) $(ARCH) -specs=$(NX)/switch.specs -Wl,-Map,$(OUT)/$(NAME).map -Wl,--gc-sections $^ -L$(PORT)/lib -L$(NX)/lib -Wl,--start-group $(LIBS) -Wl,--end-group -o $@
$(OUT)/$(NAME).nacp: VERSION
	@mkdir -p $(@D)
	nacptool --create "NieR Re[in]carnation NX" "Rein NX / Aaronateataco (Viridite)" "$(VERSION)" $@
$(OUT)/$(NAME).nro: $(OUT)/$(NAME).elf $(OUT)/$(NAME).nacp $(FIXTURES) romfs/rnx.apb
	elf2nro $< $@ --icon=$(ICON) --nacp=$(OUT)/$(NAME).nacp --romfsdir=romfs
clean:
	rm -rf build
-include $(OBJECTS:.o=.d)

$(OUT)/native/apb_switch.o: native/apb_switch.S
	@mkdir -p $(@D)
	$(CC) $(ARCH) -c $< -o $@
.PHONY: apb
# "make apb" explicitly regenerates the embedded Go server. On a fresh
# checkout the NRO target builds it automatically. All other builds can
# reuse it, including a devkitPro-only build after the server stage.
romfs/rnx.apb:
	$(MAKE) apb
apb:
	@mkdir -p $(OUT) romfs
	cd bunker && python3 build.py ../build/rnx.pie && python3 pack.py ../build/rnx.pie ../romfs/rnx.apb
