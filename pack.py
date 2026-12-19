#!/usr/bin/env python3
"""
Pack a Wikimedia pages-articles XML dump (.xml or .xml.bz2) into a NugWiki corpus.

Usage:
  python3 pack.py simplewiki-latest-pages-articles.xml.bz2 /tmp/nugwiki_simple --stats
  python3 pack.py dump.xml.bz2 outdir --max-articles 500 --shard-mb 64 --to-hda
"""
from __future__ import annotations

import argparse
import bz2
import html
import io
import os
import re
import shutil
import struct
import sys
import unicodedata
from dataclasses import dataclass
from typing import BinaryIO, Iterator, List, Optional, Tuple

MAGIC = b"NUGW"
VERSION = 1
META_SIZE = 64
IDX_SIZE = 20
FLAG_REDIRECT = 0x0001
SHARD_NONE = 0xFFFF
DEFAULT_MAX_ARTICLE = 96 * 1024
# Small shards are critical on FAT/BlueSCSI: seeking into a multi-hundred-MB
# file walks the FAT cluster chain from the start (can be tens of seconds).
# Keep shards small so random article opens stay fast. Still well under the
# FAT32 4 GiB file-size limit.
DEFAULT_SHARD_MB = 2

RE_REDIRECT = re.compile(r"#\s*REDIRECT\s*:?\s*\[\[([^\]]+)\]\]", re.I | re.S)
RE_HEADING = re.compile(r"^(={2,6})\s*(.+?)\s*\1\s*$", re.M)
RE_BOLDITAL = re.compile(r"'{2,5}")
RE_EXTERNAL = re.compile(r"\[(?:https?://|mailto:)[^\]\s]+\s+([^\]]+)\]", re.I)
RE_EXTERNAL_BARE = re.compile(r"\[(?:https?://|mailto:)[^\]\s]+\]", re.I)
RE_HTTP = re.compile(r"https?://\S+")
RE_REF = re.compile(r"<ref\b[^>]*?(?<!/)>.*?</ref>", re.I | re.S)
RE_REF_SINGLE = re.compile(r"<ref\b[^>]*/\s*>", re.I)
RE_COMMENT = re.compile(r"<!--.*?-->", re.S)
RE_HTML = re.compile(r"</?[a-zA-Z][^>]*>")
RE_TABLE_ROW = re.compile(r"^\s*[|!].*$", re.M)
RE_CATEGORY = re.compile(r"\[\[Category:[^\]]*\]\]", re.I)
RE_FILE = re.compile(
    r"\[\[(?:File|Image|Media)\s*:[^\]]*\]\]", re.I | re.S
)
RE_GALLERY = re.compile(r"<gallery\b[^>]*>.*?</gallery>", re.I | re.S)
RE_MATH = re.compile(r"<math\b[^>]*>.*?</math>", re.I | re.S)
RE_NOWIKI = re.compile(r"<nowiki\b[^>]*>(.*?)</nowiki>", re.I | re.S)
RE_PRE = re.compile(r"<pre\b[^>]*>(.*?)</pre>", re.I | re.S)
RE_LINK = re.compile(r"\[\[([^\]]+)\]\]")
RE_WS = re.compile(r"[ \t]+")
RE_BLANK = re.compile(r"\n{3,}")


def stored_title(title: str) -> bytes:
    """Exact ASCII title bytes written to titles.dat (matches C reader)."""
    b = to_ascii(title.replace("_", " ").strip()).encode("ascii", "ignore")
    if len(b) > 180:
        b = b[:180]
    return b


def title_key(title: str) -> bytes:
    """ASCII-folded sort/lookup key matching wiki_title_cmp() in src/wiki.c."""
    return stored_title(title).replace(b"_", b" ").lower()


def wr_u16(v: int) -> bytes:
    return struct.pack("<H", v & 0xFFFF)


def wr_u32(v: int) -> bytes:
    return struct.pack("<I", v & 0xFFFFFFFF)


# --- ASCII transliteration -------------------------------------------------

_TRANSLIT = {
    0x2013: "-",
    0x2014: "-",
    0x2018: "'",
    0x2019: "'",
    0x201C: '"',
    0x201D: '"',
    0x2026: "...",
    0x00A0: " ",
    0x00B0: " deg",
    0x00D7: "x",
    0x2212: "-",
}


