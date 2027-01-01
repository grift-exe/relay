# Relay PS5
#   make test   host tests (clang)
#   make        the PS5 payload (run tools/get-deps.sh and tools/get-sdk.sh once first)

BUILD := build/host
GEN := $(BUILD)/gen
CC_HOST := clang
HFLAGS := -std=c11 -Wall -Wextra -Werror -Wframe-larger-than=8192 -O1 -g -Isrc -I$(GEN) -D_DEFAULT_SOURCE

# http.c, and what it uses for connections of its own
HTTP := src/http.c src/names.c src/tls.c
CORE := src/util.c src/log.c src/json.c src/ui_text.c $(HTTP) src/parts.c src/fs.c src/history.c src/exhistory.c src/settings.c src/resolve.c src/md5.c src/torbox.c src/realdebrid.c src/alldebrid.c src/tor_rules.c src/dl.c

.PHONY: all ps5 test clean

all: ps5

DEPS_CC := $(CC_HOST)
DEPS_BUILD := $(BUILD)/deps
include tools/mk/deps.mk
ARC := src/arc.c src/arc_rar.c src/arc_7z.c src/arc_zip.c src/extract.c
HDEPS := $(DEPS_INC) -DHAVE_CONFIG_H -D__LIBARCHIVE_BUILD

# What tools/get-sdk.sh prepared, unless another SDK is given. A plain v0.50 SDK does not start on firmware 14.23+.
ifneq ($(wildcard third_party/ps5-payload-sdk),)
PS5_PAYLOAD_SDK ?= $(CURDIR)/third_party/ps5-payload-sdk
LLVM_CONFIG ?= $(CURDIR)/third_party/ps5-llvm/llvm-config
export PS5_PAYLOAD_SDK LLVM_CONFIG
endif

ps5:
ifndef PS5_PAYLOAD_SDK
	$(error PS5_PAYLOAD_SDK is undefined: run tools/get-sdk.sh)
endif
	$(MAKE) -f tools/mk/ps5.mk

