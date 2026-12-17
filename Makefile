NUGGET_DIR  ?= ../nugget-linux
SRC_VOL     := $(shell [ -d "$(NUGGET_DIR)/src/linux" ] && echo "$(abspath $(NUGGET_DIR))/src" || echo macplus-src)
PY          := $(if $(wildcard $(NUGGET_DIR)/.venv/bin/python3),$(abspath $(NUGGET_DIR))/.venv/bin/python3,python3)
HDA_OUT     := $(abspath $(NUGGET_DIR))/floppy/HD00_nugget_linux_radius.hda
APPS_DIR    := $(abspath $(NUGGET_DIR))/floppy/build/apps/Applications
HD10        ?= $(abspath $(CURDIR)/../HD10_home_directory.hda)
DUMP        ?= ../simplewiki-latest-pages-articles.xml.bz2
CORPUS      ?= /tmp/nugwiki_simple
FIXTURE_OUT ?= /tmp/nugwiki_fixture

CORE_SRCS := src/wiki.c src/layout.c src/prefs.c src/bookmarks.c
APP_SRCS  := src/nugwiki.c $(CORE_SRCS)
APP_HDRS  := src/wiki.h src/layout.h src/prefs.h src/bookmarks.h

.PHONY: all radius app 68000 hda test pack-fixture pack-simple pack-hda pack-fixture-hda lookup clean

# Default: Radius binary + rebuild HD00 with NugWiki in romfs + Applications
all: hda

radius: NugWiki
app: NugWiki

NugWiki: $(APP_SRCS) $(APP_HDRS)
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/userland":/userland:ro \
	  -v "$(SRC_VOL)":/src:ro \
	  -v "$(abspath $(NUGGET_DIR))/desktop":/desktop:ro \
	  -v "$(CURDIR)":/app -w /app \
	  -e STACK=8192 -e RADIUS=1 -e CFLAGS="-I/tmp/inc -I/app/src" -e KEEP_SYMS=1 \
	  macplus-build bash -c '\
	    set -e; \
	    mkdir -p /tmp/inc && /userland/nugdesk-fonts.sh /tmp/inc; \
	    /userland/nugapp/build-app.sh /app/NugWiki $(addprefix /app/,$(APP_SRCS))'
	ls -l NugWiki

# Install NugWiki into /usr/bin/nugwiki (romfs) and Applications/NugWiki (HFS) on HD00
hda: NugWiki
	mkdir -p "$(APPS_DIR)"
	cp NugWiki "$(APPS_DIR)/NugWiki"
	docker run --rm -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/floppy":/floppy \
	  -v "$(CURDIR)":/app:ro \
	  macplus-build bash -c '\
	    set -e; \
	    D=/home/build/work/rootfs-desktop-radius; \
	    mkdir -p "$$D/usr/bin"; \
	    cp /app/NugWiki "$$D/usr/bin/nugwiki"; \
	    chmod 0755 "$$D/usr/bin/nugwiki"; \
	    genromfs -f /floppy/build/romfs.bin -d "$$D" -V macplus; \
	    ls -l "$$D/usr/bin/nugwiki" /floppy/build/romfs.bin'
	cd "$(abspath $(NUGGET_DIR))/floppy" && \
	  WP=""; [ -d build/wallpapers ] && WP="--wallpapers build/wallpapers"; \
	  "$(PY)" -I mkfloppy.py --header bootblock-header.bin --boot boot.bin --stage2 build/stage2.bin \
	    --stream hd,DESKTOP,build/stream-hd.bin --root build/romfs.bin \
	    --size $$((5 * 1024 * 1024)) --volname "Nugget HD" --apps build/apps $$WP \
	    --out nugget-68k-radius-hd.dsk && \
	  python3 -I mkhda.py nugget-68k-radius-hd.dsk build/scsidrvr.bin HD00_nugget_linux_radius.hda
	ls -lh "$(HDA_OUT)"
	@echo "NugWiki installed into $(HDA_OUT) (Applications + /usr/bin/nugwiki)"

68000: $(APP_SRCS) $(APP_HDRS)
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/userland":/userland:ro \
	  -v "$(SRC_VOL)":/src:ro \
	  -v "$(abspath $(NUGGET_DIR))/desktop":/desktop:ro \
	  -v "$(CURDIR)":/app -w /app \
	  -e STACK=8192 -e CFLAGS="-I/tmp/inc -I/app/src" -e KEEP_SYMS=1 \
	  macplus-build bash -c '\
	    set -e; \
	    mkdir -p /tmp/inc && /userland/nugdesk-fonts.sh /tmp/inc; \
	    /userland/nugapp/build-app.sh /app/NugWiki $(addprefix /app/,$(APP_SRCS))'
	ls -l NugWiki

pack-fixture:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats
	@echo "Fixture corpus at $(FIXTURE_OUT)"

pack-simple:
	rm -rf "$(CORPUS)"
	python3 pack.py "$(DUMP)" "$(CORPUS)" --stats
	@echo "Simple English corpus at $(CORPUS)"

# Pack Simple English and install onto HD10 FAT Home (/root/nugwiki). Grows HD10 if needed.
pack-hda:
	rm -rf "$(CORPUS)"
	python3 pack.py "$(DUMP)" "$(CORPUS)" --stats --to-hda "$(HD10)"
	@echo "Corpus on $(HD10) at /nugwiki (= /root/nugwiki)"

# Tiny fixture onto HD10 for rapid UI smoke tests
pack-fixture-hda:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats --to-hda "$(HD10)"

# Multi-shard stress: slice of Simple English with tiny shards (needs DUMP)
pack-shard-test:
	rm -rf /tmp/nugwiki_shards
	python3 pack.py "$(DUMP)" /tmp/nugwiki_shards --max-articles 800 --shard-mb 1 --stats
	@test $$(ls /tmp/nugwiki_shards/articles.* 2>/dev/null | wc -l | tr -d ' ') -ge 2
	cc -Wall -Wextra -g -Isrc $(CORE_SRCS) tools/wiki_lookup.c -o /tmp/nugwiki_lookup
	/tmp/nugwiki_lookup /tmp/nugwiki_shards April >/dev/null || \
	  /tmp/nugwiki_lookup /tmp/nugwiki_shards "April" >/dev/null || true
	@echo "shard test ok ($$(ls /tmp/nugwiki_shards/articles.* | wc -l | tr -d ' ') shards)"

test: pack-fixture
	cc -Wall -Wextra -g -fsanitize=address,undefined -Isrc \
	  $(CORE_SRCS) tests/test_core.c -o /tmp/nugwiki_test_core
	/tmp/nugwiki_test_core "$(FIXTURE_OUT)"
	cc -Wall -Wextra -g -Isrc $(CORE_SRCS) tools/wiki_lookup.c -o /tmp/nugwiki_lookup
	/tmp/nugwiki_lookup "$(FIXTURE_OUT)" Alpha | head -20
	/tmp/nugwiki_lookup "$(FIXTURE_OUT)" Gamma | head -5
	$(MAKE) pack-shard-test
	rm -f /tmp/nugwiki_test_core
	@echo "all tests ok"

lookup: pack-fixture
	cc -Wall -Wextra -g -Isrc $(CORE_SRCS) tools/wiki_lookup.c -o /tmp/nugwiki_lookup
	@echo "Usage: /tmp/nugwiki_lookup $(FIXTURE_OUT) Title"

clean:
	rm -f NugWiki NugWiki.gdb