def to_ascii(s: str) -> str:
    out = []
    for ch in s:
        o = ord(ch)
        if 32 <= o < 127:
            out.append(ch)
        elif o in _TRANSLIT:
            out.append(_TRANSLIT[o])
        elif o == 1:
            out.append(ch)
        elif o == 9:
            out.append(" ")
        elif o == 10 or o == 13:
            out.append("\n")
        else:
            # Strip combining marks after NFKD
            de = unicodedata.normalize("NFKD", ch)
            for d in de:
                if 32 <= ord(d) < 127:
                    out.append(d)
    return "".join(out)


# --- Wikitext cleanup ------------------------------------------------------

def _strip_balanced(text: str, open_tok: str, close_tok: str) -> str:
    """Remove nested open_tok...close_tok regions (e.g. {{ }}).

    If an open_tok is unclosed before EOF, skip only that single open_tok rather
    than discarding the rest of the article.
    """
    out = []
    i = 0
    n = len(text)
    ol, cl = len(open_tok), len(close_tok)
    while i < n:
        if text.startswith(open_tok, i):
            depth = 1
            j = i + ol
            while j < n and depth:
                if text.startswith(open_tok, j):
                    depth += 1
                    j += ol
                elif text.startswith(close_tok, j):
                    depth -= 1
                    j += cl
                else:
                    j += 1
            if depth == 0:
                i = j
            else:
                # Unclosed delimiter: drop just the stray opener, preserve text.
                i += ol
        else:
            out.append(text[i])
            i += 1
    return "".join(out)


def _convert_links(text: str) -> str:
    def repl(m: re.Match) -> str:
        inner = m.group(1).strip()
        if not inner:
            return ""
        # Skip categories / files already mostly removed; drop interwiki-ish
        low = inner.casefold()
        if low.startswith("category:") or low.startswith("file:") or low.startswith(
            "image:"
        ):
            return ""
        if ":" in inner.split("|", 1)[0] and not inner.startswith(":"):
            # namespace / interwiki — keep label if present
            if "|" in inner:
                return "[[" + inner.split("|", 1)[1].strip() + "|" + inner.split("|", 1)[1].strip() + "]]"
            return ""
        if inner.startswith(":"):
            inner = inner[1:]
        if "|" in inner:
            target, label = inner.split("|", 1)
            target = target.strip().replace("_", " ")
            label = label.strip()
            # drop fragment-only display junk
            if "#" in target:
                target = target.split("#", 1)[0].strip()
            if not target:
                return label
            return f"[[{target}|{label}]]"
        target = inner.split("#", 1)[0].strip().replace("_", " ")
        if not target:
            return ""
        return f"[[{target}]]"

    return RE_LINK.sub(repl, text)


def wikitext_to_payload(wikitext: str, max_bytes: int) -> Tuple[Optional[str], str]:
    """
    Returns (redirect_target_or_None, article_payload_ascii).
    """
    text = html.unescape(wikitext)
    m = RE_REDIRECT.match(text.lstrip())
    if m:
        tgt = m.group(1).split("|", 1)[0].split("#", 1)[0].strip().lstrip(":").strip().replace("_", " ")
        return tgt, ""

    # Preserve nowiki/pre contents briefly
    holders: List[str] = []

    def hold(m: re.Match) -> str:
        holders.append(m.group(1))
        return f"\x00H{len(holders)-1}\x00"

    text = RE_NOWIKI.sub(hold, text)
    text = RE_PRE.sub(hold, text)
    text = RE_COMMENT.sub("", text)
    text = RE_REF_SINGLE.sub("", text)
    text = RE_REF.sub("", text)
    text = RE_GALLERY.sub("", text)
    text = RE_MATH.sub("", text)
    text = RE_FILE.sub("", text)
    text = RE_CATEGORY.sub("", text)
    text = _strip_balanced(text, "{{", "}}")
    text = _strip_balanced(text, "{|", "|}")
    text = RE_TABLE_ROW.sub("", text)
    text = RE_EXTERNAL.sub(r"\1", text)
    text = RE_EXTERNAL_BARE.sub("", text)
    text = RE_HTTP.sub("", text)
    text = RE_HTML.sub("", text)

    # Headings -> SOH lines
    def heading_repl(m: re.Match) -> str:
        body = m.group(2).strip()
        body = RE_BOLDITAL.sub("", body)
        return "\n\x01" + body + "\n"

    text = RE_HEADING.sub(heading_repl, text)
    text = RE_BOLDITAL.sub("", text)
    text = _convert_links(text)

    # Restore holders
    for i, h in enumerate(holders):
        text = text.replace(f"\x00H{i}\x00", h)

    # Normalize whitespace
    lines = []
    for line in text.splitlines():
        line = RE_WS.sub(" ", line).strip()
        # drop leftover wiki list markers lightly
        if line.startswith("*") or line.startswith("#") or line.startswith(":"):
            line = line.lstrip("*#: ").strip()
        if line.startswith(";"):
            line = line.lstrip("; ").strip()
        lines.append(line)
    text = "\n".join(lines)
    text = RE_BLANK.sub("\n\n", text).strip()
    # Single newlines between paragraphs for our format
    parts = [p.strip() for p in re.split(r"\n\s*\n", text) if p.strip()]
    text = "\n".join(parts)
    text = to_ascii(text)

    if len(text.encode("ascii", "ignore")) > max_bytes:
        raw = text.encode("ascii", "ignore")[: max_bytes - 32]
        # avoid cutting mid-link
        text = raw.decode("ascii", "ignore").rsplit("\n", 1)[0]
        text += "\n[Article truncated]"

    return None, text


