# NugWiki

Offline Wikipedia viewer for **Nugget Linux (`nugdesk`)**. Pack a Wikimedia
`pages-articles` dump once on a host machine, put the corpus on a dedicated
BlueSCSI FAT image (`HD30_nugwiki.hda`), and browse by title with link
following — without EPUB conversion.

See [FORMAT.md](FORMAT.md) for the on-disk layout.

## Disk layout (BlueSCSI SD card)

| Image | SCSI | Mount | Role |
|-------|------|-------|------|
| `HD00_nugget_linux_radius.hda` | 0 | `/` (romfs) | Boot + NugWiki app; `/etc/rc` mounts the others |
| `HD10_home_directory.hda` | 1 | `/root` | Small writable Home (~100 MiB) for prefs/bookmarks |
| `HD20_apps.hda` | 2 | `/apps` (rw) | Applications, games, and built-in app stubs |
| `HD30_nugwiki.hda` | 3 | `/root/nugwiki` (RO) | Corpus only (`wiki.meta`, shards, …) |

Prefs/bookmarks stay under `/root/.config/nugwiki/` on Home. The corpus image
is read-only at runtime so Home stays small for routine SD updates.

## 1. Prepare corpus → `data/`

All packing and corpus installs write to **`nugwiki/data/`** (gitignored).
Keep raw dumps under **`nugwiki/dumps/`** (also gitignored) — never leave a
dump inside `data/`; packing replaces that tree.

`scripts/setup-data.sh` accepts either a raw dump or an already-packed corpus:

```sh
# Pack the default dump (../simplewiki-latest-pages-articles.xml.bz2) → data/
./scripts/setup-data.sh

# Or pack an explicit dump (Simple English)
./scripts/setup-data.sh ../simplewiki-latest-pages-articles.xml.bz2

# Full English Wikipedia (multi-hour; multi‑GB corpus)
./scripts/setup-data.sh dumps/enwiki-20261001-pages-articles-multistream.xml.bz2

# Or copy an already-converted corpus directory into data/
./scripts/setup-data.sh /tmp/nugwiki_simple

# Same via make
make pack-data
make pack-data SRC=dumps/enwiki-20261001-pages-articles-multistream.xml.bz2
```

Default shard size is 2 MiB (FAT/BlueSCSI seek speed), stored as nested
`a/DDD/NN` (100 files per directory). macfat also builds a fast-seek cluster
map for large files.

### Dump download links

| Corpus | Index | File |
|--------|-------|------|
| Simple English | [simplewiki/latest](https://dumps.wikimedia.org/simplewiki/latest/) | [simplewiki-latest-pages-articles.xml.bz2](https://dumps.wikimedia.org/simplewiki/latest/simplewiki-latest-pages-articles.xml.bz2) |
| English Wikipedia | [enwiki/latest](https://dumps.wikimedia.org/enwiki/latest/) | [enwiki-latest-pages-articles.xml.bz2](https://dumps.wikimedia.org/enwiki/latest/enwiki-latest-pages-articles.xml.bz2) (~24–26 GB) |
| English (multistream) | same | [enwiki-latest-pages-articles-multistream.xml.bz2](https://dumps.wikimedia.org/enwiki/latest/enwiki-latest-pages-articles-multistream.xml.bz2) (same content; also fine for `pack.py`) |

Tiny fixture (host tests only — not written to `data/`):

```sh
python3 pack.py tests/fixture.xml /tmp/nugwiki_fixture --stats
```

## 2. Build the app + images

```sh
make            # Radius binary + rebuild HD00_nugget_linux_radius.hda
make hda        # same: NugWiki in Applications/ and /usr/bin/nugwiki
                # (+ silent /etc/rc mount of scsi3 at /root/nugwiki)
make 68000      # stock 68000 binary only
make test       # host ASan tests + fixture pack + shard test
```

### Pack onto HD30 corpus image

```sh
# Ensures data/ exists (packs default dump if needed) → HD30_nugwiki.hda
make pack-hda

# Rapid UI smoke test (tiny fixture on HD30; does not touch data/)
make pack-fixture-hda
```

`HD30` defaults to `../HD30_nugwiki.hda`. Override with `make pack-hda HD30=/path/to.img`.
The image is **recreated and autosized** to fit the corpus (FAT slack + headroom
for many small shard files). No manual size flag. Re-run `make pack-hda` to
rebuild. Host needs free disk space ≈ image size while `dd` runs.

### Shrink Home after migrating off HD10

If an older Home still carries a multi-hundred-MiB `nugwiki/` tree:

```sh
make shrink-home   # strip nugwiki/Wiki, recreate HD10 at 100 MiB (*.bak kept)
```

## 3. Controls

One window with a tab strip (up to 8). A tab is either **Search/Bookmarks** or
an article. Closing the last tab opens a fresh Search tab; closing the window
quits (and can save the session).

| Input | Action |
|---|---|
| Type in Search | Edit query only (no search yet) |
| Return | Search; Return again opens selected (that tab becomes the article) |
| Up / Down | Move selection |
| Double-click | Open article (with “Loading article…” popup) |
| Bookmarks + Delete/Backspace, or Edit > Delete Bookmark | Confirm, then remove selected bookmark |
| Cmd-D | Bookmark current article |
| Go > Random Article | Open random article in current page (or new tab per Settings) |
| Go > Wiki Game… | Start a links-only round (manual/random start and end); no tabs, back, or search; TOC jumps don’t count as clicks; shows timer, clicks, and path; Go > End Wiki Game exits |
| NugWiki > Settings… | Sidebar groups: General (start tab, link click, random article behavior), Reading, Appearance, Session |
| Click tab | Switch tab |
| Click tab **x** | Close that tab (last tab → new Search) |
| Tab strip **+** / Go → New Tab / Cmd-T | New Search/Bookmarks tab |
| Drag tab | Reorder |
| Click scrollbar arrows | Scroll by settings amount (text redraws after a short pause) |
| Drag scrollbar thumb | Jump to a position (text redraws after release/short pause) |
| Space / `j` | Page down |
| Click underlined link | Follow link (replaces focused tab) |
| Cmd or Option+click link | Open link in a new tab |
| `b` / Cmd-B | Back (or close tab) |

Prefs/bookmarks/session live under `/root/.config/nugwiki/`. Optional
**Save tabs on quit** restores the same tabs on next launch.

Title lookup uses external binary search on `titles.idx` (~20 seeks for
Simple English’s ~380k entries). A separate prefix index is unnecessary at
this scale; add one later only if typeahead on multi-million-title English
feels slow.
