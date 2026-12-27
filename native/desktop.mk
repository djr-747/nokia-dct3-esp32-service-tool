# The command-line host and desktop share the exact same flash operations.
HOST := native
WINCXX ?= x86_64-w64-mingw32-g++
HOST_FLAGS := -std=c++20 -Wall -Wextra -Wpedantic -Werror -I$(SKETCH) -I$(HOST) -O2 -MMD -MP
HOST_COMMON := core json zip images fiasco nor serial emulator session restore eeprom \
               provision imagecheck knk store assets bundle compose identity target_identity history \
               store_cli capture viewer service phone_service settings_reset fbus fbus_wake passthrough cli app
HOST_UI_COMMON := desktop desktop_text desktop_jobs desktop_review desktop_target \
                  desktop_library desktop_layout desktop_service desktop_browser desktop_bridge \
                  desktop_viewer desktop_recipes workspace library library_model \
                  dialogs menus draw draw_library draw_viewer
HOST_UI := $(HOST_UI_COMMON) main
LX := build/host/linux
NT := build/host/windows
LX_OBJS := $(addprefix $(LX)/,$(addsuffix .o,$(HOST_COMMON)))
NT_OBJS := $(addprefix $(NT)/,$(addsuffix .o,$(HOST_COMMON)))
LX_UI_OBJS := $(addprefix $(LX)/,$(addsuffix .o,$(HOST_UI_COMMON)))
NT_UI_OBJS := $(addprefix $(NT)/,$(addsuffix .o,$(HOST_UI_COMMON)))
LX_GUI := $(addprefix $(LX)/,$(addsuffix .o,$(HOST_UI) x11))
NT_GUI := $(addprefix $(NT)/,$(addsuffix .o,$(HOST_UI) win32))
X_LIBS := -lX11 -lxcb -lXau -lXdmcp -pthread
WIN_LIBS := -lgdi32 -luser32 -lshell32 -lws2_32
LINUX := dist/linux/dct3
WINDOWS := dist/windows/dct3.exe
WIN_GUI := dist/windows/dct3-gui.exe
# A station already contains the handset programs. USB and offline commands
# can use the same host objects without building the GUI or cross-compiling ARM.
USB_COMMON := $(filter-out emulator cli,$(HOST_COMMON)) usb_only usb-cli usb-main
.PHONY: cli windows-cli
cli: dist/cli/dct3
windows-cli: dist/cli/dct3.exe
$(LX)/usb-%.o: $(HOST)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -DDCT3_USB_ONLY -pthread -c $< -o $@
$(NT)/usb-%.o: $(HOST)/%.cpp
	@mkdir -p $(@D)
	$(WINCXX) $(HOST_FLAGS) -DDCT3_USB_ONLY -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE -c $< -o $@
dist/cli/dct3: $(addprefix $(LX)/,$(addsuffix .o,$(USB_COMMON)))
	@mkdir -p $(@D)
	$(CXX) -static -s -pthread -o $@ $^
dist/cli/dct3.exe: $(addprefix $(NT)/,$(addsuffix .o,$(USB_COMMON)))
	@mkdir -p $(@D)
	$(WINCXX) -static -municode -s -Wl,--no-insert-timestamp -o $@ $^

.PHONY: desktop windows host-objects win-objects
desktop: $(LINUX)
windows: $(WINDOWS) $(WIN_GUI)
host-objects: $(LX_OBJS)
win-objects: $(NT_OBJS)
$(LX)/emulator.o $(NT)/emulator.o: $(PAYLOAD)/family_images.h $(PAYLOAD)/emulator_images.h
$(LX)/emulator.o $(NT)/emulator.o: HOST_FLAGS += -I$(PAYLOAD)
$(LX)/%.o: $(HOST)/%.cpp
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread -c $< -o $@
$(NT)/%.o: $(HOST)/%.cpp
	@mkdir -p $(@D)
	$(WINCXX) $(HOST_FLAGS) -D_WIN32_WINNT=0x0601 -DUNICODE -D_UNICODE -c $< -o $@
$(LINUX): $(LX_OBJS) $(LX_GUI)
	@mkdir -p $(@D)
	$(CXX) -static -s -o $@ $^ $(X_LIBS)
$(WIN_GUI): SUBSYSTEM=-mwindows
$(WINDOWS) $(WIN_GUI): $(NT_OBJS) $(NT_GUI)
	@mkdir -p $(@D)
	$(WINCXX) -static -municode -s -Wl,--no-insert-timestamp $(SUBSYSTEM) -o $@ $^ $(WIN_LIBS)