# --- XML streaming ---------------------------------------------------------

def open_dump(path: str) -> BinaryIO:
    if path.endswith(".bz2"):
        return bz2.open(path, "rb")
    return open(path, "rb")


def iter_pages(fp: BinaryIO) -> Iterator[Tuple[str, int, str]]:
    """Yield (title, ns, wikitext) for each <page>."""
    # Read as text in chunks via TextIOWrapper
    tf = io.TextIOWrapper(fp, encoding="utf-8", errors="replace")
    buf = []
    in_page = False
    for line in tf:
        if "<page>" in line:
            in_page = True
            buf = [line]
            continue
        if in_page:
            buf.append(line)
            if "</page>" in line:
                block = "".join(buf)
                in_page = False
                title_m = re.search(r"<title>(.*?)</title>", block, re.S)
                ns_m = re.search(r"<ns>(-?\d+)</ns>", block)
                text_m = re.search(
                    r'<text[^>]*xml:space="preserve"[^>]*>(.*?)</text>',
                    block,
                    re.S,
                )
                if not text_m:
                    text_m = re.search(r"<text[^>]*>(.*?)</text>", block, re.S)
                if not title_m or not ns_m or not text_m:
                    continue
                # deleted / empty
                if 'deleted="deleted"' in block and not text_m.group(1):
                    continue
                title = html.unescape(title_m.group(1))
                ns = int(ns_m.group(1))
                wikitext = html.unescape(text_m.group(1))
                yield title, ns, wikitext


@dataclass
class Entry:
    title: str
    is_redirect: bool
    redirect_to: str
    shard: int
    offset: int
    length: int


def shard_relpath(i: int) -> str:
    """FAT32-friendly nested path: a/DDD/NN (100 files per directory)."""
    if i < 0 or i > 0xFFFF:
        raise ValueError(f"shard index out of u16 range: {i}")
    return os.path.join("a", f"{i // 100:03d}", f"{i % 100:02d}")


class ShardWriter:
    def __init__(self, outdir: str, max_shard_bytes: int):
        self.outdir = outdir
        self.max_shard_bytes = max_shard_bytes
        self.shard_i = 0
        self.pos = 0
        self.fp: Optional[BinaryIO] = None
        self._open_shard()

    def _path(self, i: int) -> str:
        return os.path.join(self.outdir, shard_relpath(i))

    def _open_shard(self) -> None:
        if self.fp:
            self.fp.close()
        if self.shard_i > 0xFFFF:
            raise SystemExit(f"too many shards (u16 max): {self.shard_i}")
        path = self._path(self.shard_i)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        self.fp = open(path, "wb")
        self.pos = 0

    def write(self, data: bytes) -> Tuple[int, int]:
        assert self.fp is not None
        if self.pos > 0 and self.pos + len(data) > self.max_shard_bytes:
            self.shard_i += 1
            self._open_shard()
        off = self.pos
        self.fp.write(data)
        self.pos += len(data)
        return self.shard_i, off

    def close(self) -> int:
        if self.fp:
            self.fp.close()
            self.fp = None
        return self.shard_i + 1  # shard count


