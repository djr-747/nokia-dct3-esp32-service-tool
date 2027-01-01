# Family builds need the source-built BT2 stage, C++20, Arduino CLI and Arm GNU tools.
ARM := firmware/handset
SKETCH := firmware/dct3_service
PAYLOAD := build/payload
ARM_FLAGS := -mcpu=arm7tdmi -marm -mbig-endian -Os -Wall -Wextra -Werror -std=c11 \
 -ffreestanding -fno-builtin -nostdlib -fno-stack-protector -fno-unwind-tables \
 -fno-asynchronous-unwind-tables -Wl,--build-id=none -Wl,-EB -DRESTORE_ONLY \
 -I$(ARM) -I$(PAYLOAD) -T$(ARM)/writer.ld
CATALOGUE := $(SKETCH)/catalogue.h $(SKETCH)/flash_window.h $(SKETCH)/boards.inc $(SKETCH)/flash_chips.inc $(SKETCH)/legacy.h
READER_NAMES := reader map reader1 reader2 reader4
.PHONY: family station payload
$(PAYLOAD)/pack: native/pack.cpp native/core.cpp native/core.hpp native/bench.hpp native/ledger.hpp native/survey.hpp $(CATALOGUE)
	mkdir -p $(PAYLOAD)
	$(CXX) -std=c++20 -O2 -I$(SKETCH) native/core.cpp native/pack.cpp -o $@
$(PAYLOAD)/catalogue.mk: $(PAYLOAD)/pack
	$< catalogue $(PAYLOAD)
-include $(PAYLOAD)/catalogue.mk
$(PAYLOAD)/crc_table.inc: $(PAYLOAD)/pack
	$< table $(PAYLOAD)
$(PAYLOAD)/writer%.bin: $(ARM)/writer_start.S $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/writer.ld $(ARM)/pup_tx.inc $(PAYLOAD)/crc_table.inc $(ARM)/progress.h
	arm-none-eabi-gcc $(ARM_FLAGS) $(NOR_$*) $(ARM)/writer_start.S $(ARM)/writer.c -o $@.elf
	arm-none-eabi-objcopy -O binary -j .image $@.elf $@
$(PAYLOAD)/reader1.bin: AS_FLAGS=--defsym FAMILY_LIMIT=0x300000 --defsym MUX_MASK=0
$(PAYLOAD)/reader2.bin: AS_FLAGS=--defsym FAMILY_LIMIT=0x400000 --defsym MUX_MASK=4
$(PAYLOAD)/reader4.bin: AS_FLAGS=--defsym FAMILY_LIMIT=0x600000 --defsym MUX_MASK=12
$(PAYLOAD)/reader%.bin: $(ARM)/reader.S $(ARM)/pup_tx.inc
	mkdir -p $(PAYLOAD)
	arm-none-eabi-as -EB -mcpu=arm7tdmi -I$(ARM) $(AS_FLAGS) -o $@.o $<
	arm-none-eabi-ld -EB -Ttext=0 -e entry -o $@.elf $@.o
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@
BT2_IMAGES := $(PAYLOAD)/bt2.bin $(PAYLOAD)/bt2-61.bin
D3FP_IMAGES := $(PAYLOAD)/bt2-d3fp.bin $(PAYLOAD)/bt2-d3fp-61.bin
API_BT2 := $(PAYLOAD)/bt2-api.bin $(PAYLOAD)/bt2-api-61.bin
$(PAYLOAD)/bt2.bin $(PAYLOAD)/bt2-d3fp.bin $(PAYLOAD)/bt2-api.bin: BT2_CONFIG=0x65
$(PAYLOAD)/bt2-61.bin $(PAYLOAD)/bt2-d3fp-61.bin $(PAYLOAD)/bt2-api-61.bin: BT2_CONFIG=0x61
$(API_BT2): BT2_TRANSPORT=--defsym API_RAM=1
$(D3FP_IMAGES): BT2_TRANSPORT=--defsym D3FP=1
$(BT2_IMAGES) $(D3FP_IMAGES) $(API_BT2): $(ARM)/bt2.S $(PAYLOAD)/pack
	mkdir -p $(PAYLOAD)
	arm-none-eabi-as -EB -mcpu=arm7tdmi --defsym BT2_CONFIG=$(BT2_CONFIG) $(BT2_TRANSPORT) -I$(ARM) -o $@.o $<
	arm-none-eabi-ld -EB -Ttext=0x10000 -e entry -o $@.elf $@.o
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@.raw
	$(PAYLOAD)/pack bt2 $@
