MAC68K_DIR  ?= $(abspath ../../..)
DOCKER_IMG  ?= macplus-build
HD10        ?= $(abspath $(MAC68K_DIR)/../HD10_home_directory.hda)
HD30        ?= $(abspath $(MAC68K_DIR)/../HD30_nugwiki.hda)
DUMP        ?= $(abspath $(MAC68K_DIR)/../simplewiki-latest-pages-articles.xml.bz2)
DATA        ?= $(abspath $(CURDIR)/data)
FIXTURE_OUT ?= /tmp/nugwiki_fixture

APP_NAME    := NugWiki
APP_CAT     := Applications
CORE_SRCS   := src/wiki.c src/layout.c src/prefs.c src/bookmarks.c src/session.c
APP_SRCS    := src/nugwiki.c $(CORE_SRCS)
APP_HDRS    := src/wiki.h src/layout.h src/prefs.h src/bookmarks.h src/session.h \
               $(MAC68K_DIR)/src/sdk/include/nugapp.h $(MAC68K_DIR)/src/sdk/include/nugproto.h

OUT_68000   := $(MAC68K_DIR)/build/apps/68000/$(APP_CAT)/$(APP_NAME)
OUT_68020   := $(MAC68K_DIR)/build/apps/68020/$(APP_CAT)/$(APP_NAME)

DOCKER_RUN  := docker run --rm \
  -v macplus-xtools:/home/build/x-tools \
  -v macplus-work:/home/build/work \
  -v "$(abspath $(MAC68K_DIR))":/repo \
  -e REPO=/repo \
  $(DOCKER_IMG)

.PHONY: all 68000 68020 both radius app test pack-fixture pack-data pack-hda pack-fixture-hda shrink-home lookup clean

all: both
radius: 68020
app: 68020

68000: $(OUT_68000)
$(OUT_68000): $(APP_SRCS) $(APP_HDRS)
	$(DOCKER_RUN) env ARCH=68000 STACK=8192 CFLAGS="-I/repo/src/apps/nugwiki/src" \
	  /repo/scripts/build-app.sh /repo/build/apps/68000/$(APP_CAT)/$(APP_NAME) \
	  $(addprefix /repo/src/apps/nugwiki/,$(APP_SRCS))

68020: $(OUT_68020)
$(OUT_68020): $(APP_SRCS) $(APP_HDRS)
	$(DOCKER_RUN) env ARCH=68020 STACK=8192 CFLAGS="-I/repo/src/apps/nugwiki/src" \
	  /repo/scripts/build-app.sh /repo/build/apps/68020/$(APP_CAT)/$(APP_NAME) \
	  $(addprefix /repo/src/apps/nugwiki/,$(APP_SRCS))

both: 68000 68020

pack-fixture:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats
	@echo "Fixture corpus at $(FIXTURE_OUT)"

pack-data:
	./scripts/setup-data.sh $(if $(SRC),"$(SRC)",)

pack-hda: pack-data
	./scripts/install-to-hda.sh "$(DATA)" "$(HD30)"
	@echo "Corpus on $(HD30) (BlueSCSI HD30 / scsi3 -> /root/nugwiki)"

pack-fixture-hda:
	rm -rf "$(FIXTURE_OUT)"
	python3 pack.py tests/fixture.xml "$(FIXTURE_OUT)" --stats --to-hda "$(HD30)"

shrink-home:
	./scripts/shrink-home-hda.sh "$(HD10)"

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
	rm -f $(OUT_68000) $(OUT_68020) NugWiki NugWiki-68000 NugWiki-68020 NugWiki.gdb
