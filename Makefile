#
# Makefile
#
# Ingenic's own SDK, for the Creator 5's X2600: make INGENIC_SDK=/path/to/
# mips-xburst2-linux-toolchain-r6.0.0. It has the processor's SIMD (MSA), and
# the C library that is on the printer, so that one is used and not carried.
ifdef INGENIC_SDK
export CROSS_COMPILE := $(INGENIC_SDK)/bin/mips-xburst2-linux-gnu-
DEPS_KEY := mips-xburst2-linux-gnu
ARCH_FLAGS := -march=xburst2 -mmsa
# INGENIC_STATIC=true is for a printer with an older C library, as a K1: all of it
# comes along.
ifdef INGENIC_STATIC
LDFLAGS ?= -static -Wl,--gc-sections -lm -L$(DEPS_LIB_DIR) -l:libhv.a -latomic -lpthread -l:libwpa_client.a -lstdc++fs
endif
LDFLAGS ?= -static-libstdc++ -static-libgcc -Wl,--gc-sections -Wl,--as-needed -lm -L$(DEPS_LIB_DIR) -l:libhv.a -latomic -lpthread -l:libwpa_client.a -lstdc++fs
# or the program exports, and so keeps, everything in those libraries
LDFLAGS += -Wl,--exclude-libs,ALL
endif

ifdef CROSS_COMPILE
CC 	= $(CROSS_COMPILE)gcc
CXX = $(CROSS_COMPILE)g++
CPP = $(CC) -E
AS 	= $(CROSS_COMPILE)as
LD	= $(CROSS_COMPILE)ld
AR	= $(CROSS_COMPILE)ar
NM	= $(CROSS_COMPILE)nm
STRIP 	= $(CROSS_COMPILE)strip
OBJCOPY 	= $(CROSS_COMPILE)objcopy
endif

STRIP ?= strip

LVGL_DIR_NAME 	?= lvgl
LVGL_DIR 		?= .

WARNINGS		:= -Wall -Wextra -Wno-unused-function -Wno-error=strict-prototypes -Wpointer-arith \
					-fno-strict-aliasing -Wno-error=cpp -Wuninitialized -Wmaybe-uninitialized -Wno-unused-parameter -Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess \
					-Wno-format-nonliteral -Wno-cast-qual -Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wformat-security -Wno-error=pedantic \
					-Wno-sign-compare -Wdouble-promotion -Wclobbered -Wempty-body -Wtype-limits -Wshift-negative-value \
					-Wno-unused-value -Wno-unused-parameter -Wno-missing-field-initializers -Wuninitialized -Wmaybe-uninitialized -Wall -Wextra -Wno-unused-parameter \
					-Wno-missing-field-initializers -Wtype-limits -Wsizeof-pointer-memaccess -Wno-format-nonliteral -Wpointer-arith -Wno-cast-qual \
					-Wunreachable-code -Wno-switch-default -Wreturn-type -Wmultichar -Wformat-security -Wno-sign-compare
CFLAGS 			?= -O3 -g0 -ffunction-sections -fdata-sections -MD -MP -I$(LVGL_DIR)/ $(WARNINGS)
CFLAGS			+= $(ARCH_FLAGS)
DEPS_KEY		?= $(if $(CROSS_COMPILE),$(patsubst %-,%,$(CROSS_COMPILE)),native)
DEPS_DIR		?= build/deps/$(DEPS_KEY)
DEPS_LIB_DIR	= $(DEPS_DIR)/lib
LIBHV_A			= $(DEPS_LIB_DIR)/libhv.a
WPA_CLIENT_A	= $(DEPS_LIB_DIR)/libwpa_client.a
LIBHV_INPUTS	:= $(shell find libhv \( -path libhv/include -o -path libhv/lib \) -prune -o -type f \( -name '*.c' -o -name '*.cc' -o -name '*.cpp' -o -name '*.h' -o -name '*.hpp' -o -name 'Makefile*' -o -name 'config.mk' \) -print)
WPA_CLIENT_SRCS	:= $(addprefix wpa_supplicant/src/,common/wpa_ctrl.c utils/os_unix.c utils/common.c utils/wpa_debug.c)
LDFLAGS 		?= -static -Wl,--gc-sections -lm -L$(DEPS_LIB_DIR) -l:libhv.a -latomic -lpthread -L$(DEPS_LIB_DIR) -l:libwpa_client.a -lstdc++fs
BIN 			= happyscreen
BUILD_DIR 		?= ./build
BUILD_OBJ_DIR 	= $(BUILD_DIR)/obj
BUILD_BIN_DIR 	= $(BUILD_DIR)/bin