images: $(PAYLOAD)/pack $(PAYLOAD)/bt2.bin $(PAYLOAD)/reader.bin $(PAYLOAD)/map.bin
	$< reader $(PAYLOAD)
$(PAYLOAD)/%.bin: $(ARM)/%.S $(ARM)/pup_tx.inc
	mkdir -p $(PAYLOAD)
	arm-none-eabi-as -EB -mcpu=arm7tdmi -I$(ARM) -o $@.o $<
	arm-none-eabi-ld -EB -Ttext=0 -e entry -o $@.elf $@.o
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@
# Keep the 4 KiB SRAM code limit. Separate Thumb-1 drivers let us check
# every combination at link time. The packer maps catalogue rows to these
# named images and rejects an absent or oversize variant.
LCD_FLAGS := $(ARM_FLAGS) -DDCT3_LCD -mthumb-interwork
LCD_AS_1 := --defsym FAMILY_LIMIT=0x300000 --defsym MUX_MASK=0
LCD_AS_2 := --defsym FAMILY_LIMIT=0x400000 --defsym MUX_MASK=4
LCD_AS_4 := --defsym FAMILY_LIMIT=0x600000 --defsym MUX_MASK=12
READERZ_CFLAGS := $(filter-out -T%,$(ARM_FLAGS)) -I$(ARM) -I$(PAYLOAD)
WRITERZ_FLAGS := $(filter-out -marm -DDCT3_LCD,$(LCD_FLAGS)) -mthumb -DDCT3_D3FP
$(PAYLOAD)/readerz1.o: $(ARM)/emu_readerz.c $(ARM)/xfer_codec.h $(ARM)/xfer_ram.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(READERZ_CFLAGS) -DMUX_MASK=0 -marm -c $< -o $@
$(PAYLOAD)/readerz2.o: $(ARM)/emu_readerz.c $(ARM)/xfer_codec.h $(ARM)/xfer_ram.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(READERZ_CFLAGS) -DMUX_MASK=4 -marm -c $< -o $@
$(PAYLOAD)/readerz4.o: $(ARM)/emu_readerz.c $(ARM)/xfer_codec.h $(ARM)/xfer_ram.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(READERZ_CFLAGS) -DMUX_MASK=12 -marm -c $< -o $@
$(PAYLOAD)/readerz1.bin: $(PAYLOAD)/readerz1.o $(ARM)/readerz_start.S $(ARM)/readerz.ld
	arm-none-eabi-gcc -mcpu=arm7tdmi -marm -mbig-endian -nostdlib -Wl,--build-id=none -Wl,-EB \
	  -T$(ARM)/readerz.ld $(ARM)/readerz_start.S $(PAYLOAD)/readerz1.o -o $@.elf
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@
	test $$(stat -c%s $@) -le 4096 && truncate -s 4096 $@
$(PAYLOAD)/readerz2.bin: $(PAYLOAD)/readerz2.o $(ARM)/readerz_start.S $(ARM)/readerz.ld
	arm-none-eabi-gcc -mcpu=arm7tdmi -marm -mbig-endian -nostdlib -Wl,--build-id=none -Wl,-EB \
	  -T$(ARM)/readerz.ld $(ARM)/readerz_start.S $(PAYLOAD)/readerz2.o -o $@.elf
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@
	test $$(stat -c%s $@) -le 4096 && truncate -s 4096 $@
$(PAYLOAD)/readerz4.bin: $(PAYLOAD)/readerz4.o $(ARM)/readerz_start.S $(ARM)/readerz.ld
	arm-none-eabi-gcc -mcpu=arm7tdmi -marm -mbig-endian -nostdlib -Wl,--build-id=none -Wl,-EB \
	  -T$(ARM)/readerz.ld $(ARM)/readerz_start.S $(PAYLOAD)/readerz4.o -o $@.elf
	arm-none-eabi-objcopy -O binary -j .text $@.elf $@
	test $$(stat -c%s $@) -le 4096 && truncate -s 4096 $@

define WRITERZ_RULE
$(PAYLOAD)/writerz$(1).bin: $(ARM)/writerz_start.S $(ARM)/emu_writerz.c $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h \
		$(ARM)/writer.ld $(ARM)/pup_tx.inc $(PAYLOAD)/crc_table.inc $(ARM)/xfer_codec.h $(ARM)/xfer_ram.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(WRITERZ_FLAGS) $(2) -c $(ARM)/emu_writerz.c -o $(PAYLOAD)/writerz-emu-$(1).o
	arm-none-eabi-gcc $(WRITERZ_FLAGS) $(2) -c $(ARM)/writer.c -o $(PAYLOAD)/writerz-code-$(1).o
	arm-none-eabi-gcc $(WRITERZ_FLAGS) $(2) $(ARM)/writerz_start.S \
	  $(PAYLOAD)/writerz-emu-$(1).o $(PAYLOAD)/writerz-code-$(1).o -o $$@.elf
	arm-none-eabi-objcopy -O binary -j .image $$@.elf $$@
