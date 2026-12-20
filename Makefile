CC ?= cc
AR ?= ar
PKG_CONFIG ?= pkg-config
PREFIX ?= /usr/local
SYSCONFDIR ?= $(PREFIX)/etc
DESTDIR ?=
CFLAGS ?= -O2 -g
# Avoid contraction: the historical voice's floating-point evaluation is audible.
CFLAGS += -std=c11 -Wall -Wextra -ffp-contract=off -fsigned-char
SPEECHD_CFLAGS ?= -I$(shell $(PKG_CONFIG) --variable=includedir speech-dispatcher)
SPEECHD_LIBS ?= -L$(shell $(PKG_CONFIG) --variable=libdir speech-dispatcher) -lspeechd_module
XML_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags libxml-2.0)
XML_LIBS ?= $(shell $(PKG_CONFIG) --libs libxml-2.0)
GIO_CFLAGS ?= $(shell $(PKG_CONFIG) --cflags gio-unix-2.0)
GIO_LIBS ?= $(shell $(PKG_CONFIG) --libs gio-unix-2.0)
.PHONY: all core test install clean spiel install-spiel
all: build/sd_synthe3_ng build/libsynthe3.a
# Portable core: no Speech Dispatcher or XML headers/libraries.
core: build/libsynthe3.a
build:
	mkdir -p $@
build/engine.o: src/engine.c src/engine.h src/voice_data.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/dsp.o: src/dsp.c src/dsp.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/text.o: src/text.c src/text.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/levels.o: src/levels.c src/levels.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
build/module.o: src/module.c src/engine.h src/dsp.h src/text.h src/ssml.h src/levels.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SPEECHD_CFLAGS) $(XML_CFLAGS) -Isrc/compat -c $< -o $@
build/ssml.o: src/ssml.c src/ssml.h src/text.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(XML_CFLAGS) -c $< -o $@
build/libsynthe3.a: build/engine.o build/dsp.o build/text.o build/levels.o
	$(AR) rcs $@ $^
build/sd_synthe3_ng: build/module.o build/ssml.o build/levels.o build/engine.o build/dsp.o build/text.o
	$(CC) $^ $(LDFLAGS) $(SPEECHD_LIBS) $(XML_LIBS) -lm -o $@
# Spiel provider (optional): GLib/GIO in addition to libxml2.
spiel: build/synthe3-ng-spiel build/check_spiel
build/spiel.o: src/spiel.c src/engine.h src/dsp.h src/text.h src/ssml.h src/levels.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GIO_CFLAGS) $(XML_CFLAGS) -c $< -o $@
build/synthe3-ng-spiel: build/spiel.o build/ssml.o build/levels.o build/engine.o build/dsp.o build/text.o
	$(CC) $^ $(LDFLAGS) $(GIO_LIBS) $(XML_LIBS) -lm -o $@
build/check_spiel: tests/check_spiel.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(GIO_CFLAGS) $< $(LDFLAGS) $(GIO_LIBS) -o $@
# Historical PCM oracle: retain the pre-adjustment defaults for fingerprint tests.
build/sd_synthe3_ng_historical: src/module.c src/ssml.c src/ssml.h src/levels.c src/levels.h src/engine.c src/dsp.c src/text.c src/engine.h src/dsp.h src/text.h src/voice_data.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SPEECHD_CFLAGS) $(XML_CFLAGS) -Isrc/compat -DS3_OUTPUT_GAIN_DB=0 -DS3_PITCH_BASE=6 src/module.c src/ssml.c src/levels.c src/engine.c src/dsp.c src/text.c $(LDFLAGS) $(SPEECHD_LIBS) $(XML_LIBS) -lm -o $@
build/check_text: tests/check_text.c build/libsynthe3.a src/text.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc $< build/libsynthe3.a $(LDFLAGS) -o $@
# White-box: includes engine.c to inspect the phonemes.
build/check_engine: tests/check_engine.c src/engine.c src/engine.h src/voice_data.h | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc $< $(LDFLAGS) -lm -o $@
.PHONY: test-core
test-core: build/check_text build/check_engine
	./build/check_text
	./build/check_engine
test: all build/sd_synthe3_ng_historical test-core test-api
	python3 -m unittest discover -s tests -v
