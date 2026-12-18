# NugWiki

Offline Wikipedia viewer for **Nugget Linux (`nugdesk`)**. Pack a Wikimedia
`pages-articles` dump once on a host machine, put the corpus on a dedicated
BlueSCSI FAT image (`HD20_nugwiki.hda`), and browse by title with link
following — without EPUB conversion.

See [FORMAT.md](FORMAT.md) for the on-disk layout.

## Disk layout (BlueSCSI SD card)

| Image | SCSI | Mount | Role |
|-------|------|-------|------|
| `HD00_nugget_linux_radius.hda` | 0 | `/` (romfs) | Boot + NugWiki app; `/etc/rc` mounts the others |
| `HD10_home_directory.hda` | 1 | `/root` | Small writable Home (~100 MiB) for prefs/bookmarks |
| `HD20_nugwiki.hda` | 2 | `/root/nugwiki` (RO) | Corpus only (`wiki.meta`, shards, …) |

Prefs/bookmarks stay under `/root/.config/nugwiki/` on Home. The corpus image
is read-only at runtime so Home stays small for routine SD updates.

## 1. Prepare corpus → `data/`

All packing and HD20 installs read from **`nugwiki/data/`** (gitignored).
`scripts/setup-data.sh` accepts either a raw dump or an already-packed corpus:

```sh
# Pack the default dump (../simplewiki-latest-pages-articles.xml.bz2) → data/
./scripts/setup-data.sh

# Or pack an explicit dump
./scripts/setup-data.sh ../simplewiki-latest-pages-articles.xml.bz2

# Or copy an already-converted corpus directory into data/
./scripts/setup-data.sh /tmp/nugwiki_simple

# Same via make
make pack-data
make pack-data SRC=../simplewiki-latest-pages-articles.xml.bz2
```

Default shard size is 2 MiB (FAT/BlueSCSI seek speed). macfat also builds a
fast-seek cluster map for large files.

Tiny fixture (host tests only — not written to `data/`):

```sh
python3 pack.py tests/fixture.xml /tmp/nugwiki_fixture --stats
```

## 2. Build the app + images

```sh
make            # Radius binary + rebuild HD00_nugget_linux_radius.hda
make hda        # same: NugWiki in Applications/ and /usr/bin/nugwiki
                # (+ silent /etc/rc mount of scsi2 at /root/nugwiki)
make 68000      # stock 68000 binary only
make test       # host ASan tests + fixture pack + shard test
```

### Pack onto HD20 corpus image

```sh
# Ensures data/ exists (packs default dump if needed) → HD20_nugwiki.hda
make pack-hda

# Rapid UI smoke test (tiny fixture on HD20; does not touch data/)
make pack-fixture-hda
```

`HD20` defaults to `../HD20_nugwiki.hda`. Override with `make pack-hda HD20=/path/to.img`.
The image is replaced in place (no `.bak`; re-run `make pack-hda` to rebuild).

### Shrink Home after migrating off HD10

If an older Home still carries a multi-hundred-MiB `nugwiki/` tree:

```sh
make shrink-home   # strip nugwiki/Wiki, recreate HD10 at 100 MiB (*.bak kept)
```

## 3. Controls

Main window (stays open): **Search** and **Bookmarks** tabs. Articles open in a separate window; closing the article returns to main.

| Input | Action |
|---|---|
| Type in Search | Edit query only (no search yet) |
| Return | Search; Return again opens selected |
| Up / Down | Move selection |
| Double-click | Open article (with “Loading article…” popup) |
| Bookmarks tab + Delete | Remove selected bookmark |
| Cmd-D | Bookmark current article |
| NugWiki > Settings… | Scroll lines + start tab (Search/Bookmarks) |
| Click scrollbar arrows | Scroll by settings amount |
| Space / `j` | Page down |
| Click underlined link | Follow link |
| `b` / Cmd-B | Back (or close article) |
| Close article window | Return to main (app keeps running) |

Prefs/bookmarks live under `/root/.config/nugwiki/`.

Title lookup uses external binary search on `titles.idx` (~20 seeks for
Simple English’s ~380k entries). A separate prefix index is unnecessary at
this scale; add one later only if typeahead on multi-million-title English
feels slow.
