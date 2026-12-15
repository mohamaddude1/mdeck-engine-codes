# SPDX-License-Identifier: MPL-2.0
# MDeck Engine Codes. Native QNX program: Diag is native-only
# (module/guest Diag::init fails). Desktop simulator = host build, --sim.
#
# Community build layout: clone the NBTFoundry SDK beside this repo
# (../sdk, pinned in release/sdk.ref) or point NBT_SDK_DIR at it.
# The NBT toolchain defaults to the SDK's own install location
# (run "make toolchain" in the SDK); override NBT_TOOLCHAIN to use
# an existing toolchain checkout instead. Examples:
#   make test
#   make qnx NBT_SDK_DIR=/path/to/sdk NBT_TOOLCHAIN=/path/to/nbt-toolchain-1.3.0
NBT_SDK_DIR ?= ../sdk
# Absolute: the SDK sub-make runs in the SDK dir, relative paths break there.
override NBT_SDK_DIR := $(abspath $(NBT_SDK_DIR))
ifdef NBT_TOOLCHAIN
override NBT_TOOLCHAIN := $(abspath $(NBT_TOOLCHAIN))
endif
NBT_SDK_BUILD_DIR := $(abspath build)/sdk
include $(NBT_SDK_DIR)/nbt-sdk.mk
CXX ?= g++
export TMPDIR := $(abspath build)
$(shell mkdir -p build screenshots)
HOST_CXXFLAGS := -O2 -std=c++11 -Wall -Wextra -fno-exceptions -fno-rtti \
	-Isrc $(NBT_SDK_INC) $(NBT_SDK_UI_INC)
VERSION ?= 0.5.9
# Signing inputs have no defaults: the packager supplies their own
# sequence number, NBT Manager checkout and signing key, e.g.
#   make package MANAGER_DIR=../manager APP_KEY=/path/to/key.pem SEQ=1
SEQ ?=
MANAGER_DIR ?=
APP_KEY ?=

.PHONY: all test sim host qnx qnx-split libs-qnx package package-staging check clean
all: test sim qnx