endef
$(foreach id,$(EMU_IDS),$(eval $(call WRITERZ_RULE,$(id),$(NOR_$(id)))))
WRITERZ_BINS := $(addprefix $(PAYLOAD)/writerz,$(addsuffix .bin,$(EMU_IDS)))
READERZ_BINS := $(PAYLOAD)/readerz1.bin $(PAYLOAD)/readerz2.bin $(PAYLOAD)/readerz4.bin
$(PAYLOAD)/panel-%.o: $(ARM)/lcd.c $(ARM)/progress.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(LCD_FLAGS) -DPANEL_$* -mthumb -c $< -o $@
$(PAYLOAD)/lcd-code-%.o: $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/progress.h $(PAYLOAD)/crc_table.inc
	arm-none-eabi-gcc $(LCD_FLAGS) $(NOR_$*) -mthumb -c $< -o $@

# D3FP always exposes a linear array and a CTRL3 bit 0 supply gate.
# Keep this wiring out of the physical writers, including the LCD builds.
$(PAYLOAD)/guest-panel-%.o: $(ARM)/lcd.c $(ARM)/progress.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(LCD_FLAGS) -DDCT3_D3FP -DPANEL_$* -mthumb -c $< -o $@
$(PAYLOAD)/guest-lcd-code-%.o: $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/progress.h $(PAYLOAD)/crc_table.inc
	arm-none-eabi-gcc $(LCD_FLAGS) $(NOR_$*) -DDCT3_D3FP -mthumb -c $< -o $@
define LCD_READER_RULE
LCD_READERS += $(PAYLOAD)/lcd$(1)$(2).bin
$(PAYLOAD)/lcd$(1)$(2).bin: $(ARM)/reader.S $(ARM)/pup_tx.inc $(ARM)/writer.ld $(PAYLOAD)/panel-$(1).o
	arm-none-eabi-as -EB -mcpu=arm7tdmi -I$(ARM) $(LCD_AS_$(2)) --defsym LCD_READER=1 -o $$@.o $$<
	arm-none-eabi-gcc $(LCD_FLAGS) $$@.o $(PAYLOAD)/panel-$(1).o -o $$@.elf
	arm-none-eabi-objcopy -O binary -j .image $$@.elf $$@
endef
define LCD_WRITER_RULE
LCD_$(3) += $(PAYLOAD)/$(4)$(1)$(2).bin
$(PAYLOAD)/$(4)$(1)$(2).bin: $(ARM)/writer_start.S $(ARM)/pup_tx.inc $(ARM)/writer.ld $(PAYLOAD)/$(5)lcd-code-$(2).o $(PAYLOAD)/$(5)panel-$(1).o
	arm-none-eabi-gcc $(LCD_FLAGS) $$< $(PAYLOAD)/$(5)lcd-code-$(2).o $(PAYLOAD)/$(5)panel-$(1).o -o $$@.elf
	arm-none-eabi-objcopy -O binary -j .image $$@.elf $$@
endef
$(foreach m,1 2 4,$(foreach p,$(LCD_$(m)),$(eval $(call LCD_READER_RULE,$(p),$(m)))))
$(foreach m,1 2 4,$(foreach p,$(filter $(LCD_$(m)),$(WRITE_$(m))),\
  $(foreach c,$(BATCH_$(m)),$(eval $(call LCD_WRITER_RULE,$(p),$(c),BATCH,lcd)))\
  $(foreach c,$(EMU_$(m)),$(eval $(call LCD_WRITER_RULE,$(p),$(c),EMU,guestLcd,guest-)))))
# The one-start bridge uses a single SRAM program per transaction. Keep
# read and write builds distinct, including at the final link stage.
RS_FLAGS := $(filter-out -T%,$(LCD_FLAGS)) -T$(ARM)/resident.ld -DDCT3_RESIDENT
RS_DEPS := $(ARM)/resident.c $(ARM)/xfer_codec.h $(ARM)/xfer_ram.h $(ARM)/board_option.h $(ARM)/resident_start.S $(ARM)/resident.ld $(ARM)/pup_tx.inc $(ARM)/progress.h $(PAYLOAD)/crc_table.inc
$(PAYLOAD)/rs-panel-%.o: $(ARM)/lcd.c $(ARM)/progress.h
	@mkdir -p $(PAYLOAD)
	arm-none-eabi-gcc $(RS_FLAGS) -DPANEL_$* -mthumb -c $< -o $@
