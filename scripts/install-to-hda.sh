#!/bin/bash
# Install a NugWiki corpus onto a dedicated FAT32 BlueSCSI image (macOS).
#
# Usage:
#   ./scripts/install-to-hda.sh [CORPUS_DIR] [PATH_TO_HD20.hda]
#
# Default corpus: ../data (from setup-data.sh). Default image: ../../HD20_nugwiki.hda
# (or HDD_IMG / HD20). Creates or replaces the image sized to fit the corpus.
# Corpus files go at the image root so that
# `mount -t macfat -o ro scsi2 /root/nugwiki` yields /root/nugwiki/wiki.meta etc.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
CORPUS="${1:-${NUGWIKI_DATA:-$REPO/data}}"
IMG="${2:-${HDD_IMG:-${HD20:-$REPO/../HD20_nugwiki.hda}}}"
VOLNAME="${NUGWIKI_VOLNAME:-NUGWIKI}"

if [ ! -d "$CORPUS" ]; then
	echo "Error: corpus directory not found: $CORPUS" >&2
	echo "Run: ./scripts/setup-data.sh [DUMP.xml.bz2 | CORPUS_DIR]" >&2
	exit 2
fi
if [ ! -f "$CORPUS/wiki.meta" ]; then
	echo "Error: $CORPUS is not a NugWiki corpus (missing wiki.meta)" >&2
	echo "Run: ./scripts/setup-data.sh [DUMP.xml.bz2 | CORPUS_DIR]" >&2
	exit 1
fi

export COPYFILE_DISABLE=1

MNT=""
DEV=""
cleanup() {
	if [ -n "${DEV:-}" ]; then
		hdiutil detach "$DEV" >/dev/null 2>&1 || hdiutil detach -force "$DEV" >/dev/null 2>&1 || true
	fi
}
trap cleanup EXIT INT TERM

attach_img() {
	local path="$1"
	local out
	out=$(hdiutil attach -imagekey diskimage-class=CRawDiskImage "$path")
	DEV=$(echo "$out" | awk 'NR==1 {print $1}')
	MNT=$(echo "$out" | awk '/\/Volumes\// {sub(/^.*\/Volumes\//, "/Volumes/"); print; exit}')
	if [ -z "$MNT" ] || [ ! -d "$MNT" ]; then
		echo "Error: failed to mount $path" >&2
		echo "$out" >&2
		exit 1
	fi
}

detach_img() {
	if [ -n "${DEV:-}" ]; then
		sync
		hdiutil detach "$DEV" >/dev/null 2>&1 || hdiutil detach -force "$DEV" >/dev/null 2>&1 || true
		DEV=""
		MNT=""
	fi
}

corpus_kb() {
	du -sk "$CORPUS" | awk '{print $1}'
}

# Create IMG as an MBR FAT32 raw disk of size_mb MiB.
create_image() {
	local size_mb="$1"
	local tmp="${IMG}.new.$$"
	local new_dev

	echo "Creating $IMG (${size_mb} MiB FAT32, large clusters) ..."
	rm -f "$tmp"
	dd if=/dev/zero of="$tmp" bs=1048576 count="$size_mb" status=none
	new_dev=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$tmp" | awk 'NR==1 {print $1}')
	# Prefer 64 KiB clusters when diskutil allows (shortens FAT chain walks).
	if ! diskutil eraseDisk FAT32 "$VOLNAME" MBRFormat "$new_dev" >/dev/null 2>&1; then
		echo "Error: diskutil eraseDisk failed for $new_dev" >&2
		hdiutil detach "$new_dev" >/dev/null 2>&1 || true
		rm -f "$tmp"
		exit 1
	fi
	hdiutil detach "$new_dev" >/dev/null

	mv "$tmp" "$IMG"
}

echo "Corpus: $CORPUS ($(du -sh "$CORPUS" | awk '{print $1}'))"
echo "Image:  $IMG"

NEED_KB=$(corpus_kb)
# FAT overhead + slack; round up to a convenient MiB size
TARGET_MB=$(( (NEED_KB + 16384) / 1024 + 16 ))
if [ "$TARGET_MB" -lt 64 ]; then TARGET_MB=64; fi
if [ "$TARGET_MB" -gt 64 ] && [ "$TARGET_MB" -lt 128 ]; then TARGET_MB=128; fi
if [ "$TARGET_MB" -gt 128 ] && [ "$TARGET_MB" -lt 256 ]; then TARGET_MB=256; fi
if [ "$TARGET_MB" -gt 256 ] && [ "$TARGET_MB" -lt 512 ]; then TARGET_MB=512; fi
if [ "$TARGET_MB" -gt 512 ] && [ "$TARGET_MB" -lt 1024 ]; then TARGET_MB=1024; fi
if [ "$TARGET_MB" -gt 1024 ]; then
	TARGET_MB=$(( (TARGET_MB + 255) / 256 * 256 ))
fi

create_image "$TARGET_MB"
attach_img "$IMG"
echo "Mounted at $MNT ($DEV)"

echo "Installing corpus at image root ..."
# Clear any AppleDouble junk from a fresh format, then copy corpus files up top
find "$MNT" -mindepth 1 -maxdepth 1 ! -name '.fseventsd' ! -name '.Spotlight-V100' \
	! -name '.Trashes' -exec rm -rf {} + 2>/dev/null || true
rsync -a --exclude '._*' --exclude '.DS_Store' "$CORPUS"/ "$MNT"/
find "$MNT" -name '._*' -delete 2>/dev/null || true
sync

echo "Installed:"
ls -la "$MNT" | head -20
df -h "$MNT"
echo "Done — place as HD20_nugwiki.hda on the BlueSCSI SD card;"
echo "        nugget-linux mounts scsi2 RO at /root/nugwiki."