prefix 			?= /usr
bindir 			?= $(prefix)/bin

#Collect the files to compile
MAINSRC = 		$(wildcard $(LVGL_DIR)/src/*.cpp)

# Vendor drivers for the MMU panel, one file each. A build carries only the
# ones named here; Klipper's objects select the backend at runtime. Leave it
# empty for a build with the panel but no vendor support:
#   make MMU_BACKENDS="afc hh"  AFC and Happy Hare (the default)
#   make MMU_BACKENDS="afc"     just AFC
#   make MMU_BACKENDS=""        no vendor driver at all
MMU_BACKENDS 	?= afc hh
MMU_BACKEND_SRC = $(foreach b,$(MMU_BACKENDS),$(LVGL_DIR)/src/$(b)_backend.cpp)
MAINSRC 		:= $(filter-out $(filter %_backend.cpp,$(MAINSRC)),$(MAINSRC)) $(MMU_BACKEND_SRC)
MMU_BACKEND_DEFS = $(foreach b,$(MMU_BACKENDS),-D MMU_BACKEND_$(shell echo $(b) | tr 'a-z' 'A-Z'))
DEFINES 		+= $(MMU_BACKEND_DEFS)

# The Moonraker update_manager client only exists in a COSMOS build.
ifndef COSMOS
MAINSRC 		:= $(filter-out $(LVGL_DIR)/src/update_manager_client.cpp,$(MAINSRC))
else
# COSMOS builds are English only
MAINSRC 		:= $(filter-out $(LVGL_DIR)/src/i18n.cpp $(LVGL_DIR)/src/languages.cpp,$(MAINSRC))
endif

# HappyPlugins. What runs a plugin's Lua is a program of its own, with LuaJIT in it:
# happyplugins, packed behind the end of happyscreen, where it takes no memory until
# there is a plugin (src/plugin_program.cpp). PLUGINS=0 leaves all of it out.
ifdef COSMOS
PLUGINS			?= 0
endif
PLUGINS			?= 1
ifeq ($(PLUGINS),1)
DEFINES			+= -D HAPPY_PLUGINS
LUAJIT_A		= $(DEPS_LIB_DIR)/libluajit.a
HAPPYPLUGINS	= $(BUILD_BIN_DIR)/happyplugins
HAPPYPLUGINS_O	= $(BUILD_OBJ_DIR)/src/happyplugins/main.o
# to the program $(1), once it is stripped: that would take it off again
pack_plugins	= { cat $(HAPPYPLUGINS); printf 'HappyPlugins%012d' $$(stat -c %s $(HAPPYPLUGINS)); } >> $(1)
# its build tools have to be as wide as what they build for
LUAJIT_HOST_CC	?= gcc$(if $(shell $(CC) $(ARCH_FLAGS) -dM -E - </dev/null | grep __LP64__),, -m32)
endif

# LVGL's own lvgl.mk has its demos and examples as well
CSRCS			+= $(shell find $(LVGL_DIR)/lvgl/src -name '*.c')

CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/*.c) $(LVGL_DIR)/src/fast_draw.c
ifdef GUPPY_GPU
CSRCS			:= $(filter-out %/lv_draw_nanovg.c,$(CSRCS))  # gpu_screen.c has it
CSRCS			+= $(addprefix $(LVGL_DIR)/android/app/src/main/cpp/,gpu_screen.c smooth_gradient.c)
endif
ifdef COSMOS
CSRCS			:= $(filter-out $(LVGL_DIR)/assets/lang_accents_%.c,$(CSRCS))
CSRCS			:= $(filter-out $(LVGL_DIR)/assets/dejavusans_mono_hh_14.c,$(CSRCS))
endif
ifdef GUPPY_CALIBRATE
CSRCS			+= $(wildcard $(LVGL_DIR)/lv_touch_calibration/*.c)
DEFINES += -D GUPPY_CALIBRATE
endif

CSRCS 			+= $(wildcard $(LVGL_DIR)/assets/material/*.c)

ifdef GUPPYSCREEN_VERSION
DEFINES			+= -D GUPPYSCREEN_VERSION=\"$(GUPPYSCREEN_VERSION)\"
else
DEFINES			+= -D GUPPYSCREEN_VERSION=\"unknown\"
endif

ifdef GUPPYSCREEN_BRANCH
DEFINES			+= -D GUPPYSCREEN_BRANCH=\"$(GUPPYSCREEN_BRANCH)\"
else
DEFINES			+= -D GUPPYSCREEN_BRANCH=\"unknown\"
endif

ifdef COSMOS
  DEFINES	    += -D COSMOS='"$(COSMOS)"'

  UPDATE_TEXT    ?= Update\nCOSMOS
  UPDATE_TITLE   ?= $(subst \n, ,$(UPDATE_TEXT))
  UPDATE_PROMPT  ?= Are you sure you want to update COSMOS?\n\nThis will download and update to the latest version of COSMOS!
  UPDATE_FAILURE	?= Failed to initiate update COSMOS!
  UPDATE_SUCCESS	?= Your printer will restart shortly!

  DEFINES	    += -D UPDATE_BUTTON_TEXT='"$(UPDATE_TEXT)"'
  DEFINES	    += -D UPDATE_BUTTON_TITLE='"$(UPDATE_TITLE)"'
  DEFINES	    += -D UPDATE_BUTTON_PROMPT='"$(UPDATE_PROMPT)"'
  DEFINES	    += -D UPDATE_BUTTON_FAILURE='"$(UPDATE_FAILURE)"'
  DEFINES	    += -D UPDATE_BUTTON_SUCCESS='"$(UPDATE_SUCCESS)"'


  FACTORY_RESET_TEXT    ?= Factory Reset
  FACTORY_RESET_TITLE   ?= $(subst \n, ,$(FACTORY_RESET_TEXT))
  FACTORY_RESET_PROMPT  ?= Are you sure you want factory reset?\n\nThis will reset all printer setting but it will stay using COSMOS, it will not switch back to stock.
  FACTORY_RESET_FAILURE	?= Failed to initiate factory reset!
  FACTORY_RESET_SUCCESS	?= Your printer will restart shortly!
else

  FACTORY_RESET_TEXT    ?= Factory Reset
  FACTORY_RESET_TITLE   ?= $(subst \n, ,$(FACTORY_RESET_TEXT))
  FACTORY_RESET_PROMPT  ?= Are you sure you want to factory reset?\n\nThis will reset the printer to stock creality firmware!
  FACTORY_RESET_FAILURE	?= Failed to initiate factory reset!
  FACTORY_RESET_SUCCESS	?= Your printer will restart shortly!\nPlease wait for the stock screen to appear!
endif

DEFINES	    += -D FACTORY_RESET_BUTTON_TEXT='"$(FACTORY_RESET_TEXT)"'
DEFINES	    += -D FACTORY_RESET_BUTTON_TITLE='"$(FACTORY_RESET_TITLE)"'
DEFINES	    += -D FACTORY_RESET_BUTTON_PROMPT='"$(FACTORY_RESET_PROMPT)"'
DEFINES	    += -D FACTORY_RESET_BUTTON_FAILURE='"$(FACTORY_RESET_FAILURE)"'
DEFINES	    += -D FACTORY_RESET_BUTTON_SUCCESS='"$(FACTORY_RESET_SUCCESS)"'

OBJEXT 			?= .o

AOBJS 			= $(ASRCS:.S=$(OBJEXT))
COBJS 			= $(CSRCS:.c=$(OBJEXT))

MAINOBJ 		= $(MAINSRC:.cpp=$(OBJEXT))
DEPS                    = $(addprefix $(BUILD_OBJ_DIR)/, $(patsubst %.o, %.d, $(MAINOBJ) $(COBJS))) $(HAPPYPLUGINS_O:.o=.d)

OBJS 			= $(AOBJS) $(COBJS) $(MAINOBJ)
TARGET 			= $(addprefix $(BUILD_OBJ_DIR)/, $(patsubst ./%, %, $(OBJS)))

INC 				:= -I$(BUILD_DIR)/gen -I./ -I./lvgl/ -I./lv_touch_calibration -I./fmt/include -I$(DEPS_DIR)/include -I./wpa_supplicant/src/common
LDLIBS	 			:= -lm

DEFINES				+= -D _GNU_SOURCE

ifdef GUPPY_SDL
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS := $(shell pkg-config --libs sdl2 2>/dev/null)
ifeq ($(strip $(SDL_LIBS)),)
SDL_LIBS := -lSDL2
endif
LDFLAGS				:= $(filter-out -static,$(LDFLAGS))
INC					+= $(SDL_CFLAGS)
LDFLAGS				+= $(SDL_LIBS)
DEFINES				+= -D GUPPY_SDL
# the Android app's GPU drawing, in the window
ifdef GUPPY_GPU
DEFINES				+= -D GUPPY_GPU
LDFLAGS				+= -lEGL -lGLESv2
endif
else
# the framebuffer drives the display and blanks it for the screen timeout
# wherever there is no SDL window
DEFINES				+= -D GUPPY_FBDEV
endif

# the panels wait for a finger, not for the processor; LVGL's drawing stays -O3
CXX_SIZE				?= -Os
# most of libhv is a web server: in sections of its own the linker can drop it
LIBHV_FLAGS				?= -Os -ffunction-sections -fdata-sections

COMPILE_CC				= $(CC) $(CFLAGS) $(INC) $(DEFINES)
COMPILE_CXX				= $(CC) $(CFLAGS) $(INC) $(DEFINES) -include $(LVGL_DIR)/src/i18n_hooks.h

## MAINOBJ -> OBJFILES

all: default

libhv.a: $(LIBHV_A)

wpaclient: $(WPA_CLIENT_A)

$(LIBHV_A): $(LIBHV_INPUTS)
	$(MAKE) -C libhv clean
	$(MAKE) -C libhv -j$$(nproc) libhv CFLAGS="$(LIBHV_FLAGS)" CXXFLAGS="$(LIBHV_FLAGS)"
	@mkdir -p $(DEPS_LIB_DIR)
	@cp libhv/lib/libhv.a $(LIBHV_A)
	@cp -r libhv/include $(DEPS_DIR)/

# of wpa_supplicant (2.12.2) only what talks to it: these files and what they include
$(WPA_CLIENT_A): $(WPA_CLIENT_SRCS) $(wildcard wpa_supplicant/src/*/*.h)
	@mkdir -p $(DEPS_LIB_DIR) $(DEPS_DIR)/wpa
	@rm -f $@ $(DEPS_DIR)/wpa/*.o
	$(foreach c,$(WPA_CLIENT_SRCS),$(CC) -Os -ffunction-sections -fdata-sections -Iwpa_supplicant/src -Iwpa_supplicant/src/utils \
		-DCONFIG_CTRL_IFACE -DCONFIG_CTRL_IFACE_UNIX -c $(c) -o $(DEPS_DIR)/wpa/$(notdir $(c:.c=.o)) &&) true
	$(AR) crs $@ $(DEPS_DIR)/wpa/*.o

# Without what would take a plugin out of its limits (the C interface), and with
# what stops compiled code that does not end, and with what it has of Lua 5.2. In a
# folder per processor: it builds into its own. This file has the options.
$(LUAJIT_A): $(wildcard luajit/src/*.[ch] luajit/src/*.dasc luajit/src/Makefile) tools/luajit-mips-fp64.patch Makefile
	rm -rf $(DEPS_DIR)/luajit
	@mkdir -p $(DEPS_LIB_DIR)
	cp -r luajit $(DEPS_DIR)/luajit
	rm -rf $(DEPS_DIR)/luajit/.git
	patch -s -p1 -d $(DEPS_DIR)/luajit < tools/luajit-mips-fp64.patch
	git -C luajit show -s --format=%ct HEAD > $(DEPS_DIR)/luajit/.relver 2>/dev/null || echo 0 > $(DEPS_DIR)/luajit/.relver
	$(MAKE) -C $(DEPS_DIR)/luajit/src libluajit.a HOST_CC="$(LUAJIT_HOST_CC)" CROSS=$(CROSS_COMPILE) CC=gcc \
		TARGET_CFLAGS="$(ARCH_FLAGS) -ffunction-sections -fdata-sections" BUILDMODE=static TARGET_SYS=Linux \
		XCFLAGS="-DLUAJIT_ENABLE_CHECKHOOK -DLUAJIT_ENABLE_LUA52COMPAT -DLUAJIT_DISABLE_FFI"
	@cp $(DEPS_DIR)/luajit/src/libluajit.a $@

$(BUILD_DIR)/gen/plugin_api.inc: src/happyplugins/api.lua
	@mkdir -p $(dir $@)
	@{ printf 'R"LUA('; cat $<; printf ')LUA"\n'; } > $@
$(HAPPYPLUGINS_O): INC += -I./luajit/src
$(HAPPYPLUGINS_O): $(BUILD_DIR)/gen/plugin_api.inc
$(HAPPYPLUGINS): $(HAPPYPLUGINS_O) $(LUAJIT_A)
	@mkdir -p $(dir $@)
	$(CXX) -o $@ $^ $(filter -static% -Wl%,$(LDFLAGS)) -lm
	@$(STRIP) $@
$(BUILD_DIR)/gen/happyapp_py.inc: adapters/happyapp.py
	@mkdir -p $(dir $@)
	@{ printf 'R"PY('; cat $<; printf ')PY"\n'; } > $@
$(BUILD_OBJ_DIR)/src/plugin_app.o: $(BUILD_DIR)/gen/happyapp_py.inc

# a new libhv brings its own headers, json.hpp among them: every file needs the same
$(BUILD_OBJ_DIR)/%.o: %.cpp src/i18n_hooks.h $(LIBHV_A)
	@mkdir -p $(dir $@)
	@$(COMPILE_CXX) -std=c++17 $(CFLAGS) $(CXX_SIZE) -c $< -o $@
	@echo "CXX $<"

$(BUILD_OBJ_DIR)/%.o: %.c | $(LIBHV_A)
	@mkdir -p $(dir $@)
	@$(COMPILE_CC)  $(CFLAGS) -c $< -o $@
	@echo "CC $<"

# happyscreen.cfg as a string, for a printer that has none yet
$(BUILD_DIR)/gen/default_config.inc: happyscreen.cfg
	@mkdir -p $(dir $@)
	@{ printf 'R"CFG('; cat $<; printf ')CFG"\n'; } > $@
$(BUILD_OBJ_DIR)/src/first_config.o: $(BUILD_DIR)/gen/default_config.inc

# what src/languages.cpp has the assembler read into the program
LANGUAGE_FILES	= $(sort $(wildcard languages/*.json languages/*.bin))
$(BUILD_DIR)/gen/languages.inc: $(LANGUAGE_FILES) languages
	@mkdir -p $(dir $@)
	@n=0; for f in $(LANGUAGE_FILES); do \
		name=; case $$f in *.json) name=$$(sed -n 's/^ *"_language": *"\([^"]*\)".*/\1/p' $$f) ;; esac; \
		printf 'LANGUAGE(%d, "%s", "%s")\n' $$n $${f##*/} "$$name"; n=$$((n + 1)); \
	done > $@