$(PAYLOAD)/rs-writer-%.o: $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/progress.h $(PAYLOAD)/crc_table.inc
	arm-none-eabi-gcc $(RS_FLAGS) $(NOR_$*) -mthumb -c $< -o $@
# The GM8B radio has no local display. Keep the LCD code and its CTRL3
# power path out of both the service and the separately compiled writer.
RS_NO_LCD := $(filter-out -DDCT3_LCD,$(RS_FLAGS))
$(PAYLOAD)/rs-headless-%.o: $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/progress.h $(PAYLOAD)/crc_table.inc
	arm-none-eabi-gcc $(RS_NO_LCD) $(NOR_$*) -mthumb -c $< -o $@
define RESIDENT_RULE
RS_$(if $(3),WRITERS,READERS) += $(PAYLOAD)/rs$(1)$(or $(3),$(2)).bin
$(PAYLOAD)/rs$(1)$(or $(3),$(2)).bin: $(RS_DEPS) \
    $(if $(filter-out None,$(1)),$(PAYLOAD)/rs-panel-$(1).o) \
    $(if $(3),$(PAYLOAD)/rs-$(if $(filter None,$(1)),headless,writer)-$(3).o)
	arm-none-eabi-gcc $(if $(filter None,$(1)),$(RS_NO_LCD),$(RS_FLAGS)) \
	  -DPANEL_$(1) $(HPI_$(1)) -DRESIDENT_MIB=$(2) $(SUPPLY_$(1)$(2)) \
	  $(if $(3),-DDCT3_DEVICE=0x$(3)u) -mthumb -c $$< -o $$@.o
	arm-none-eabi-gcc $(RS_FLAGS) $(ARM)/resident_start.S $$@.o $$(filter %.o,$$^) -o $$@.elf
	arm-none-eabi-objcopy -O binary -j .image $$@.elf $$@
endef
$(foreach m,1 2 4,$(foreach p,$(READ_$(m)),$(eval $(call RESIDENT_RULE,$(p),$(m)))))
$(foreach m,1 2 4,$(foreach p,$(WRITE_$(m)),\
  $(foreach c,$(RS_$(m)),$(eval $(call RESIDENT_RULE,$(p),$(m),$(c))))))
# Serial EEPROM operations have their own RAM images. The read image has no
# page program routine. Neither image links the NOR driver or the LCD.
define EEPROM_RULE
EE_$(1) += $(PAYLOAD)/ee$(1)$(2).bin
$(PAYLOAD)/ee$(1)$(2).bin: $(RS_DEPS) $(ARM)/serial_eeprom.c $(ARM)/serial_eeprom.h
	arm-none-eabi-gcc $(RS_FLAGS) -mthumb -DDCT3_EEPROM -DPANEL_$(2) $(HPI_$(2)) $(3) -c $(ARM)/resident.c -o $$@.o
	arm-none-eabi-gcc $(RS_FLAGS) -mthumb -DDCT3_EEPROM $(3) -c $(ARM)/serial_eeprom.c -o $$@.bus.o
	arm-none-eabi-gcc $(RS_FLAGS) $(ARM)/resident_start.S $$@.o $$@.bus.o -o $$@.elf
	arm-none-eabi-objcopy -O binary -j .image $$@.elf $$@
endef
$(foreach p,$(EE_PANELS),$(eval $(call EEPROM_RULE,Read,$(p))))
$(foreach p,$(EE_PANELS),$(eval $(call EEPROM_RULE,Write,$(p),-DENABLE_EEPROM_WRITE)))
# The linker keeps the early MAD2 internal services clear of BT2 and
# its stack during handoff. Only the station includes the refresh service.
API_FLAGS := $(filter-out -T%,$(RS_FLAGS)) -T$(ARM)/api_reader.ld -DPANEL_Legacy -DDCT3_HPI_EARLY \
  -DDCT3_API -ffunction-sections -fdata-sections -Wl,--gc-sections
