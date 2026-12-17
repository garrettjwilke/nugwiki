# NugWiki

Offline Wikipedia viewer for **Nugget Linux (`nugdesk`)**. Pack a Wikimedia
`pages-articles` dump once on a host machine, copy the corpus to BlueSCSI FAT
(`/root/nugwiki`), and browse by title with link following — without EPUB conversion.

See [FORMAT.md](FORMAT.md) for the on-disk layout.

## 1. Pack a corpus

```sh
# Tiny fixture (tests)
python3 pack.py tests/fixture.xml /tmp/nugwiki_fixture --stats

# Simple English (dump at repo root)
python3 pack.py ../simplewiki-latest-pages-articles.xml.bz2 /tmp/nugwiki_simple --stats

# Force many shards (FAT32 / scale check)
python3 pack.py ../simplewiki-latest-pages-articles.xml.bz2 /tmp/nugwiki_simple \
  --shard-mb 512 --stats

# Full English (same format; expect multi-GB bodies, many shards)
# python3 pack.py enwiki-latest-pages-articles.xml.bz2 /tmp/nugwiki_en \
#   --shard-mb 3500 --stats
```

Copy the output directory to the Mac’s Home volume as `/root/nugwiki/`
(e.g. copy `/tmp/nugwiki_simple/*` onto the BlueSCSI FAT Home disk).

Title lookup uses external binary search on `titles.idx` (~20 seeks for
Simple English’s ~380k entries). A separate prefix index is unnecessary at
this scale; add one later only if typeahead on multi-million-title English
feels slow.

## 2. Build the app + images

```sh
make            # Radius binary + rebuild HD00_nugget_linux_radius.hda
make hda        # same: NugWiki in Applications/ and /usr/bin/nugwiki
make 68000      # stock 68000 binary only
make test       # host ASan tests + fixture pack + shard test
```

### Pack onto HD10 Home (FAT → `/root/nugwiki`)

```sh
# Full Simple English → grow HD10 if needed → /nugwiki on the image
make pack-hda

# Or packer flag (same default image):
python3 pack.py ../simplewiki-latest-pages-articles.xml.bz2 /tmp/nugwiki_simple \
  --stats --to-hda

# Rapid UI smoke test (tiny fixture on HD10)
make pack-fixture-hda
```

`HD10` defaults to `../HD10_home_directory.hda`. Override with `make pack-hda HD10=/path/to.img`.
A previous image is saved as `HD10_home_directory.hda.bak` when the installer grows the disk.

## 3. Controls

| Input | Action |
|---|---|
| Type (Search view) | Title prefix search |
| Up / Down / Return | Select / open result |
| Double-click result | Open article |
| Click underlined link | Follow link |
| Space / `j` | Next page |
| Backspace / `k` | Previous page |
| `b` / Cmd-B | Back |
| `s` / Cmd-S | Search |
| `d` / Cmd-D | Dark mode |
| `1`–`4` | Font size |
| File > Open Wiki… | Cycle known corpus paths |