$(BUILD_OBJ_DIR)/src/languages.o: INC += -I$(BUILD_DIR)/gen
$(BUILD_OBJ_DIR)/src/languages.o: $(BUILD_DIR)/gen/languages.inc

default: libhv.a wpaclient $(TARGET) $(HAPPYPLUGINS)
	@mkdir -p $(dir $(BUILD_BIN_DIR)/)
	$(CXX) -o $(BUILD_BIN_DIR)/$(BIN) $(TARGET) $(LDFLAGS) $(LDLIBS)
	@echo "CXX $<"
	@$(STRIP) $(BUILD_BIN_DIR)/$(BIN)
	$(if $(HAPPYPLUGINS),@$(call pack_plugins,$(BUILD_BIN_DIR)/$(BIN)))

libhvclean:
	$(MAKE) -C libhv clean
	rm -f $(LIBHV_A)
	rm -rf $(DEPS_DIR)/include

wpaclean:
	rm -rf $(DEPS_DIR)/wpa
	rm -f $(WPA_CLIENT_A)

clean:
	rm -rf $(BUILD_DIR)

CONSOLE_FONT_TEST_SRCS = assets/dejavusans_mono_14.c \
 $(patsubst ./%,%,$(filter $(LVGL_DIR)/lvgl/src/%.c,$(CSRCS))) src/fast_draw.c