API_READERS := $(addprefix $(PAYLOAD)/api,1.bin 2.bin Ee.bin)
$(PAYLOAD)/api1.bin: API_MODE=-DRESIDENT_MIB=1
$(PAYLOAD)/api2.bin: API_MODE=-DRESIDENT_MIB=2
$(PAYLOAD)/apiEe.bin: API_MODE=-DDCT3_EEPROM
$(PAYLOAD)/apiRefresh.bin: API_MODE=-DDCT3_EEPROM -DENABLE_EEPROM_WRITE
$(PAYLOAD)/apiEe.bin $(PAYLOAD)/apiRefresh.bin: API_BUS=$(ARM)/serial_eeprom.c
$(API_READERS) $(PAYLOAD)/apiRefresh.bin: $(RS_DEPS) $(ARM)/api_reader.ld $(ARM)/serial_eeprom.c $(ARM)/serial_eeprom.h
	arm-none-eabi-gcc $(API_FLAGS) -mthumb $(API_MODE) -c $(ARM)/resident.c -o $@.o
	$(if $(API_BUS),arm-none-eabi-gcc $(API_FLAGS) -mthumb $(API_MODE) -c $(API_BUS) -o $@.bus.o)
	arm-none-eabi-gcc $(API_FLAGS) $(ARM)/resident_start.S $@.o $(if $(API_BUS),$@.bus.o) -o $@.elf
	arm-none-eabi-objcopy -O binary -j .image $@.elf $@
$(PAYLOAD)/family_images.h: $(PAYLOAD)/pack $(API_BT2) $(API_READERS) $(EE_Read) $(BT2_IMAGES) $(addprefix $(PAYLOAD)/,$(addsuffix .bin,$(READER_NAMES))) $(LCD_READERS) $(RS_READERS)
	$< images $(PAYLOAD)
$(PAYLOAD)/station_images.h: $(PAYLOAD)/pack $(PAYLOAD)/apiRefresh.bin $(EE_Write) $(addprefix $(PAYLOAD)/writer,$(addsuffix .bin,$(DEVICE_IDS))) $(LCD_BATCH) $(RS_WRITERS)
	$< writers $(PAYLOAD)
payload: $(PAYLOAD)/family_images.h $(PAYLOAD)/station_images.h
$(PAYLOAD)/guestWriter%.bin: $(ARM)/writer_start.S $(ARM)/writer.c $(ARM)/board_option.h $(ARM)/nor_status.h $(ARM)/writer.ld $(ARM)/pup_tx.inc $(PAYLOAD)/crc_table.inc $(ARM)/progress.h
	arm-none-eabi-gcc $(ARM_FLAGS) -DDCT3_D3FP $(NOR_$*) $(ARM)/writer_start.S $(ARM)/writer.c -o $@.elf
	arm-none-eabi-objcopy -O binary -j .image $@.elf $@
$(PAYLOAD)/emulator_images.h: $(PAYLOAD)/pack $(D3FP_IMAGES) $(addprefix $(PAYLOAD)/guestWriter,$(addsuffix .bin,$(EMU_IDS))) \
		$(WRITERZ_BINS) $(READERZ_BINS) $(LCD_EMU)
	$< emulator $(PAYLOAD)
.PHONY: emulator-payload
emulator-payload: payload $(PAYLOAD)/emulator_images.h
family station: private ESP_MODE = -DDCT3_FAMILY "-I$(CURDIR)/$(PAYLOAD)"
station: private ESP_MODE += -DDCT3_STATION
family: $(PAYLOAD)/family_images.h
station: payload
family station:
	$(ESP_COMPILE) --build-path "$(CURDIR)/build/$@" $(SKETCH)

# Optional source audit. The regular bridge build needs only the ARM tools.
.PHONY: check-dsp-source
check-dsp-source: $(PAYLOAD)/rsClassic2.bin $(PAYLOAD)/rsLegacy1.bin
	@set -eu; for pair in 0:Classic2 1:Legacy1; do \
	  early=$${pair%:*}; image="$(PAYLOAD)/rs$${pair#*:}.bin"; \
	  dsp="$(PAYLOAD)/cobba-$$early"; \
	  tic54x-as --defsym EARLY=$$early -o "$$dsp.o" $(ARM)/cobba_identity.asm; \
	  tic54x-objcopy -O binary -j .text "$$dsp.o" "$$dsp.le"; \
	  dd if="$$dsp.le" of="$$dsp.be" bs=2 skip=3072 conv=swab status=none; \
	  set -- $$(arm-none-eabi-nm -S "$$image.elf" | awk '$$4 == "cobbaCode" { print $$1, $$2 }'); \
	  test "$$#" = 2; \
	  dd if="$$image" of="$$dsp.linked" bs=2 skip=$$((0x$$1 / 2)) count=$$((0x$$2 / 2)) status=none; \
	  cmp "$$dsp.be" "$$dsp.linked"; \
	  echo "C54x EARLY=$$early matches $$image"; \
	done
