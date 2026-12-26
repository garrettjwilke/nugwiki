#!/bin/bash
# Prepare nugwiki/data for packing onto HD30.
#
# Usage:
#   ./scripts/setup-data.sh                      # use existing data/, or pack default dump
#   ./scripts/setup-data.sh DUMP.xml[.bz2]       # pack raw Wikimedia dump → data/
#   ./scripts/setup-data.sh /path/to/corpus      # copy an already-packed corpus → data/
#
# data/ must contain wiki.meta (and the rest of the pack) before make pack-hda.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
DATA="${NUGWIKI_DATA:-$REPO/data}"
DEFAULT_DUMP="${DUMP:-$REPO/dumps/simplewiki-latest-pages-articles.xml.bz2}"
SRC="${1:-}"

is_corpus_dir() {
	[ -d "$1" ] && [ -f "$1/wiki.meta" ]
}

pack_dump() {
	local dump="$1"
	echo "Packing dump → $DATA"
	echo "  source: $dump"
	rm -rf "$DATA"
	mkdir -p "$DATA"
	python3 "$REPO/pack.py" "$dump" "$DATA" --stats
}

sync_corpus() {
	local src="$1"
	# Already the canonical tree — nothing to do
	if [ "$(cd "$src" && pwd)" = "$(mkdir -p "$DATA" && cd "$DATA" && pwd)" ]; then
		echo "Corpus already at $DATA"
		return 0
	fi
	echo "Copying corpus → $DATA"
	echo "  source: $src"
	rm -rf "$DATA"
	mkdir -p "$DATA"
	rsync -a --exclude '._*' --exclude '.DS_Store' "$src"/ "$DATA"/
}

echo "NugWiki data dir: $DATA"

if [ -n "$SRC" ]; then
	if [ -f "$SRC" ]; then
		case "$SRC" in
			*.xml|*.xml.bz2|*.XML|*.XML.BZ2) pack_dump "$SRC" ;;
			*)
				echo "Error: not a Wikimedia dump (.xml / .xml.bz2): $SRC" >&2
				exit 2
				;;
		esac
	elif is_corpus_dir "$SRC"; then
		sync_corpus "$SRC"
	else
		echo "Error: need a dump file or a packed corpus directory (with wiki.meta)" >&2
		echo "  got: $SRC" >&2
		exit 2
	fi
elif is_corpus_dir "$DATA"; then
	echo "Using existing corpus in $DATA ($(du -sh "$DATA" | awk '{print $1}'))"
elif [ -f "$DEFAULT_DUMP" ]; then
	pack_dump "$DEFAULT_DUMP"
else
	echo "Error: no corpus in $DATA and no dump at $DEFAULT_DUMP" >&2
	echo "Usage: $0 [DUMP.xml.bz2 | CORPUS_DIR]" >&2
	exit 2
fi

if ! is_corpus_dir "$DATA"; then
	echo "Error: $DATA is not a valid NugWiki corpus (missing wiki.meta)" >&2
	exit 1
fi

echo "Ready: $DATA ($(du -sh "$DATA" | awk '{print $1}'), $(ls "$DATA"/articles.* 2>/dev/null | wc -l | tr -d ' ') shards)"
