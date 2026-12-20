# Fernwire
#   make          build the app           -> build/fernwire.exe (the only app exe)
#   make run      build and run build/fernwire.exe (always, whatever BUILD says)
#   make test     build and run all unit tests (no raylib, no audio device)
#   make verify   clean-room check: rebuild everything from scratch in
#                 build/verify (make -B), run the tests, link the app
#   make clean
#
# Only the main build (build/) makes an app exe. A build anywhere else
# (make BUILD=build/x ..., make verify) links the app as fernwire.linkcheck:
# proof that it links, but not a stale exe to launch by mistake.
#
# Override the raylib location with: make RAYLIB_PATH=D:/somewhere/raylib/src

RAYLIB_PATH ?= C:/raylib/raylib/src

CC      ?= gcc
CFLAGS  ?= -std=c17 -O2 -Wall -Wextra -Wpedantic -Wshadow -Wstrict-prototypes
DEPFLAGS = -MMD -MP

MAIN_BUILD := build
BUILD := $(MAIN_BUILD)
VERIFY_BUILD := $(MAIN_BUILD)/verify

DSP_SRC    := $(wildcard src/dsp/*.c)
MIDI_SRC   := $(wildcard src/midi/*.c)
IO_SRC     := $(wildcard src/io/*.c)
ENGINE_SRC := $(wildcard src/engine/*.c)
RACK_SRC   := $(wildcard src/rack/*.c)
PLAT_SRC   := $(wildcard src/platform/*.c)
APP_SRC    := $(wildcard src/app/*.c)
TEST_SRC   := $(wildcard tests/*.c)

DSP_OBJ    := $(DSP_SRC:%.c=$(BUILD)/%.o)
MIDI_OBJ   := $(MIDI_SRC:%.c=$(BUILD)/%.o)
IO_OBJ     := $(IO_SRC:%.c=$(BUILD)/%.o)
ENGINE_OBJ := $(ENGINE_SRC:%.c=$(BUILD)/%.o)
RACK_OBJ   := $(RACK_SRC:%.c=$(BUILD)/%.o)
PLAT_OBJ   := $(PLAT_SRC:%.c=$(BUILD)/%.o)
APP_OBJ    := $(APP_SRC:%.c=$(BUILD)/%.o)
TEST_OBJ   := $(TEST_SRC:%.c=$(BUILD)/%.o)

CORE_OBJ := $(DSP_OBJ) $(MIDI_OBJ) $(IO_OBJ) $(ENGINE_OBJ) $(RACK_OBJ)

ifeq ($(BUILD),$(MAIN_BUILD))
APP   := $(BUILD)/fernwire.exe
else
APP   := $(BUILD)/fernwire.linkcheck
endif
TESTS := $(BUILD)/fernwire_tests.exe

APP_LIBS := -L$(RAYLIB_PATH) -lraylib -lopengl32 -lgdi32 -lwinmm -lole32 -lm
# Static runtime so the exe runs outside the w64devkit shell.
STATIC   := -static

.PHONY: all run test verify check-dsp clean

all: $(APP)

# Windows locks a running exe: if Fernwire is open the link fails, and the
# old exe would stay (and look like the new code didn't take). Say so.
$(APP): $(CORE_OBJ) $(PLAT_OBJ) $(APP_OBJ)
	@$(CC) $^ -o $@ $(APP_LIBS) $(STATIC) || { \
	  echo ""; \
	  echo "*** could not write $@ - is Fernwire still open? Close it and run make again."; \
	  echo "*** (the old $@ is unchanged and would show the old build)"; exit 1; }
	@echo "linked $@"

# Tests link only dsp + midi + io + engine + rack: no raylib, no miniaudio. If core code
# ever depends on either, this fails to build.
$(TESTS): $(CORE_OBJ) $(TEST_OBJ)
	$(CC) $^ -o $@ -lm -pthread $(STATIC)

# dsp / midi / io / engine: plain C17, only src/ on the include path.
$(BUILD)/src/dsp/%.o: src/dsp/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -c $< -o $@

$(BUILD)/src/midi/%.o: src/midi/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -c $< -o $@

$(BUILD)/src/io/%.o: src/io/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -c $< -o $@

$(BUILD)/src/engine/%.o: src/engine/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -c $< -o $@

# rack: the rack UI's logic (layout, hit-testing, cables, undo, browser),
# plain C without raylib so the tests cover it.
$(BUILD)/src/rack/%.o: src/rack/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -c $< -o $@

# platform: sees miniaudio's header (the copy raylib ships), never raylib.
$(BUILD)/src/platform/%.o: src/platform/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -I$(RAYLIB_PATH)/external -c $< -o $@

# app: the only code that sees raylib.
$(BUILD)/src/app/%.o: src/app/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -I$(RAYLIB_PATH) -c $< -o $@

$(BUILD)/tests/%.o: tests/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(DEPFLAGS) -Isrc -Itests -c $< -o $@

# Always the main build, so `make run` never starts a scratch build's app.
run:
	@"$(MAKE)" --no-print-directory BUILD=$(MAIN_BUILD) $(MAIN_BUILD)/fernwire.exe
	@exe=$$(stat -c %Y $(MAIN_BUILD)/fernwire.exe); \
	 stale=$$(stat -c '%Y %n' $(CORE_OBJ) $(PLAT_OBJ) $(APP_OBJ) | awk -v e=$$exe '$$1 > e {print $$2; exit}'); \
	 if [ -n "$$stale" ]; then echo "*** $(MAIN_BUILD)/fernwire.exe is older than $$stale: not running a stale build"; exit 1; fi
	./$(MAIN_BUILD)/fernwire.exe

# Everything rebuilt from scratch (-B: no stale objects trusted, nothing
# deleted), tests run, app linked as build/verify/fernwire.linkcheck.
verify:
	@"$(MAKE)" --no-print-directory -B BUILD=$(VERIFY_BUILD) test all
	@echo "verify: clean rebuild in $(VERIFY_BUILD) passed (app linked as fernwire.linkcheck; the app to run is $(MAIN_BUILD)/fernwire.exe)"

test: check-dsp $(TESTS)
	./$(TESTS)

# Guard the core rules: src/dsp and src/midi never touch raylib, miniaudio
# or the OS, and never allocate or lock (the audio path is real-time safe).
check-dsp:
	@if grep -rnE 'raylib|raymath|rlgl|miniaudio|windows\.h|mmsystem' src/dsp src/midi src/io src/engine src/rack; then \
		echo "error: src/dsp, src/midi, src/io, src/engine and src/rack must not reference raylib, miniaudio or the OS"; exit 1; fi
	@if grep -rnE '\b(malloc|calloc|realloc|free|mtx_lock|pthread_mutex|EnterCriticalSection)\s*\(' src/dsp src/midi; then \
		echo "error: src/dsp and src/midi must not allocate or lock"; exit 1; fi
	@echo "check-dsp: src/dsp, src/midi, src/io, src/engine and src/rack are raylib-free and OS-free; src/dsp and src/midi are allocation-free and lock-free"

clean:
	rm -rf $(BUILD)

-include $(CORE_OBJ:.o=.d) $(PLAT_OBJ:.o=.d) $(APP_OBJ:.o=.d) $(TEST_OBJ:.o=.d)
