NUGGET_DIR  ?= ../nugget-linux
SRC_VOL     := $(shell [ -d "$(NUGGET_DIR)/src/linux" ] && echo "$(abspath $(NUGGET_DIR))/src" || echo macplus-src)
PY          := $(if $(wildcard $(NUGGET_DIR)/.venv/bin/python3),$(abspath $(NUGGET_DIR))/.venv/bin/python3,python3)
HDA_OUT     := $(abspath $(NUGGET_DIR))/floppy/HD00_nugget_linux_radius.hda
APPS_DIR    := $(abspath $(NUGGET_DIR))/floppy/build/apps/Applications
HD10        ?= $(abspath $(CURDIR)/../HD10_home_directory.hda)
HD20        ?= $(abspath $(CURDIR)/../HD20_apps_68020.hda)
HD30        ?= $(abspath $(CURDIR)/../HD30_nugwiki.hda)
DUMP        ?= ../simplewiki-latest-pages-articles.xml.bz2
DATA        ?= $(abspath $(CURDIR)/data)
FIXTURE_OUT ?= /tmp/nugwiki_fixture

CORE_SRCS := src/wiki.c src/layout.c src/prefs.c src/bookmarks.c src/session.c
APP_SRCS  := src/nugwiki.c $(CORE_SRCS)
APP_HDRS  := src/wiki.h src/layout.h src/prefs.h src/bookmarks.h src/session.h \
             $(NUGGET_DIR)/userland/nugapp/nugapp.c $(NUGGET_DIR)/userland/nugapp/nugapp.h $(NUGGET_DIR)/userland/nugapp/nugproto.h

.PHONY: all radius app 68000 68020 both hda test pack-fixture pack-data pack-hda pack-fixture-hda shrink-home lookup clean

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

# Install NugWiki into /usr/bin/nugwiki (romfs) and rebuild HD00 + HD20_apps.hda.
# Also ensure /etc/rc mounts the NugWiki corpus image (HD30 / scsi3) at /root/nugwiki.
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
	    sed -i "s|mount -t macfat -o ro scsi2 /root/nugwiki|mount -t macfat -o ro scsi3 /root/nugwiki|g" "$$D/etc/rc"; \
	    if ! grep -q "scsi3 /root/nugwiki" "$$D/etc/rc" 2>/dev/null; then \
	      printf "%s\n" \
	        "mkdir -p /root/nugwiki" \
	        "mount -t macfat -o ro scsi3 /root/nugwiki 2>/dev/null" \
	        >> "$$D/etc/rc"; \
	    fi; \
	    sed -i "s|mount -t macfat auto /root|mount -t macfat scsi1 /root|g" "$$D/etc/rc"; \
	    sed -i "/NugWiki corpus mounted/d" "$$D/etc/rc"; \
	    sed -i "s|mount -t macfat -o ro scsi3 /root/nugwiki 2>/dev/null && echo.*|mount -t macfat -o ro scsi3 /root/nugwiki 2>/dev/null|" "$$D/etc/rc"; \
	    genromfs -f /floppy/build/romfs.bin -d "$$D" -V macplus; \
	    ls -l "$$D/usr/bin/nugwiki" /floppy/build/romfs.bin; \
	    grep -E "macfat|nugwiki" "$$D/etc/rc" || true'
	cd "$(abspath $(NUGGET_DIR))/floppy" && \
	  "$(PY)" -I mkfloppy.py --header bootblock-header.bin --boot boot.bin --stage2 build/stage2.bin \
	    --stream hd,DESKTOP,build/stream-hd.bin --root build/romfs.bin \
	    --size $$((3 * 1024 * 1024)) --volname "Nugget HD" \
	    --out nugget-68k-radius-hd.dsk && \
	  python3 -I mkhda.py nugget-68k-radius-hd.dsk build/scsidrvr.bin HD00_nugget_linux_radius.hda && \
	  ./mkapps-hda.sh build/apps "$(HD20)"
	ls -lh "$(HDA_OUT)" "$(HD20)"
	@echo "NugWiki installed into $(HDA_OUT) (/usr/bin/nugwiki) and $(HD20) (/apps/NugWiki)"

68000: NugWiki-68000

NugWiki-68000: $(APP_SRCS) $(APP_HDRS)
	docker run --rm -v macplus-xtools:/home/build/x-tools -v macplus-work:/home/build/work \
	  -v "$(abspath $(NUGGET_DIR))/userland":/userland:ro \
	  -v "$(SRC_VOL)":/src:ro \
	  -v "$(abspath $(NUGGET_DIR))/desktop":/desktop:ro \
	  -v "$(CURDIR)":/app -w /app \
	  -e STACK=8192 -e CFLAGS="-I/tmp/inc -I/app/src" -e KEEP_SYMS=1 \
	  macplus-build bash -c '\
	    set -e; \
	    mkdir -p /tmp/inc && /userland/nugdesk-fonts.sh /tmp/inc; \
	    /userland/nugapp/build-app.sh /app/NugWiki-68000 $(addprefix /app/,$(APP_SRCS))'
	ls -l NugWiki-68000

68020: NugWiki
	cp -f NugWiki NugWiki-68020

both: 68000 68020

pack-fixture:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats
	@echo "Fixture corpus at $(FIXTURE_OUT)"

# Ensure data/ has a packed corpus. Optional arg: DUMP file or existing corpus dir.
#   make pack-data
#   make pack-data SRC=../simplewiki-latest-pages-articles.xml.bz2
#   make pack-data SRC=/tmp/nugwiki_simple
pack-data:
	./scripts/setup-data.sh $(if $(SRC),"$(SRC)",)

# Install data/ onto dedicated HD30_nugwiki.hda (RO at /root/nugwiki on device).
pack-hda: pack-data
	./scripts/install-to-hda.sh "$(DATA)" "$(HD30)"
	@echo "Corpus on $(HD30) (BlueSCSI HD30 / scsi3 → /root/nugwiki)"

# Tiny fixture onto HD30 for rapid UI smoke tests
pack-fixture-hda:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats --to-hda "$(HD30)"

# Strip corpus from HD10 Home and recreate as 100 MiB (prefs stay; previous → *.bak)
shrink-home:
	./scripts/shrink-home-hda.sh "$(HD10)"

# Multi-shard stress: slice of Simple English with tiny shards (needs DUMP)
pack-shard-test:
	rm -rf /tmp/nugwiki_shards
	python3 pack.py "$(DUMP)" /tmp/nugwiki_shards --max-articles 800 --shard-mb 1 --stats
	@test $$(find /tmp/nugwiki_shards/a -type f 2>/dev/null | wc -l | tr -d ' ') -ge 2
	cc -Wall -Wextra -g -Isrc $(CORE_SRCS) tools/wiki_lookup.c -o /tmp/nugwiki_lookup
	/tmp/nugwiki_lookup /tmp/nugwiki_shards April >/dev/null || \
	  /tmp/nugwiki_lookup /tmp/nugwiki_shards "April" >/dev/null || true
	@echo "shard test ok ($$(find /tmp/nugwiki_shards/a -type f | wc -l | tr -d ' ') shards)"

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
