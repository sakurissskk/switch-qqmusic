#---------------------------------------------------------------------------------
# QQ 音乐 for Nintendo Switch (Atmosphere homebrew)
#---------------------------------------------------------------------------------
APP_TITLE      := QQ音乐
APP_AUTHOR     := YG
APP_VERSION    := 0.1.0

TARGET         := switch-qqmusic
BUILD          := build
SOURCES        := src third_party
DATA           := romfs
INCLUDES       := src third_party

ARCH           := -march=armv8-a+crc+crypto -mtune=cortex-a57 -mtp=soft -fPIE
CFLAGS         := -g -Wall -O2 -ffunction-sections $(ARCH) $(DEFINES)
CFLAGS         += -D__SWITCH__ -DGLM_FORCE_SIZE_T_LENGTH
CXXFLAGS       := $(CFLAGS) -std=gnu++17 -fno-rtti -fno-exceptions
LDFLAGS        := -specs=$(DEVKITPRO)/libnx/switch.specs -g $(ARCH) -Wl,-Map,$(notdir $*.map)

LIBS           := -lSDL2_ttf -lfreetype -lSDL2 -lEGL -lglapi -ldrm_nouveau \
                  -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lz -lnx -lm

LIBDIRS        := $(PORTLIBS) $(LIBNX)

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
BINFILES        := $(foreach dir,$(DATA),$(notdir $(wildcard $(dir)/*.*)))

ifeq ($(strip $(CPPFILES)),)
export LD       := $(CC)
else
export LD       := $(CXX)
endif

export OFILES_BIN := $(addsuffix .o,$(BINFILES))
export OFILES_SRC := $(CPPFILES:.cpp=.o) $(CFILES:.c=.o) $(SFILES:.s=.o)
export OFILES     := $(OFILES_BIN) $(OFILES_SRC)
export HFILES_BIN := $(addsuffix .h,$(subst .,_,$(BINFILES)))

export INCLUDE    := $(foreach dir,$(INCLUDES),-I$(CURDIR)/$(dir)) \
                     $(foreach dir,$(LIBDIRS),-I$(dir)/include) \
                     -I$(CURDIR)/$(BUILD)

export LIBPATHS   := $(foreach dir,$(LIBDIRS),-L$(dir)/lib)

export NROFLAGS   := --romfs=$(CURDIR)/romfs
ifeq ($(wildcard $(TOPDIR)/icon.jpg),)
export APP_ICON   :=
else
export APP_ICON   := $(TOPDIR)/icon.jpg
endif
export NACPFLAGS  := --create-nacp

.PHONY: all clean

all: $(BUILD)

$(BUILD):
	@[ -d $@ ] || mkdir -p $@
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

$(OFILES_SRC): $(HFILES_BIN)

%.bin.o %_bin.h: %.bin
	@echo $(notdir $<)
	@$(bin2o)

%.jpg.o %_jpg.h: %.jpg
	@echo $(notdir $<)
	@$(bin2o)

-include $(DEPENDS)

endif
#---------------------------------------------------------------------------------
