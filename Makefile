# TRRS Trinkey MIDI Pedal - build helpers.
#
#   make setup    download arduino-cli + the Adafruit SAMD core into ./.tools
#                 and ./.arduino, and markdown-it-py into ./.tools/venv
#                 (project-local, nothing installed system-wide)
#   make build    compile the firmware; artifacts land in ./build
#   make upload   flash the firmware to a connected Trinkey (PORT=... to override)
#   make monitor  open the firmware's serial console
#   make factory  compile Adafruit's factory-test firmware (./factory)
#   make site     build the website in ./build/site (the overview from README.md,
#                 the settings page and both firmware images), then check it
#   make serve    serve ./build/site on http://localhost:8000
#   make clean    remove ./build
#
# Tool versions are pinned so builds are reproducible.

ARDUINO_CLI_VERSION := 1.6.0
ADAFRUIT_SAMD_VERSION := 1.7.17
MARKDOWN_IT_PY_VERSION := 4.3.0
FQBN := adafruit:samd:adafruit_TRRStrinkey_m0:usbstack=tinyusb

# Where the website is served, and the repository its links to source files go to.
SITE_URL := https://maj7.ch/trrs-midi-pedal
REPO_URL := https://github.com/maj7ch-pub/trrs_midi_pedal

SKETCH := firmware/trrs_midi_pedal
BUILD_DIR := build

# Adafruit's factory-test sketch, vendored from Adafruit_Learning_System_Guides
# at FACTORY_REF. Its libraries go into a separate folder so that they cannot
# end up in the pedal firmware's build.
FACTORY_SKETCH := factory/TRRS_Trinkey_FactoryTest
FACTORY_REF := 3887691783dd111579b1c5cc030b5069da20d1b0
FACTORY_VERSION := 2024-05-17 (3887691)
FACTORY_SOURCE := https://github.com/adafruit/Adafruit_Learning_System_Guides/tree/$(FACTORY_REF)/Factory_Tests/TRRS_Trinkey_FactoryTest
FACTORY_LIBS := "Adafruit TestBed@1.14.6" "SdFat - Adafruit Fork@2.3.103" "Adafruit NeoPixel@1.15.6"
FACTORY_USER := $(CURDIR)/.arduino/factory-user
FACTORY_BIN := $(BUILD_DIR)/factory/TRRS_Trinkey_FactoryTest.ino.bin
TOOLS_DIR := $(CURDIR)/.tools
ARDUINO_CLI := $(TOOLS_DIR)/arduino-cli
VENV := $(TOOLS_DIR)/venv
SITE_PYTHON := $(VENV)/bin/python
SITE_DEPS := $(VENV)/.markdown-it-py-$(MARKDOWN_IT_PY_VERSION)
BOSSAC := $(CURDIR)/.arduino/data/packages/adafruit/tools/bossac/1.8.0-48-gb176eee/bossac

export ARDUINO_DIRECTORIES_DATA := $(CURDIR)/.arduino/data
export ARDUINO_DIRECTORIES_DOWNLOADS := $(CURDIR)/.arduino/staging
export ARDUINO_DIRECTORIES_USER := $(CURDIR)/.arduino/user
export ARDUINO_BOARD_MANAGER_ADDITIONAL_URLS := https://adafruit.github.io/arduino-board-index/package_adafruit_index.json
export ARDUINO_BUILD_CACHE_PATH := $(CURDIR)/.arduino/cache
export ARDUINO_UPDATER_ENABLE_NOTIFICATION := false

# Keep this machine's paths out of the firmware. The core's assert()s (in
# SPI.cpp, for one) put __FILE__ into the image, and arduino-cli compiles
# from absolute paths, so without this the image would hold the checkout's
# path. The second map is for a checkout whose .arduino links to another's:
# arduino-cli then compiles from the link's target. Recursive (=), so that
# .arduino is looked up when a build runs, after `make setup`.
ARDUINO_REAL = $(realpath $(CURDIR)/.arduino)
PATH_MAP = -fmacro-prefix-map=$(CURDIR)/= $(if $(ARDUINO_REAL),-fmacro-prefix-map=$(ARDUINO_REAL)/=.arduino/)
BUILD_PROPERTIES = --build-property "compiler.c.extra_flags=$(PATH_MAP)" \
	--build-property "compiler.cpp.extra_flags=$(PATH_MAP)" \
	--build-property "compiler.S.extra_flags=$(PATH_MAP)"

