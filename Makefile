# ============================================================================
#  Kyas Hub — PS4 GoldHEN SPRX Plugin
#  Requires: OpenOrbis SDK  (set OO_PS4_TOOLCHAIN env var)
# ============================================================================

ifndef OO_PS4_TOOLCHAIN
  $(error OO_PS4_TOOLCHAIN is not set — point it at your OpenOrbis SDK root)
endif

# ---- toolchain ----------------------------------------------------------
CC      := $(OO_PS4_TOOLCHAIN)/bin/linux/clang
CXX     := $(OO_PS4_TOOLCHAIN)/bin/linux/clang++
LD      := $(OO_PS4_TOOLCHAIN)/bin/linux/ld.lld
OBJCOPY := $(OO_PS4_TOOLCHAIN)/bin/linux/llvm-objcopy
CREATE_LIB := $(OO_PS4_TOOLCHAIN)/bin/linux/create-fself

# ---- project ------------------------------------------------------------
TARGET   := kyas_hub
OUT_DIR  := build
SRC_DIR  := src
INC_DIR  := include
IMGUI_DIR := third_party/imgui

# ---- sources ------------------------------------------------------------
SRCS := $(wildcard $(SRC_DIR)/*.cpp)
IMGUI_SRCS := $(IMGUI_DIR)/imgui.cpp          \
              $(IMGUI_DIR)/imgui_draw.cpp      \
              $(IMGUI_DIR)/imgui_tables.cpp    \
              $(IMGUI_DIR)/imgui_widgets.cpp

OBJS := $(patsubst %.cpp,$(OUT_DIR)/%.o,$(notdir $(SRCS) $(notdir $(IMGUI_SRCS))))

# ---- flags ---------------------------------------------------------------
COMMON_FLAGS := -target x86_64-pc-freebsd12-elf           \
                -fPIC -funwind-tables -fuse-init-array     \
                -isysroot $(OO_PS4_TOOLCHAIN)/target       \
                -isystem $(OO_PS4_TOOLCHAIN)/target/include \
                -I$(INC_DIR) -I$(IMGUI_DIR)                \
                -DKYAS_HUB

CXXFLAGS := $(COMMON_FLAGS) -std=c++20 -fno-exceptions -fno-rtti \
            -Wall -Wextra -Wno-unused-parameter -O2

LDFLAGS := -m elf_x86_64 -pie --script $(OO_PS4_TOOLCHAIN)/link.x \
           --eh-frame-hdr -z max-page-size=0x4000                   \
           -L$(OO_PS4_TOOLCHAIN)/target/lib

LIBS := -lc -lkernel -lc++ -lSceSystemService -lScePad \
        -lSceUserService -lSceVideoOut -lSceSysmodule   \
        -lSceGnmDriver -lSceNet -lSceSsl -lSceHttp

# ---- rules ---------------------------------------------------------------
.PHONY: all clean

all: $(OUT_DIR)/$(TARGET).sprx

$(OUT_DIR)/$(TARGET).sprx: $(OUT_DIR)/$(TARGET).oelf
	$(CREATE_LIB) --paid 0x3800000000000011 --out $@ $<

$(OUT_DIR)/$(TARGET).oelf: $(OUT_DIR)/$(TARGET).elf
	$(OBJCOPY) --input-target=elf64-x86-64 --output-target=elf64-x86-64-freebsd \
	           --set-section-flags .bss=alloc,load,contents $< $@

$(OUT_DIR)/$(TARGET).elf: $(OBJS)
	$(LD) $(LDFLAGS) -o $@ $(OBJS) $(LIBS)

# source files
$(OUT_DIR)/%.o: $(SRC_DIR)/%.cpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

# imgui files
$(OUT_DIR)/%.o: $(IMGUI_DIR)/%.cpp | $(OUT_DIR)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(OUT_DIR):
	mkdir -p $@

clean:
	rm -rf $(OUT_DIR)