ifndef COSMOS
CONSOLE_FONT_TEST_SRCS += assets/dejavusans_mono_hh_14.c
endif
CONSOLE_FONT_TEST_OBJS = $(addprefix $(BUILD_OBJ_DIR)/,$(CONSOLE_FONT_TEST_SRCS:.c=.o))

.PHONY: test-console-font
test-console-font: $(CONSOLE_FONT_TEST_OBJS)
	$(CXX) -std=c++17 $(INC) $(DEFINES) tests/test_console_font.cpp $(CONSOLE_FONT_TEST_OBJS) -lm $(SDL_LIBS) -o $(BUILD_DIR)/test_console_font
	$(BUILD_DIR)/test_console_font

LVGL_TEST_OBJS = $(filter $(BUILD_OBJ_DIR)/lvgl/%.o,$(TARGET)) $(BUILD_OBJ_DIR)/src/fast_draw.o
.PHONY: test-notification-banner
test-notification-banner: $(LVGL_TEST_OBJS) $(BUILD_OBJ_DIR)/src/notification_banner.o $(BUILD_OBJ_DIR)/src/message_log.o $(BUILD_OBJ_DIR)/src/error_help.o $(BUILD_OBJ_DIR)/src/i18n.o
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_notification_banner.cpp $(BUILD_OBJ_DIR)/src/notification_banner.o $(BUILD_OBJ_DIR)/src/message_log.o $(BUILD_OBJ_DIR)/src/error_help.o $(BUILD_OBJ_DIR)/src/i18n.o $(LVGL_TEST_OBJS) -lm $(SDL_LIBS) -lstdc++fs -o $(BUILD_DIR)/test_notification_banner
	$(BUILD_DIR)/test_notification_banner
	$(BUILD_DIR)/test_notification_banner --small

