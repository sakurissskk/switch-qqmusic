#---------------------------------------------------------------------------------
# QQ 音乐 for Nintendo Switch (Atmosphere homebrew)
#---------------------------------------------------------------------------------
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif
ifeq ($(strip $(DEVKITARM)),)
DEVKITARM := $(DEVKITPRO)/devkitARM
endif



APP_TITLE      := QQ音乐
APP_AUTHOR     := YG
APP_VERSION    := 0.3.0

TARGET         := switch-qqmusic
BUILD          := build
SOURCES        := src third_party
DATA           := romfs
INCLUDES       := src
INCLUDES       += third_party

ARCH           := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS         := -g -Wall -O2 -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS         += -D__SWITCH__ -DGLM_FORCE_SIZE_T_LENGTH
CXXFLAGS       := $(CFLAGS) -std=gnu++17 -fno-rtti -fno-exceptions
CXXFLAGS       += -Wno-unused-function -Wno-unused-variable
LDFLAGS        := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

# 链接顺序必须由依赖方到被依赖方：
#   SDL2_ttf -> harfbuzz -> freetype -> png16 -> z/bz2
#   curl -> mbedtls/mbedx509/mbedcrypto -> z
LIBS           := -lSDL2_ttf -lharfbuzz -lfreetype -lpng16 -lz -lbz2 \
                  -lSDL2 -lEGL -lglapi -ldrm_nouveau \
                  -lcurl -lmbedtls -lmbedx509 -lmbedcrypto \
                  -lnx -lm

LIBDIRS        := $(PORTLIBS) $(LIBNX)

# PORTLIBS 由 switch_rules 引入，但在 include 之前它还是空值，
# 所以这里挂一个延迟变量，取用时才求值。
PORTLIBS_DEPS   = $(PORTLIBS)

#---------------------------------------------------------------------------------
ifneq ($(BUILD),$(notdir $(CURDIR)))
#---------------------------------------------------------------------------------

export OUTPUT   := $(CURDIR)/$(TARGET)
export TOPDIR   := $(CURDIR)

export VPATH    := $(foreach dir,$(SOURCES),$(CURDIR)/$(dir)) \
                   $(foreach dir,$(DATA),$(CURDIR)/$(dir))

export DEPSDIR  := $(CURDIR)/$(BUILD)

CFILES          := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.c)))
CPPFILES        := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.cpp)))
SFILES          := $(foreach dir,$(SOURCES),$(notdir $(wildcard $(dir)/*.s)))

# romfs 里的资源由 --romfs 直接打包成 romfs 镜像，不参与 bin2o 链接，
# 所以 BINFILES 刻意留空：否则 cacert.pem 会被要求生成 cacert.pem.o。
BINFILES        :=

# 必须用延迟赋值 '='：此时 switch_rules 还没 include，CXX/CC 尚未指向
# aarch64-none-elf-g++，用 ':=' 会把宿主 g++ 固化进 LD，
# 链接阶段就会报 unrecognized command-line option '-mtp=soft'。
ifeq ($(strip $(CPPFILES)),)
export LD        = $(CC)
else
export LD        = $(CXX)
endif

export OFILES_BIN :=
export HFILES_BIN :=
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_SRC)

export INCLUDE    = $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                    $(foreach dir,$(PORTLIBS_DEPS) $(LIBNX),-I$(dir)/include) \
                    -I$(CURDIR)/$(BUILD)

export LIBPATHS   = $(foreach dir,$(PORTLIBS_DEPS) $(LIBNX),-L$(dir)/lib)

ifeq ($(wildcard $(TOPDIR)/icon.jpg),)
export APP_ICON   :=
else
export APP_ICON   := $(TOPDIR)/icon.jpg
endif
export NACPFLAGS  := --create-nacp

.PHONY: all clean $(BUILD)

all: $(BUILD)

$(BUILD):
	+@[ -d $@ ] || mkdir -p $@
	@$(MAKE) --no-print-directory -C $(BUILD) -f $(CURDIR)/Makefile

clean:
	@echo clean ...
	@rm -fr $(BUILD) $(TARGET).nro $(TARGET).nso $(TARGET).elf

#---------------------------------------------------------------------------------
else
#---------------------------------------------------------------------------------

DEPENDS := $(OFILES:.o=.d)

$(OUTPUT).nro: $(OUTPUT).elf $(OUTPUT).nacp
$(OUTPUT).elf: $(OFILES)
$(OFILES): $(HFILES_BIN)

-include $(DEPENDS)

endif
#---------------------------------------------------------------------------------

# switch_rules 负责设置 CXX/CC/AS 为交叉编译器（aarch64-none-elf-g++）、
# 并定义 %.o / %.elf / %.nro / %.nacp 的规则。必须放在本文件最后。
include $(DEVKITPRO)/libnx/switch_rules

#---------------------------------------------------------------------------------
# base_rules 的编译配方是：
#   $(CXX) -MMD -MP -MF ... $(CPPFLAGS) $(CXXFLAGS) -c $< -o $@
# 它只认 CPPFLAGS / CXXFLAGS，不认 INCLUDE。
# 所以 INCLUDE 必须显式并进 CPPFLAGS，且放在 include 之后，
# 这样 PORTLIBS（来自 switch_rules）已经就位，不会被任何 := 覆盖。
#---------------------------------------------------------------------------------
CPPFLAGS += $(INCLUDE)

# romfs 路径也放在 include 之后，用 TOPDIR（外层已 export）延迟展开，
# 避免子 make（cwd = build/）里 $(CURDIR)/romfs 指到 build/romfs。
# elf2nro 的 --romfs= 收的是「已构建好的 romfs 镜像文件」，
# 从目录现场构建要用 --romfsdir=。之前传目录给 --romfs，
# 于是报 "Failed to open input romfs!"。
NROFLAGS = --romfsdir=$(TOPDIR)/romfs --icon=$(TOPDIR)/icon.jpg --nacp=$(OUTPUT).nacp