test: $(DEPS_O)
	@mkdir -p $(GEN)
	python3 tools/embed_web.py web/index.html $(GEN)/web_index.h HTML_INDEX
	python3 tools/embed_web.py web/start.html $(GEN)/web_start.h HTML_START
	for f in web/art/*; do n=$$(basename $$f); python3 tools/embed_web.py $$f $(GEN)/art_$${n%.*}_$${n##*.}.h ART_$${n%.*}; done
	$(CC_HOST) $(HFLAGS) src/util.c src/json.c $(HTTP) src/log.c tests/test_parse.c -lpthread -o $(BUILD)/test_parse
	./$(BUILD)/test_parse
	$(CC_HOST) $(HFLAGS) src/util.c $(HTTP) src/log.c src/resolve.c tests/test_resolve.c -lpthread -o $(BUILD)/test_resolve
	./$(BUILD)/test_resolve
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c src/fs.c tests/test_fs.c -lpthread -o $(BUILD)/test_fs
	./$(BUILD)/test_fs > $(BUILD)/test_fs.out || (cat $(BUILD)/test_fs.out; false)
	grep checks $(BUILD)/test_fs.out
	$(CC_HOST) $(HFLAGS) $(CORE) tests/no_stream.c tests/test_dl_local.c -lpthread -o $(BUILD)/test_dl_local
	./$(BUILD)/test_dl_local > $(BUILD)/test_dl_local.out || (grep -E "FAIL|checks" $(BUILD)/test_dl_local.out; false)
	grep checks $(BUILD)/test_dl_local.out
	$(CC_HOST) $(HFLAGS) $(HDEPS) -fsyntax-only $(ARC) src/platform_ps5.c src/pkg.c src/stream.c src/precheck.c src/easysetup.c src/catch.c src/catalog.c src/homebrew.c src/saved.c src/updates.c src/web.c src/launcher.c src/main.c
	$(CC_HOST) $(HFLAGS) $(HDEPS) src/util.c src/log.c src/json.c src/ui_text.c src/fs.c src/exhistory.c $(ARC) tests/no_pkg.c tests/test_extract.c $(DEPS_O) -lpthread -o $(BUILD)/test_extract
	./$(BUILD)/test_extract tests/archives > $(BUILD)/test_extract.out || (grep -E "FAIL|checks" $(BUILD)/test_extract.out; false)
	grep checks $(BUILD)/test_extract.out
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c src/fs.c src/settings.c tests/test_settings.c -lpthread -o $(BUILD)/test_settings
	./$(BUILD)/test_settings
	$(CC_HOST) $(HFLAGS) $(CORE) src/pkg.c tests/no_stream.c tests/test_pkg.c -lpthread -o $(BUILD)/test_pkg
	./$(BUILD)/test_pkg
	$(CC_HOST) $(HFLAGS) $(CORE) tests/test_stream.c -lpthread -o $(BUILD)/test_stream
	./$(BUILD)/test_stream > $(BUILD)/test_stream.out || (grep -E "FAIL|checks" $(BUILD)/test_stream.out; false)
	grep checks $(BUILD)/test_stream.out
	$(CC_HOST) $(HFLAGS) $(CORE) src/catch.c src/saved.c tests/no_stream.c tests/test_catch.c -lpthread -o $(BUILD)/test_catch
	./$(BUILD)/test_catch
	$(CC_HOST) $(HFLAGS) $(CORE) tests/no_stream.c tests/test_torbox.c -lpthread -o $(BUILD)/test_torbox
	./$(BUILD)/test_torbox
	$(CC_HOST) $(HFLAGS) $(CORE) src/grab.c tests/no_stream.c tests/test_grab.c -lpthread -o $(BUILD)/test_grab
	./$(BUILD)/test_grab > $(BUILD)/test_grab.out || (grep -E "FAIL|checks" $(BUILD)/test_grab.out; false)
	grep checks, $(BUILD)/test_grab.out
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c $(HTTP) src/fs.c src/saved.c tests/test_saved.c -lpthread -o $(BUILD)/test_saved
	./$(BUILD)/test_saved
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c src/fs.c $(HTTP) tests/test_catalog.c -lpthread -o $(BUILD)/test_catalog
	./$(BUILD)/test_catalog
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c src/fs.c $(HTTP) tests/test_homebrew.c -lcrypto -lpthread -o $(BUILD)/test_homebrew
	./$(BUILD)/test_homebrew
	$(CC_HOST) $(HFLAGS) src/log.c src/json.c src/ui_text.c src/util.c src/rest.c tests/test_rest.c -lpthread -o $(BUILD)/test_rest
	./$(BUILD)/test_rest
	$(CC_HOST) $(HFLAGS) $(HDEPS) src/util.c src/log.c src/json.c src/ui_text.c src/fs.c src/exhistory.c $(ARC) src/after.c tests/test_after.c $(DEPS_O) -lpthread -o $(BUILD)/test_after
	./$(BUILD)/test_after $(abspath ../vendor/linux-x64/7zz) > $(BUILD)/test_after.out || (grep -E "FAIL|checks" $(BUILD)/test_after.out; false)
	grep test_after: $(BUILD)/test_after.out
	$(CC_HOST) $(HFLAGS) src/util.c src/log.c src/json.c src/ui_text.c src/fs.c src/library.c tests/test_library.c -lpthread -o $(BUILD)/test_library
	./$(BUILD)/test_library > $(BUILD)/test_library.out || (grep -E "FAIL|checks" $(BUILD)/test_library.out; false)
	grep test_library: $(BUILD)/test_library.out
	python3 tools/embed_web.py assets/certs/sony-root.pem $(GEN)/sony_pem.h SONY_PEM
	python3 tools/embed_web.py assets/certs/mozilla-roots.pem $(GEN)/certs_pem.h CERTS_PEM
	$(CC_HOST) $(HFLAGS) -DRELAY_TLS -DUPDATE_GIVE_UP_MS=6000 $(CORE) src/stream.c src/library.c src/updates.c tests/test_updates.c -lssl -lcrypto -lpthread -o $(BUILD)/test_updates
	python3 tests/sony.py $(BUILD)/test_updates > $(BUILD)/test_updates.out || (grep -E "FAIL|checks" $(BUILD)/test_updates.out; false)
	grep test_updates: $(BUILD)/test_updates.out
	python3 tools/check_i18n.py

clean:
	rm -rf build