install: all
	install -Dm755 build/sd_synthe3_ng $(DESTDIR)$(PREFIX)/libexec/synthe3-ng/sd_synthe3_ng
	install -Dm644 config/synthe3_ng.conf $(DESTDIR)$(SYSCONFDIR)/speech-dispatcher/modules/synthe3_ng.conf
	install -d $(DESTDIR)$(PREFIX)/share/licenses/synthe3-ng $(DESTDIR)$(PREFIX)/share/doc/synthe3-ng
	install -m644 upstream/LICENSE-* LICENSE.md $(DESTDIR)$(PREFIX)/share/licenses/synthe3-ng/
	install -m644 README.md UPSTREAM.md UPSTREAM.fr.md $(DESTDIR)$(PREFIX)/share/doc/synthe3-ng/
	cp -r docs $(DESTDIR)$(PREFIX)/share/doc/synthe3-ng/
install-spiel: spiel
	install -Dm755 build/synthe3-ng-spiel $(DESTDIR)$(PREFIX)/libexec/synthe3-ng/synthe3-ng-spiel
	install -d $(DESTDIR)$(PREFIX)/share/dbus-1/services
	sed 's|@LIBEXECDIR@|$(PREFIX)/libexec/synthe3-ng|' config/org.synthe3ng.Speech.Provider.service.in \
		> $(DESTDIR)$(PREFIX)/share/dbus-1/services/org.synthe3ng.Speech.Provider.service
clean:
	rm -rf build
.PHONY: sanitize
sanitize: | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -O1 -fsanitize=address,undefined,float-cast-overflow -Isrc tests/fuzz_engine.c src/engine.c src/dsp.c -lm -o build/fuzz_engine
	./build/fuzz_engine
	$(CC) $(CPPFLAGS) $(CFLAGS) -O1 -fsanitize=address,undefined -Isrc tests/check_text.c src/text.c -o build/check_text_sanitize
	./build/check_text_sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -O1 -fsanitize=address,undefined -Isrc tests/check_engine.c -lm -o build/check_engine_sanitize
	./build/check_engine_sanitize
	$(CC) $(CPPFLAGS) $(CFLAGS) -O1 -fsanitize=address,undefined -Isrc tests/check_api.c src/api.c src/levels.c src/engine.c src/dsp.c src/text.c -lm -pthread -o build/check_api_sanitize
	./build/check_api_sanitize
# Coverage-guided fuzzing (clang + libFuzzer + ASan/UBSan). Corpora and crash
# reproducers stay in build/fuzz. nix develop sets FUZZ_CC to clang. Example:
#   nix develop --command make fuzz FUZZ_TIME=900 FUZZ_JOBS=2
FUZZ_CC ?= clang
FUZZ_TIME ?= 300
FUZZ_JOBS ?= 1
FUZZ_TARGETS = render text stream module nvda spiel
FUZZ_FLAGS = -g -O1 -std=c11 -ffp-contract=off -fsigned-char -fno-sanitize-recover=all \
	-fsanitize=fuzzer,address,undefined,float-cast-overflow -Isrc
.PHONY: fuzz fuzz-build
fuzz-build: $(FUZZ_TARGETS:%=build/fuzz/%)
build/fuzz/render build/fuzz/stream build/fuzz/nvda: build/fuzz/%: tests/libfuzz_%.c src/api.c src/levels.c src/engine.c src/dsp.c src/text.c src/api.h src/levels.h src/engine.h src/dsp.h src/text.h src/voice_data.h
	@mkdir -p build/fuzz
	$(FUZZ_CC) $(FUZZ_FLAGS) $< $(API_SOURCES) -lm -o $@
build/fuzz/text: tests/libfuzz_text.c src/text.c src/text.h
	@mkdir -p build/fuzz
	$(FUZZ_CC) $(FUZZ_FLAGS) $< src/text.c -o $@
build/fuzz/module: tests/libfuzz_module.c src/module.c src/ssml.c src/levels.c src/engine.c src/dsp.c src/text.c src/ssml.h src/levels.h src/engine.h src/dsp.h src/text.h src/voice_data.h
	@mkdir -p build/fuzz
	$(FUZZ_CC) $(FUZZ_FLAGS) $(SPEECHD_CFLAGS) $(XML_CFLAGS) -Isrc/compat $< src/ssml.c src/levels.c src/engine.c src/dsp.c src/text.c $(XML_LIBS) -lm -o $@
build/fuzz/spiel: tests/libfuzz_spiel.c src/spiel.c src/ssml.c src/levels.c src/engine.c src/dsp.c src/text.c src/ssml.h src/levels.h src/engine.h src/dsp.h src/text.h src/voice_data.h
	@mkdir -p build/fuzz
	$(FUZZ_CC) $(FUZZ_FLAGS) $(GIO_CFLAGS) $(XML_CFLAGS) $< src/ssml.c src/levels.c src/engine.c src/dsp.c src/text.c $(GIO_LIBS) $(XML_LIBS) -lm -o $@