MMU_TEST_OBJS = $(filter-out $(BUILD_OBJ_DIR)/src/main.o,$(TARGET))
.PHONY: test-mmu-lifecycle
test-mmu-lifecycle: libhv.a wpaclient $(MMU_TEST_OBJS)
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_mmu_lifecycle.cpp $(filter-out $(BUILD_OBJ_DIR)/src/websocket_client.o,$(MMU_TEST_OBJS)) $(LDFLAGS) $(LDLIBS) -o $(BUILD_DIR)/test_mmu_lifecycle
	$(BUILD_DIR)/test_mmu_lifecycle
	$(BUILD_DIR)/test_mmu_lifecycle --startup
	$(BUILD_DIR)/test_mmu_lifecycle --spoolman
	$(BUILD_DIR)/test_mmu_lifecycle --small
	$(BUILD_DIR)/test_mmu_lifecycle --spoolman-small

# four pixels at a time against LVGL's one; to run it on another processor, make
# test-fast-draw RUN="qemu-mipsel -cpu P5600 -L $$INGENIC_SDK/sysroot"
.PHONY: test-fast-draw
test-fast-draw: $(LVGL_TEST_OBJS)
	@$(COMPILE_CC) -c tests/fast_draw_off.c -o $(BUILD_DIR)/fast_draw_off.o
	@$(CXX) -std=c++17 -O2 $(ARCH_FLAGS) -I./src $(INC) $(DEFINES) tests/test_fast_draw.cpp $(BUILD_DIR)/fast_draw_off.o $(LVGL_TEST_OBJS) -lm $(SDL_LIBS) -o $(BUILD_DIR)/test_fast_draw
	$(RUN) $(BUILD_DIR)/test_fast_draw