# Serial port of the Trinkey (auto-detected by USB vendor id 0x239A unless given).
PORT ?= $(shell $(ARDUINO_CLI) board list --format json 2>/dev/null | python3 -c 'import json,sys; d=json.load(sys.stdin); ports=[p["port"]["address"] for p in d.get("detected_ports",[]) if p["port"].get("properties",{}).get("vid","").lower()=="0x239a"]; print(ports[0] if ports else "")' 2>/dev/null)

.PHONY: setup build upload monitor factory site serve clean

$(ARDUINO_CLI):
	sh tools/bootstrap-arduino-cli.sh $(ARDUINO_CLI_VERSION) $(TOOLS_DIR)

setup: $(ARDUINO_CLI) $(SITE_DEPS)
	$(ARDUINO_CLI) core update-index
	$(ARDUINO_CLI) core install adafruit:samd@$(ADAFRUIT_SAMD_VERSION)

# A virtual environment for the site builder's one dependency (README.md to HTML).
$(SITE_DEPS):
	python3 -m venv $(VENV)
	$(SITE_PYTHON) -m pip install --quiet --disable-pip-version-check markdown-it-py==$(MARKDOWN_IT_PY_VERSION)
	touch $@

build: $(ARDUINO_CLI)
	$(ARDUINO_CLI) compile --fqbn $(FQBN) --warnings all $(BUILD_PROPERTIES) \
		--build-path $(CURDIR)/.arduino/build --output-dir $(BUILD_DIR) $(SKETCH)
	python3 tools/bin2uf2.py $(BUILD_DIR)/trrs_midi_pedal.ino.bin $(BUILD_DIR)/trrs-midi-pedal.uf2

# Not `arduino-cli upload`: that resets the board while its boot drive is still
# mounted ("Disk Not Ejected Properly"). tools/upload.py unmounts the drive first.
upload: build
	python3 tools/upload.py --arduino-cli $(ARDUINO_CLI) --bossac $(BOSSAC) \
		--bin $(BUILD_DIR)/trrs_midi_pedal.ino.bin --port "$(PORT)"

monitor: $(ARDUINO_CLI)
	@test -n "$(PORT)" || (echo "No Trinkey found; pass PORT=/dev/cu.usbmodemXXXX" >&2; exit 1)
	$(ARDUINO_CLI) monitor -p $(PORT) -c baudrate=115200

$(FACTORY_USER)/.libraries: Makefile | $(ARDUINO_CLI)
	$(ARDUINO_CLI) lib update-index
	ARDUINO_DIRECTORIES_USER=$(FACTORY_USER) $(ARDUINO_CLI) lib install --no-deps $(FACTORY_LIBS)
	echo $(FACTORY_LIBS) > $@

factory: $(FACTORY_USER)/.libraries
	ARDUINO_DIRECTORIES_USER=$(FACTORY_USER) $(ARDUINO_CLI) compile --fqbn $(FQBN) $(BUILD_PROPERTIES) \
		--build-path $(CURDIR)/.arduino/factory-build --output-dir $(BUILD_DIR)/factory $(FACTORY_SKETCH)
	python3 tools/bin2uf2.py $(FACTORY_BIN) $(BUILD_DIR)/factory/adafruit-factory-test.uf2

site: build factory $(SITE_DEPS)
	$(SITE_PYTHON) tools/make_site.py --web web --site site --readme README.md --out $(BUILD_DIR)/site \
		--config-h $(SKETCH)/config.h \
		--pedal-bin $(BUILD_DIR)/trrs_midi_pedal.ino.bin --pedal-uf2 $(BUILD_DIR)/trrs-midi-pedal.uf2 \
		--factory-bin $(FACTORY_BIN) --factory-uf2 $(BUILD_DIR)/factory/adafruit-factory-test.uf2 \
		--factory-version "$(FACTORY_VERSION)" \
		--factory-source "$(FACTORY_SOURCE)" \
		--site-url $(SITE_URL) --repo-url $(REPO_URL)
	python3 tools/check_site.py $(BUILD_DIR)/site

serve: site
	@echo "Open http://localhost:8000/ (the settings page: http://localhost:8000/settings/) in Chrome, Edge or Firefox"
	cd $(BUILD_DIR)/site && python3 -m http.server 8000 --bind 127.0.0.1

clean:
	rm -rf $(BUILD_DIR)