build/fuzz/seeded: tools/fuzz_seeds.py upstream/testSentences.txt
	python3 tools/fuzz_seeds.py build/fuzz/corpus && touch $@
fuzz: fuzz-build build/fuzz/seeded
	for t in $(FUZZ_TARGETS); do \
		mkdir -p build/fuzz/crashes/$$t; \
		dict=; case $$t in render) len=244;; nvda) len=1024;; module|spiel) len=8192; dict=-dict=tests/fuzz_ssml.dict;; *) len=4096;; esac; \
		./build/fuzz/$$t $$dict -max_len=$$len -max_total_time=$(FUZZ_TIME) -jobs=$(FUZZ_JOBS) -workers=$(FUZZ_JOBS) \
			-artifact_prefix=build/fuzz/crashes/$$t/ build/fuzz/corpus/$$t || exit 1; \
	done
# Requires SPEECHD_ADDRESS pointing to an isolated test server. Silent playback.
SPEECHD_CLIENT_LIBS ?= -L$(shell $(PKG_CONFIG) --variable=libdir speech-dispatcher) -lspeechd
build/check_speechd: tests/check_speechd.c | build
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SPEECHD_CFLAGS) $< $(LDFLAGS) $(SPEECHD_CLIENT_LIBS) -pthread -o $@

# DLL and native shared library use separate outputs: never mix target objects.
API_SOURCES = src/api.c src/levels.c src/engine.c src/dsp.c src/text.c
API_HEADERS = src/api.h src/levels.h src/engine.h src/dsp.h src/text.h src/voice_data.h
.PHONY: api windows
api: build/libsynthe3.so build/render_api build/check_api
build/libsynthe3.so: $(API_SOURCES) $(API_HEADERS) | build
	$(CC) $(CPPFLAGS) $(CFLAGS) -DS3_API_BUILD -fPIC -fvisibility=hidden -shared $(API_SOURCES) $(LDFLAGS) -lm -o $@
WINDOWS_CC ?= x86_64-w64-mingw32-gcc
WINDOWS_LDFLAGS ?= -static -static-libgcc
windows: build/windows-x64/synthe3.dll build/windows-x64/render_api.exe build/windows-x64/check_api.exe
build/windows-x64:
	mkdir -p $@
build/windows-x64/synthe3.dll build/windows-x64/libsynthe3.dll.a &: $(API_SOURCES) $(API_HEADERS) | build/windows-x64
	$(WINDOWS_CC) $(CPPFLAGS) $(CFLAGS) -DS3_API_BUILD -shared $(API_SOURCES) $(LDFLAGS) $(WINDOWS_LDFLAGS) -Wl,--exclude-all-symbols,--out-implib,build/windows-x64/libsynthe3.dll.a -lm -o build/windows-x64/synthe3.dll

build/render_api: tools/render_api.c src/text.c src/text.h src/api.h build/libsynthe3.so
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc tools/render_api.c src/text.c -Lbuild -lsynthe3 -Wl,-rpath,'$$ORIGIN' $(LDFLAGS) -o $@
build/check_api: tests/check_api.c src/api.h build/libsynthe3.so
	$(CC) $(CPPFLAGS) $(CFLAGS) -Isrc $< -Lbuild -lsynthe3 -Wl,-rpath,'$$ORIGIN' $(LDFLAGS) -pthread -o $@
build/windows-x64/render_api.exe: tools/render_api.c src/text.c src/text.h src/api.h build/windows-x64/synthe3.dll build/windows-x64/libsynthe3.dll.a
	$(WINDOWS_CC) $(CPPFLAGS) $(CFLAGS) -Isrc tools/render_api.c src/text.c build/windows-x64/libsynthe3.dll.a $(LDFLAGS) $(WINDOWS_LDFLAGS) -o $@
build/windows-x64/check_api.exe: tests/check_api.c src/api.h build/windows-x64/synthe3.dll build/windows-x64/libsynthe3.dll.a
	$(WINDOWS_CC) $(CPPFLAGS) $(CFLAGS) -Isrc $< build/windows-x64/libsynthe3.dll.a $(LDFLAGS) $(WINDOWS_LDFLAGS) -o $@
.PHONY: test-api
test-api: api
	./build/check_api

.PHONY: nvda-addon
NVDA_DLL ?= build/windows-x64/synthe3.dll
nvda-addon:
	python3 tools/build_nvda_addon.py --dll $(NVDA_DLL)