.PHONY: test-prompt-panel
test-prompt-panel: libhv.a wpaclient $(MMU_TEST_OBJS)
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_prompt_panel.cpp $(MMU_TEST_OBJS) $(LDFLAGS) $(LDLIBS) -o $(BUILD_DIR)/test_prompt_panel
	$(BUILD_DIR)/test_prompt_panel
.PHONY: test-print-panel
test-print-panel: libhv.a wpaclient $(MMU_TEST_OBJS)
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_print_panel.cpp $(filter-out $(BUILD_OBJ_DIR)/src/websocket_client.o,$(MMU_TEST_OBJS)) $(LDFLAGS) $(LDLIBS) -o $(BUILD_DIR)/test_print_panel
	$(BUILD_DIR)/test_print_panel
	$(BUILD_DIR)/test_print_panel --small

# plugins in processes of their own, good and bad ones
.PHONY: test-plugins
test-plugins: libhv.a wpaclient $(MMU_TEST_OBJS) $(HAPPYPLUGINS)
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_plugins.cpp $(filter-out $(BUILD_OBJ_DIR)/src/websocket_client.o,$(MMU_TEST_OBJS)) $(LDFLAGS) $(LDLIBS) -o $(BUILD_DIR)/test_plugins
	@$(call pack_plugins,$(BUILD_DIR)/test_plugins)
	$(BUILD_DIR)/test_plugins