def install_to_hda(outdir: str, hda_path: str) -> None:
    """Run scripts/install-to-hda.sh after a successful pack."""
    import subprocess

    script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "scripts", "install-to-hda.sh")
    if not os.path.isfile(script):
        raise SystemExit(f"install script missing: {script}")
    print(f"Installing {outdir} -> {hda_path} ...", file=sys.stderr)
    subprocess.check_call(["bash", script, outdir, hda_path])


def pack_dump(
    dump_path: str,
    outdir: str,
    max_article: int = DEFAULT_MAX_ARTICLE,
    shard_mb: int = DEFAULT_SHARD_MB,
    max_articles: Optional[int] = None,
    stats: bool = False,
    to_hda: Optional[str] = None,
) -> None:
    os.makedirs(outdir, exist_ok=True)
    # Drop stale shards: flat articles.* (legacy) and nested a/ tree.
    for name in os.listdir(outdir):
        if name.startswith("articles."):
            os.remove(os.path.join(outdir, name))
    a_tree = os.path.join(outdir, "a")
    if os.path.isdir(a_tree):
        shutil.rmtree(a_tree)
    shards = ShardWriter(outdir, shard_mb * 1024 * 1024)
    entries: List[Entry] = []
    n_art = 0
    n_redir = 0
    n_skip = 0
    bytes_out = 0

    with open_dump(dump_path) as fp:
        for title, ns, wikitext in iter_pages(fp):
            if ns != 0:
                n_skip += 1
                continue
            if title.startswith("Talk:"):
                n_skip += 1
                continue
            redir, payload = wikitext_to_payload(wikitext, max_article)
            if redir is not None:
                entries.append(
                    Entry(title, True, redir, SHARD_NONE, 0, 0)
                )
                n_redir += 1
            else:
                if not payload.strip():
                    n_skip += 1
                    continue
                data = payload.encode("ascii", "ignore")
                if not data:
                    n_skip += 1
                    continue
                shard, off = shards.write(data)
                entries.append(Entry(title, False, "", shard, off, len(data)))
                n_art += 1
                bytes_out += len(data)

            if max_articles is not None and (n_art + n_redir) >= max_articles:
                break
            if stats and (n_art + n_redir) % 5000 == 0 and (n_art + n_redir):
                print(
                    f"  … {n_art} articles, {n_redir} redirects, "
                    f"{bytes_out / (1024*1024):.1f} MiB bodies",
                    file=sys.stderr,
                )

    n_shards = shards.close()

    # Sort by ASCII title key (matching wiki_title_cmp); real articles BEFORE
    # redirects so case/diacritic redirects like "TEXAS" -> "Texas" never
    # clobber the real article on deduplication.
    entries.sort(key=lambda e: (title_key(e.title), 1 if e.is_redirect else 0, e.title))
    dedup: List[Entry] = []
    seen = set()
    for e in entries:
        k = title_key(e.title)
        if not k or k in seen:
            continue
        seen.add(k)
        dedup.append(e)
    entries = dedup

    n_kept = write_index(outdir, entries, max_article, n_shards, n_art)

    readme = os.path.join(outdir, "README.txt")
    with open(readme, "w", encoding="ascii", errors="replace") as rf:
        rf.write("NugWiki corpus\n")
        rf.write(f"source: {os.path.basename(dump_path)}\n")
        rf.write(f"articles: {n_art}\n")
        rf.write(f"redirects: {n_redir}\n")
        rf.write(f"index_entries: {n_kept}\n")
        rf.write(f"shards: {n_shards}\n")
        rf.write(f"body_bytes: {bytes_out}\n")
        rf.write(f"max_article: {max_article}\n")

    if stats:
        print(
            f"Packed {n_art} articles, {n_kept} index entries into {outdir} "
            f"({n_shards} shards, {bytes_out / (1024*1024):.1f} MiB bodies)",
            file=sys.stderr,
        )

    if to_hda:
        install_to_hda(outdir, to_hda)


