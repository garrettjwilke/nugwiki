# NugWiki pack format (v1)

Little-endian throughout. Corpus directory at runtime is `/root/nugwiki/`
(BlueSCSI `HD30_nugwiki.hda` mounted RO on scsi3; files live at the image
root). Prefs stay on Home (`HD10` → `/root/.config/nugwiki/`).

| File / path | Role |
|-------------|------|
| `wiki.meta` | 64-byte header |
| `titles.dat` | concatenated title bytes (no NULs) |
| `titles.idx` | sorted fixed records, one per title (incl. redirects) |
| `a/DDD/NN` | article payloads (preferred); `DDD` = shard/100, `NN` = shard%100 |
| `articles.NNNN` | legacy flat shards (still readable by the app) |

Keep shards small (~2 MiB default) so FAT/BlueSCSI seeks stay fast. Nested
`a/DDD/NN` keeps ≤100 files per directory (FAT32-friendly; supports the full
`u16` shard range). Flat `articles.NNNN` is limited to 10 000 shards.

## `wiki.meta` (64 bytes)

| Offset | Type | Field |
|--------|------|-------|
| 0 | char[4] | magic `"NUGW"` |
| 4 | u16 | version `1` |
| 6 | u16 | flags (`0` = STORE / uncompressed articles) |
| 8 | u32 | `n_entries` — rows in `titles.idx` |
| 12 | u32 | `n_articles` — non-redirect bodies |
| 16 | u16 | `n_shards` |
| 18 | u16 | reserved `0` |
| 20 | u32 | `max_article` — max article payload bytes |
| 24 | u32 | `titles_dat_size` |
| 28 | u8[36] | reserved `0` |

## `titles.idx` record (20 bytes each)

Sorted by **title key**: ASCII lowercased; `_` treated as space; MediaWiki first-letter case.

| Offset | Type | Field |
|--------|------|-------|
| 0 | u32 | `title_off` into `titles.dat` |
| 4 | u16 | `title_len` |
| 6 | u16 | `flags` — bit0 = `REDIRECT` |
| 8 | u16 | `shard` — or `0xFFFF` if redirect |
| 10 | u16 | reserved `0` |
| 12 | u32 | `offset` — byte offset in the shard file, **or** target entry index if redirect |
| 16 | u32 | `length` — article bytes; `0` if redirect |

External binary search over this file; never load the whole index.

## Article payload

Printable ASCII. Packer emits:

- paragraphs separated by a single `\n`
- headings as a line starting with `\x01` (SOH) then the heading text
- internal links as `[[Title]]` or `[[Title|label]]`
- no images, templates, or HTML

Device loader expands links to visible label text and records clickable spans. Articles longer than `max_article` are truncated by the packer.