.PHONY: test-wifi-panel
test-wifi-panel: libhv.a wpaclient $(MMU_TEST_OBJS)
	@$(CXX) -std=c++17 -I./src $(INC) $(DEFINES) tests/test_wifi_panel.cpp $(filter-out $(BUILD_OBJ_DIR)/src/wpa_event.o $(BUILD_OBJ_DIR)/src/net_utils.o,$(MMU_TEST_OBJS)) $(LDFLAGS) $(LDLIBS) -o $(BUILD_DIR)/test_wifi_panel
	$(BUILD_DIR)/test_wifi_panel
	$(BUILD_DIR)/test_wifi_panel --small

test: libhv.a $(BUILD_DIR)/gen/languages.inc test-console-font test-fast-draw test-notification-banner test-mmu-lifecycle test-prompt-panel test-print-panel test-plugins test-wifi-panel
	@mkdir -p $(BUILD_DIR)
	g++ -std=gnu++17 -O2 -I./src -I$(DEPS_DIR)/include/ tests/test_config.cpp -o $(BUILD_DIR)/test_config
	$(BUILD_DIR)/test_config
	g++ -std=gnu++17 -O2 -I./src tests/test_console_colour.cpp src/console_colour.cpp -o $(BUILD_DIR)/test_console_colour
	$(BUILD_DIR)/test_console_colour
	g++ -std=gnu++17 -O2 -I./src tests/test_auto_light.cpp -o $(BUILD_DIR)/test_auto_light
	$(BUILD_DIR)/test_auto_light
	g++ -std=gnu++17 -O2 -I./src tests/test_accent.cpp -o $(BUILD_DIR)/test_accent
	$(BUILD_DIR)/test_accent
	g++ -std=gnu++17 -O2 -I./src tests/test_self_update.cpp src/self_update.cpp -o $(BUILD_DIR)/test_self_update
	$(BUILD_DIR)/test_self_update
	g++ -std=gnu++17 -O2 -I./src tests/test_home_layout.cpp src/home_layout.cpp -o $(BUILD_DIR)/test_home_layout
	$(BUILD_DIR)/test_home_layout
# the backend fixture stubs State and the websocket client, so it links
# only the backend under test (libhv for the client's base class)
	g++ -std=gnu++17 -O2 -I./src -I./fmt/include -Ilibhv/include/ $(MMU_BACKEND_DEFS) $(MMU_BACKEND_SRC) \
		tests/test_backends.cpp src/mmu_tools.cpp src/notify_consumer.cpp -o $(BUILD_DIR)/test_backends \
		-L$(DEPS_LIB_DIR) -l:libhv.a -lpthread
	$(BUILD_DIR)/test_backends
	g++ -std=gnu++17 -O2 -I./src -I./fmt/include -Ilibhv/include/ tests/test_network_manager.cpp \
		src/network_manager.cpp src/net_utils.cpp -o $(BUILD_DIR)/test_network_manager \
		-L$(DEPS_LIB_DIR) -l:libhv.a -lpthread -lstdc++fs
	$(BUILD_DIR)/test_network_manager
	g++ -std=gnu++17 -O2 -I./src -I$(DEPS_DIR)/include/ -I$(BUILD_DIR)/gen tests/test_i18n.cpp src/i18n.cpp src/languages.cpp -o $(BUILD_DIR)/test_i18n -lstdc++fs
	$(BUILD_DIR)/test_i18n
	python3 tools/check_languages.py

-include			$(DEPS)