def _kept_entries(entries: List[Entry]) -> List[Entry]:
    """Drop dangling / cyclic redirects; keep articles and resolvable redirects.

    A redirect is kept only if following redirect_to keys reaches a real article
    within the corpus (chains allowed). Indices must be assigned only after this
    list is final — earlier packers rebuilt the map once then dropped more rows,
    leaving redirect offsets pointing at the wrong nearby titles.
    """
    by_key = {title_key(e.title): e for e in entries}
    article_keys = {title_key(e.title) for e in entries if not e.is_redirect}

    def resolves_to_article(start_key: bytes) -> bool:
        if not start_key:
            return False
        seen = set()
        k = start_key
        for _ in range(8):
            if k in article_keys:
                return True
            if k in seen:
                return False
            seen.add(k)
            e = by_key.get(k)
            if e is None or not e.is_redirect:
                return False
            k = title_key(e.redirect_to.lstrip(":"))
        return False

    kept: List[Entry] = []
    for e in entries:
        if not e.is_redirect:
            kept.append(e)
        elif resolves_to_article(title_key(e.redirect_to.lstrip(":"))):
            kept.append(e)
    return kept


def write_index(
    outdir: str,
    entries: List[Entry],
    max_article: int,
    n_shards: int,
    n_art: int,
) -> int:
    """Write titles.dat / titles.idx / wiki.meta. Returns index entry count."""
    # Ensure strict ASCII-key sort order with articles preferred over redirects.
    entries.sort(key=lambda e: (title_key(e.title), 1 if e.is_redirect else 0, e.title))
    dedup: List[Entry] = []
    seen = set()
    for e in entries:
        k = title_key(e.title)
        if not k or k in seen:
            continue
        seen.add(k)
        dedup.append(e)

    final_entries = _kept_entries(dedup)
    key_to_index = {title_key(e.title): i for i, e in enumerate(final_entries)}

    titles_size = 0
    n_art_kept = 0
    with open(os.path.join(outdir, "titles.dat"), "wb") as tfp, open(
        os.path.join(outdir, "titles.idx"), "wb"
    ) as ifp:
        for e in final_entries:
            title_b = stored_title(e.title)
            toff = titles_size
            tfp.write(title_b)
            titles_size += len(title_b)
            if e.is_redirect:
                tgt = key_to_index[title_key(e.redirect_to.lstrip(":"))]
                flags, shard, offset, length = FLAG_REDIRECT, SHARD_NONE, tgt, 0
            else:
                flags, shard, offset, length = 0, e.shard, e.offset, e.length
                n_art_kept += 1
            ifp.write(wr_u32(toff))
            ifp.write(wr_u16(len(title_b)))
            ifp.write(wr_u16(flags))
            ifp.write(wr_u16(shard))
            ifp.write(wr_u16(0))
            ifp.write(wr_u32(offset))
            ifp.write(wr_u32(length))

    n_entries = len(final_entries)
    meta = bytearray(META_SIZE)
    meta[0:4] = MAGIC
    meta[4:6] = wr_u16(VERSION)
    meta[6:8] = wr_u16(0)
    meta[8:12] = wr_u32(n_entries)
    meta[12:16] = wr_u32(n_art_kept)
    meta[16:18] = wr_u16(n_shards)
    meta[18:20] = wr_u16(0)
    meta[20:24] = wr_u32(max_article)
    meta[24:28] = wr_u32(titles_size)
    with open(os.path.join(outdir, "wiki.meta"), "wb") as mfp:
        mfp.write(meta)
    return n_entries


def _rd_u16(buf: bytes, off: int) -> int:
    return struct.unpack_from("<H", buf, off)[0]


def _rd_u32(buf: bytes, off: int) -> int:
    return struct.unpack_from("<I", buf, off)[0]


