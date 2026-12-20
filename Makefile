# All targets are offline. USB operations are explicit host commands.
ARDUINO_CLI ?= arduino-cli
FQBN ?= esp32:esp32:esp32
BUILD_DIR ?= $(CURDIR)/build/reader
JOBS ?= 4

# Arduino's core embeds the compiler date and time. Use the source commit
# date or the preserved Git archive timestamp when building from a tarball.
SOURCE_DATE_EPOCH ?= $(shell (test -e .git && git log -1 --format=%ct) 2>/dev/null || stat -c %Y LICENSE)
# ESP32 diagnostics use __FILE__. Strip local directories from the sketch,
# Arduino core and SDK before they enter distributable firmware.
ESP_MAPS = "-ffile-prefix-map=$(CURDIR)=." \
           "-ffile-prefix-map={build.source.path}=firmware/dct3_service" \
           "-ffile-prefix-map={runtime.platform.path}=arduino-esp32" \
           "-ffile-prefix-map={compiler.sdk.path}=esp32-sdk" \
           "-ffile-prefix-map={build.path}=build"
ESP_COMPILE = SOURCE_DATE_EPOCH="$(SOURCE_DATE_EPOCH)" "$(ARDUINO_CLI)" compile --fqbn "$(FQBN)" --warnings all --jobs "$(JOBS)" \
              --build-property 'compiler.c.extra_flags=$(ESP_MAPS)' \
              --build-property 'compiler.cpp.extra_flags=$(ESP_MAPS) $(ESP_MODE)'

.PHONY: check images reader ledger check-ledger survey source

check: check-native check-ledger

reader: images
	$(ESP_COMPILE) --build-path "$(BUILD_DIR)" $(SKETCH)
include firmware/family.mk
include native/desktop.mk
-include tools/development.mk

ledger: $(PAYLOAD)/pack
	$< ledger README.md
check-ledger: $(PAYLOAD)/pack
	$< check-ledger README.md
FIRMWARE_DIR ?= ../nokia-dct3-emu/firmware
survey: $(PAYLOAD)/pack
	$< survey "$(FIRMWARE_DIR)"
source:
	@mkdir -p dist
	git archive --format=tar.gz --prefix=dct3-service/ -o dist/dct3-source.tar.gz HEAD

.DEFAULT_GOAL := desktop