-include $(wildcard $(LX)/*.d $(NT)/*.d)


# Optional only. A system prefix with include/unicorn and lib/ can replace
# the local bench's developer package.
UNICORN_PREFIX ?= $(firstword $(wildcard .venv/lib/python*/site-packages/unicorn))
.PHONY: check-desktop
check-desktop: build/native/test-desktop build/native/test-desktop-bridge
	build/native/test-desktop
	build/native/test-desktop-bridge
build/native/test-desktop-bridge: tests/native/desktop_bridge.cpp tests/native/reset_phone.hpp $(LX_OBJS) $(LX_UI_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $(filter-out %.hpp,$^) -lutil -o $@
build/native/test-desktop: tests/native/desktop.cpp $(LX_OBJS) $(LX_UI_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $^ -o $@

.PHONY: check-lcd
check-lcd: build/native/test-lcd build/native/test-resident
	LD_LIBRARY_PATH="$(UNICORN_PREFIX)/lib:$$LD_LIBRARY_PATH" build/native/test-lcd
	LD_LIBRARY_PATH="$(UNICORN_PREFIX)/lib:$$LD_LIBRARY_PATH" build/native/test-resident
build/native/test-lcd: $(PAYLOAD)/emulator_images.h
build/native/test-resident: tests/native/bt2_bus.hpp tests/native/eeprom_bus.hpp firmware/handset/serial_eeprom.h
build/native/test-lcd build/native/test-resident: build/native/test-%: tests/native/%.cpp tests/native/nor_probe.hpp firmware/handset/xfer_codec.h $(PAYLOAD)/family_images.h $(PAYLOAD)/station_images.h $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -I$(PAYLOAD) -I$(UNICORN_PREFIX)/include $< $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o \
	  -L$(UNICORN_PREFIX)/lib -l:libunicorn.so.2 -o $@

.PHONY: check-native check-emulator
SERIAL_OBJS := $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o $(LX)/provision.o
build/native/test-serial: tests/integration/serial.cpp tests/integration/resident_stub.hpp tests/native/reset_phone.hpp \
    native/service.hpp native/fbus_frame.hpp firmware/handset/xfer_codec.h $(SKETCH)/family_protocol.h \
    $(SKETCH)/resident_protocol.h $(SKETCH)/eeprom_protocol.h firmware/handset/serial_eeprom.h \
    $(PAYLOAD)/family_images.h $(PAYLOAD)/station_images.h $(SERIAL_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -I$(PAYLOAD) $< $(SERIAL_OBJS) -lutil -o $@
.PHONY: check-service-backup check-win-service-backup
check-service-backup: cli build/native/test-serial
	build/native/test-serial --usb-only --service
check-win-service-backup: windows-cli build/native/test-serial
	build/native/test-serial --wine --usb-only --service
.PHONY: check-serial check-win-serial check-recovery check-win-recovery
.PHONY: check-passthrough check-wine-bridge
check-passthrough: cli build/native/test-passthrough
	build/native/test-passthrough
check-wine-bridge: cli build/native/test-passthrough build/native/test-com.exe build/native/test-windows-bridge.exe
	build/native/test-passthrough --wine
build/native/test-windows-bridge.exe: tests/integration/passthrough.cpp $(NT_OBJS) $(NT_UI_OBJS)
	@mkdir -p $(@D)
	$(WINCXX) $(HOST_FLAGS) -DDCT3_TEST_DESKTOP_BRIDGE -static -s $^ -lws2_32 -o $@
build/native/test-passthrough: tests/integration/passthrough.cpp $(LX)/core.o
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) $^ -lutil -o $@
build/native/test-com.exe: tests/integration/passthrough.cpp
	@mkdir -p $(@D)
	$(WINCXX) $(HOST_FLAGS) -static $< -o $@

.PHONY: check-eeprom check-win-eeprom check-maps check-win-maps check-cli check-win-cli
check-cli: cli build/native/test-serial
	build/native/test-serial --usb-only --maps
	build/native/test-serial --usb-only --eeprom
check-win-cli: windows-cli build/native/test-serial
	build/native/test-serial --wine --usb-only --maps
	build/native/test-serial --wine --usb-only --eeprom
check-maps: desktop build/native/test-serial
	build/native/test-serial --maps
check-win-maps: windows build/native/test-serial
	build/native/test-serial --wine --maps
check-eeprom: desktop build/native/test-serial
	build/native/test-serial --eeprom
check-win-eeprom: windows build/native/test-serial
	build/native/test-serial --wine --eeprom
check-serial: desktop build/native/test-serial
	build/native/test-serial --full
check-win-serial: windows build/native/test-serial
	build/native/test-serial --wine --full
check-recovery: desktop build/native/test-serial
	build/native/test-serial --recovery
check-win-recovery: windows build/native/test-serial
	build/native/test-serial --wine --recovery

check-native: build/native/test-core build/native/test-station build/native/test-service-bus build/native/test-flash-layout build/native/test-fbus-wake build/native/test-settings-reset
	build/native/test-core
	build/native/test-flash-layout
	build/native/test-station
	build/native/test-service-bus
	build/native/test-fbus-wake
	build/native/test-settings-reset
build/native/test-settings-reset: tests/native/settings_reset.cpp tests/native/reset_phone.hpp tests/native/image_fixture.hpp $(LX_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $(filter-out %.hpp,$^) -o $@
build/native/test-fbus-wake: tests/native/fbus_wake.cpp $(LX_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $^ -o $@
build/native/test-flash-layout: tests/native/flash_layout.cpp $(LX_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $^ -o $@
build/native/test-service-bus: tests/native/service_bus.cpp $(SKETCH)/service_bus.h
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) $< -o $@
# Compile only. The separate bench executable has no automatic hardware target.
build/native/test-refresh build/native/test-rate: build/native/test-%: tests/integration/%.cpp $(LX_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $^ -o $@
build/native/test-service-emu: tests/integration/service_emu.cpp $(LX_OBJS)
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -pthread $^ -o $@
build/native/test-station: tests/native/station.cpp $(SKETCH)/pup_payload.h $(SKETCH)/family_protocol.h $(PAYLOAD)/family_images.h $(PAYLOAD)/station_images.h $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -I$(PAYLOAD) $< $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o -o $@
build/native/test-core: tests/native/core.cpp native/survey.hpp $(LX_OBJS) $(LX_UI_OBJS) $(PAYLOAD)/family_images.h $(PAYLOAD)/emulator_images.h
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -I$(PAYLOAD) -pthread $(filter-out %.h %.hpp,$^) -o $@
check-emulator: desktop
	tests/integration/emulator.sh
.PHONY: check-emulator-compressed
check-emulator-compressed: desktop
	tests/integration/emulator.sh --compressed
.PHONY: check-service
check-service: desktop build/native/test-service-emu check-service-backup
	bash tests/integration/service.sh
.PHONY: check-refresh
check-refresh: desktop build/native/test-refresh
	tests/integration/emulator.sh --refresh
.PHONY: check-cross-flash check-warm-flash
check-cross-flash: desktop
	bash tests/integration/cross-flash.sh
check-warm-flash: desktop
	bash tests/integration/cross-flash.sh --whole --warm
.PHONY: check-dsp check-panels check-fiasco check-emu-fiasco
check-emu-fiasco: desktop
	tests/integration/emulator.sh --packages
check-dsp:
	bash tests/integration/dsp.sh
check-panels: desktop
	bash tests/integration/panels.sh
# Optional combined MCU + multi-PPM fixtures from the private corpus.
FIASCO_DIR ?= $(if $(DCT3_EMU),$(DCT3_EMU),../nokia-dct3-emu)/firmware
check-fiasco: build/native/test-fiasco
	find "$(FIASCO_DIR)" -name '*.fiasco' -size +4096k -print0 | sort -z | xargs -0 $<
build/native/test-fiasco: tests/integration/fiasco.cpp $(LX)/core.o $(LX)/images.o $(LX)/fiasco.o $(LX)/nor.o
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) $^ -o $@

# Inspect the two ESP32 applications after the link step. Keep the
# emulator-only algorithms and the station writer out of the reader.
.PHONY: check-bridges
check-bridges: build/native/test-bridges family station
	$<
build/native/test-bridges: tests/native/bridges.cpp $(PAYLOAD)/family_images.h $(PAYLOAD)/station_images.h $(PAYLOAD)/emulator_images.h $(LX)/core.o
	@mkdir -p $(@D)
	$(CXX) $(HOST_FLAGS) -I$(PAYLOAD) $< $(LX)/core.o -o $@

# No target touches a serial port.
.PHONY: portable bridge-package release check-release check-release-tree
portable: desktop windows
	sh tools/package.sh hosts
bridge-package: check-bridges
	@test "$(FQBN)" = esp32:esp32:esp32 || { echo "Bridge package expects a classic ESP32"; exit 1; }
	sh tools/package.sh esp32
check-release-tree:
	sh tools/check-release.sh --tree
check-release:
	sh tools/check-release.sh
release: check-release-tree check check-desktop portable bridge-package source
	cd dist && sha256sum dct3-source.tar.gz dct3-esp32.zip dct3-flasher-linux-x86_64.tar.gz \
	  dct3-flasher-win64.zip > SHA256SUMS
	sh tools/check-release.sh
