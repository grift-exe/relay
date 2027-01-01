# Relay PS5: PS5 payload build (ps5-payload-sdk)

include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk

DEPS_CC := $(CC)
DEPS_CXX := $(CXX)
DEPS_AR := $(AR)
DEPS_FLAGS := $(CFLAGS)
DEPS_BUILD := build/ps5/deps
all:
include tools/mk/deps.mk
include tools/mk/torrent.mk

VERSION   := $(shell sed -E -n 's/.*define RELAY_PS5_VERSION[[:space:]]+"([^"]+)".*/\1/p' src/version.h | tr -d '\r')
# When the source last changed, in minutes: a later build has a higher number, which is how the app knows an older copy.
BUILD_NUM := $(shell find src web assets third_party -type f -printf '%T@\n' | sort -n | tail -1 | awk '{print int($$1 / 60)}')
ELF       := dist/Relay-PS5-v$(VERSION).elf
BUILD     := build/ps5
GEN       := $(BUILD)/gen

CFLAGS    := -std=c11 -Wall -Wextra -Wframe-larger-than=8192 -O2 -Isrc -I$(GEN)
CFLAGS    += -DRELAY_PS5_VERSION='"$(VERSION)"' -DRELAY_PS5_BUILD=$(BUILD_NUM)
CFLAGS    += $(DEPS_INC) -DHAVE_CONFIG_H -D__LIBARCHIVE_BUILD
LDLIBS    += -lSceHttp -lSceSsl -lSceNet -lSceSystemService -lSceAppInstUtil
LDFLAGS   += -Wl,-T,$(CURDIR)/tools/relay-ps5.ld

SRCS := src/util.c src/log.c src/json.c src/ui_text.c src/platform_ps5.c src/http.c src/names.c src/tls.c src/parts.c src/updates.c src/fs.c src/history.c src/saved.c src/exhistory.c src/settings.c src/resolve.c src/md5.c src/torbox.c src/grab.c src/realdebrid.c src/alldebrid.c src/tor_rules.c src/dl.c src/arc.c src/arc_rar.c src/arc_7z.c src/arc_zip.c src/extract.c src/after.c src/pkg.c src/library.c src/stream.c src/precheck.c src/easysetup.c src/catch.c src/catalog.c src/homebrew.c src/rest.c src/web.c src/launcher.c src/main.c

OBJS := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS)) $(BUILD)/torrent.o
HEADERS := $(wildcard src/*.h)

all: $(ELF)

$(ELF): $(GEN)/version.stamp $(OBJS) $(DEPS_O) $(TORRENT_A) tools/relay-ps5.ld
	@mkdir -p dist
	$(CXX) $(LDFLAGS) $(TORRENT_LD) -o $@ $(OBJS) $(DEPS_O) -Wl,--start-group $(TORRENT_A) -Wl,--end-group $(LDLIBS)
	@cp $@ dist/Relay-PS5.elf
	@echo '$(BUILD_NUM)' > dist/Relay-PS5.build
	@echo "[+] Built $@ (and dist/Relay-PS5.elf)"

$(BUILD)/%.o: src/%.c $(HEADERS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(BUILD)/torrent.o: src/torrent.cpp $(HEADERS) $(GEN)/certs_pem.h | $(TORRENT_A)
	@mkdir -p $(dir $@)
	$(CXX) $(TORRENT_CXX) -Wall -Wextra -Werror -Wframe-larger-than=8192 -O2 -Isrc -I$(GEN) -c -o $@ $<

# Embedded at build time: the page, the tile's icon and the root certificates
$(GEN)/web_index.h: web/index.html tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ HTML_INDEX
$(GEN)/web_start.h: web/start.html tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ HTML_START
# The page's font and pictures: web/art/mark.png gives art_mark_png.h with ART_mark and ART_MARK_LEN
ART_H := $(patsubst web/art/%,$(GEN)/art_%.h,$(subst .,_,$(wildcard web/art/*)))
$(GEN)/art_%_jpg.h: web/art/%.jpg tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ ART_$*
$(GEN)/art_%_png.h: web/art/%.png tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ ART_$*
$(GEN)/art_%_ttf.h: web/art/%.ttf tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ ART_$*
$(GEN)/art_%_json.h: web/art/%.json tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ ART_$*
$(BUILD)/web.o: $(GEN)/web_index.h $(GEN)/web_start.h $(ART_H)

$(GEN)/launcher_icon.h: assets/launcher/icon0.png tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ LAUNCHER_ICON
$(BUILD)/launcher.o: $(GEN)/launcher_icon.h

$(GEN)/certs_pem.h: assets/certs/mozilla-roots.pem tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ CERTS_PEM
$(GEN)/sony_pem.h: assets/certs/sony-root.pem tools/embed_web.py
	@mkdir -p $(GEN)
	python3 tools/embed_web.py $< $@ SONY_PEM
$(BUILD)/tls.o: $(GEN)/certs_pem.h $(GEN)/sony_pem.h $(OSSL_B)/libssl.a
$(BUILD)/homebrew.o: $(OSSL_B)/libssl.a
$(BUILD)/homebrew.o $(BUILD)/tls.o: CFLAGS += -isystem $(OSSL_B)/include -isystem $(OSSL)/include

# The label and number are compiled in: a stamp rebuilds every file that includes version.h when they change.
$(GEN)/version.stamp: FORCE
	@mkdir -p $(GEN)
	@echo '$(VERSION) $(BUILD_NUM)' | cmp -s - $@ || echo '$(VERSION) $(BUILD_NUM)' > $@
FORCE:
$(BUILD)/main.o $(BUILD)/web.o: $(GEN)/version.stamp

clean:
	rm -rf $(BUILD)

.PHONY: clean FORCE