# --- tests + registry/policy exactness ---
build/test: tests/test_core.cpp src/*.hpp
	mkdir -p build
	$(CXX) -O2 -std=c++11 -Wall -Wextra -Isrc $< -o $@
test: build/test
	./build/test
	$(CXX) -O2 -std=c++11 -Wall -Wextra -Isrc tests/test_dtc.cpp -o build/test-dtc && ./build/test-dtc
	$(CXX) -O2 -std=c++11 -Wall -Wextra -Isrc tests/test_settings.cpp -o build/test-settings && ./build/test-settings
	$(CXX) -O2 -std=c++11 -Wall -Wextra -Isrc tests/test_hsfz.cpp -o build/test-hsfz -lpthread && ./build/test-hsfz
	python3 tools/check_registry.py
	@for n in 1 2 3 4 5; do \
		$(CXX) -O2 -std=c++11 -Wall -Wextra -Isrc -DMDECK_ECU_PART=$$n \
			tests/test_part.cpp -o build/test-part$$n && \
		./build/test-part$$n || exit 1; done

# --- desktop simulator: screenshot renders (real LVGL-kit pages, mock car) ---
# Renderer only (like SDK ui-gallery): UI libs, no EGL/GLES/X11 dev needed.
UI_RENDER_LIBS := $(addprefix $(NBT_SDK_BUILD_DIR)/lib/,libnbt-ui-host.a \
	libnbt-ui-text-host.a libnbt-ui-fonts-host.a libnbt-lvgl-host.a \
	libnbt-sdk-host.a)
build/sim-render: src/sim.cpp src/*.hpp
	mkdir -p build screenshots
	+@CPATH=$(abspath $(NBT_SDK_DIR))/third_party/OpenGL-Registry/api:$(abspath $(NBT_SDK_DIR))/third_party/EGL-Registry/api $(NBT_SDK_MAKE) $(UI_RENDER_LIBS)
	$(CXX) $(HOST_CXXFLAGS) $< $(UI_RENDER_LIBS) -lm -lpthread -o $@
sim: build/sim-render
	./build/sim-render screenshots
	python3 -c "from PIL import Image;import glob,os;[(Image.open(p).save(p[:-4]+'.png'),os.remove(p)) for p in glob.glob('screenshots/*.ppm')]"
	ls -l screenshots

# --- desktop simulator: interactive window with the mock car (--sim) ---
build/clear-codes-host: src/main.cpp src/*.hpp $(NBT_SDK_UI_HOST_LIBS)
	mkdir -p build
	$(CXX) $(HOST_CXXFLAGS) -DMDECK_SIM $< $(NBT_SDK_UI_HOST_LIBS) \
		$(NBT_SDK_HOST_LDLIBS) -o $@
host: build/clear-codes-host
	@echo "run: ./build/clear-codes-host --sim (needs X11/EGL/GLESv2 dev, SDK README)"

# --- head unit: ordinary QNX 6.5 ARMv7 program, NBT toolchain, no SDP ---
libs-qnx: $(NBT_SDK_UI_QNX_LIBS)
	ls -l $(NBT_SDK_BUILD_DIR)/lib/*-qnx.a
build/obj/main-qnx.o: src/main.cpp src/*.hpp
	mkdir -p build/obj
	$(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) $(NBT_QNX_SDK_INC) $(NBT_SDK_INC) \
		$(NBT_SDK_UI_INC) -O2 -std=c++11 -Wall -Wextra \
		-fno-exceptions -fno-rtti -Isrc -c $< -o $@
build/mdeck-clear-codes-qnx: build/obj/main-qnx.o $(NBT_SDK_UI_QNX_LIBS)
	$(call nbt_qnx_link,$@,build/obj/main-qnx.o $(NBT_SDK_UI_QNX_LIBS),$(NBT_SDK_QNX_LDLIBS))
	file $@; ls -l $@
qnx: build/mdeck-clear-codes-qnx
	$(NBT_MOD_READELF) -h -d build/mdeck-clear-codes-qnx | head -n 30
	@$(NBT_LLVM_BIN)/llvm-nm -D --defined-only build/mdeck-clear-codes-qnx | grep -qw kdMain \
		&& echo "OK: kdMain exported" || echo "kdMain NOT exported"

# Installable-today split binaries (manager 160-char policy cap: 8 ECUs/app)
build/obj/main-qnx-part%.o: src/main.cpp src/*.hpp
	mkdir -p build/obj
	$(NBT_QNX_CXX) $(NBT_QNX_CXXFLAGS) $(NBT_QNX_SDK_INC) $(NBT_SDK_INC) \
		$(NBT_SDK_UI_INC) -O2 -std=c++11 -Wall -Wextra \
		-fno-exceptions -fno-rtti -DMDECK_ECU_PART=$* -Isrc -c $< -o $@
build/mdeck-clear-codes-part%-qnx: build/obj/main-qnx-part%.o $(NBT_SDK_UI_QNX_LIBS)
	$(call nbt_qnx_link,$@,$< $(NBT_SDK_UI_QNX_LIBS),$(NBT_SDK_QNX_LDLIBS))
qnx-split: build/mdeck-clear-codes-part1-qnx build/mdeck-clear-codes-part2-qnx \
		build/mdeck-clear-codes-part3-qnx build/mdeck-clear-codes-part4-qnx \
		build/mdeck-clear-codes-part5-qnx
	ls -l build/mdeck-clear-codes-part*-qnx

check: test qnx
	@echo "check-static-init (app object):"
	@if $(NBT_MOD_READELF) -S build/obj/main-qnx.o | grep -E '\.init_array|\.ctors'; \
		then echo "FAIL: static constructors"; exit 1; \
		else echo "OK: no .init_array/.ctors in app object"; fi

# --- packaging: signed .nbt needs NBT Manager tools/package.py + your
# signing key. package-staging is the exact unsigned payload set;
# `make package MANAGER_DIR=... APP_KEY=... SEQ=...` signs it. No
# catalogue asset is packaged: no fault-title data ships with this app. ---
package-staging: qnx test
	mkdir -p build/package-staging/release
	cp build/mdeck-clear-codes-qnx build/package-staging/
	cp release/package.args release/bridge-diag.policy release/icon.png \
		release/sdk.ref build/package-staging/release/
	cp README.md build/package-staging/
	cd build/package-staging && sha256sum mdeck-clear-codes-qnx \
		release/package.args release/icon.png > SHA256SUMS && cat SHA256SUMS
	@echo "UNSIGNED staging only - not installable until signed (.nbt)"
package: qnx
	@test -n "$(MANAGER_DIR)" -a -f "$(MANAGER_DIR)/tools/package.py" || { \
		echo "MANAGER_DIR with tools/package.py required (NBT Manager repo)"; \
		echo "unsigned payload: make package-staging"; exit 1; }
	@test -n "$(APP_KEY)" -a -f "$(APP_KEY)" || { \
		echo "APP_KEY=<your signing key .pem> required"; exit 1; }
	@test -n "$(SEQ)" || { echo "SEQ=<package sequence> required"; exit 1; }
	python3 -c "import subprocess,sys; args=[l.strip() for l in \
		open('release/package.args') if l.strip() and not l.startswith('#')]; \
		sys.exit(subprocess.call([sys.executable, \
		'$(MANAGER_DIR)/tools/package.py'] + args + \
		['--version','$(VERSION)','--sequence','$(SEQ)', \
		 '--key','$(APP_KEY)','--output', \
		 'build/mdeck-engine-codes-$(VERSION)-seq$(SEQ).nbt', \
		 'build/mdeck-clear-codes-qnx']))"
	ls -l build/*.nbt

clean:
	rm -rf build