def repair_index(dump_path: str, outdir: str, stats: bool = False) -> None:
    """Rebuild titles.idx redirect targets without rewriting article shards.

    Use after fixing write_index logic on an already-packed corpus: article
    payloads stay put; only the title index is rewritten from dump redirects.
    """
    meta_path = os.path.join(outdir, "wiki.meta")
    with open(meta_path, "rb") as mfp:
        meta = mfp.read(META_SIZE)
    if meta[:4] != MAGIC:
        raise SystemExit(f"bad magic in {meta_path}")
    n_entries = _rd_u32(meta, 8)
    n_art = _rd_u32(meta, 12)
    n_shards = _rd_u16(meta, 16)
    max_article = _rd_u32(meta, 20)

    with open(os.path.join(outdir, "titles.dat"), "rb") as tfp:
        titles_dat = tfp.read()
    with open(os.path.join(outdir, "titles.idx"), "rb") as ifp:
        idx_dat = ifp.read()

    entries: List[Entry] = []
    redir_keys = set()
    for i in range(n_entries):
        o = i * IDX_SIZE
        toff = _rd_u32(idx_dat, o)
        tlen = _rd_u16(idx_dat, o + 4)
        flags = _rd_u16(idx_dat, o + 6)
        shard = _rd_u16(idx_dat, o + 8)
        offset = _rd_u32(idx_dat, o + 12)
        length = _rd_u32(idx_dat, o + 16)
        title = titles_dat[toff : toff + tlen].decode("ascii", "replace")
        is_redir = bool(flags & FLAG_REDIRECT)
        if is_redir:
            entries.append(Entry(title, True, "", SHARD_NONE, 0, 0))
            redir_keys.add(title_key(title))
        else:
            entries.append(Entry(title, False, "", shard, offset, length))

    if stats:
        print(
            f"Repairing index in {outdir}: {n_entries} entries, "
            f"{len(redir_keys)} redirects (scan dump for targets)…",
            file=sys.stderr,
        )

    targets: dict = {}
    with open_dump(dump_path) as fp:
        for title, ns, wikitext in iter_pages(fp):
            if ns != 0:
                continue
            k = title_key(title)
            if k not in redir_keys or k in targets:
                continue
            redir, _ = wikitext_to_payload(wikitext, max_article)
            if redir is not None:
                targets[k] = redir
            if stats and len(targets) and len(targets) % 20000 == 0:
                print(f"  … {len(targets)} redirect targets", file=sys.stderr)

    filled = 0
    for i, e in enumerate(entries):
        if not e.is_redirect:
            continue
        tgt = targets.get(title_key(e.title))
        if tgt is None:
            continue
        entries[i] = Entry(e.title, True, tgt, SHARD_NONE, 0, 0)
        filled += 1

    n_kept = write_index(outdir, entries, max_article, n_shards, n_art)
    if stats:
        print(
            f"Repaired index: filled {filled}/{len(redir_keys)} redirect targets, "
            f"{n_kept} index entries (was {n_entries})",
            file=sys.stderr,
        )


def main() -> int:
    ap = argparse.ArgumentParser(description="Pack Wikimedia XML dump into NugWiki corpus")
    ap.add_argument("dump", help="pages-articles.xml or .xml.bz2")
    ap.add_argument("outdir", help="output corpus directory")
    ap.add_argument("--max-article-kb", type=int, default=96)
    ap.add_argument("--shard-mb", type=int, default=DEFAULT_SHARD_MB)
    ap.add_argument("--max-articles", type=int, default=None, help="limit pages (testing)")
    ap.add_argument("--stats", action="store_true")
    ap.add_argument(
        "--repair-index",
        action="store_true",
        help="rebuild titles.idx redirect targets from dump without rewriting shards",
    )
    ap.add_argument(
        "--to-hda",
        metavar="IMAGE",
        nargs="?",
        const=True,
        default=None,
        help="after a successful pack, install corpus onto dedicated FAT "
        "image (default: ../HD20_nugwiki.hda). Creates/replaces the image. "
        "Prefer: scripts/setup-data.sh then make pack-hda (uses data/).",
    )
    args = ap.parse_args()
    to_hda = None
    if args.to_hda is True:
        to_hda = os.path.join(
            os.path.dirname(os.path.abspath(__file__)),
            "..",
            "HD20_nugwiki.hda",
        )
        to_hda = os.path.normpath(to_hda)
    elif isinstance(args.to_hda, str):
        to_hda = args.to_hda
    # Default outdir "data" next to pack.py when caller passes that path
    outdir = args.outdir
    if outdir in (".", "data"):
        outdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")
    if args.repair_index:
        repair_index(args.dump, outdir, stats=args.stats)
        if to_hda:
            install_to_hda(outdir, to_hda)
        return 0
    pack_dump(
        args.dump,
        outdir,
        max_article=args.max_article_kb * 1024,
        shard_mb=args.shard_mb,
        max_articles=args.max_articles,
        stats=args.stats,
        to_hda=to_hda,
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
