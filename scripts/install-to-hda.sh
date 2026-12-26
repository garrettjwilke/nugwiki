#!/bin/bash
# Install a NugWiki corpus onto a dedicated FAT32 BlueSCSI image (macOS).
#
# Usage:
#   ./scripts/install-to-hda.sh [CORPUS_DIR] [PATH_TO_HD30.hda]
#
# Default corpus: ../data (from setup-data.sh). Default image: ../../../build/HD30_nugwiki.hda
# (or HDD_IMG / HD30). Creates or replaces the image sized to fit the corpus.
# Corpus files go at the image root so that
# Crisp mounts SCSI 3 at /wiki and NugWiki opens /wiki/wiki.meta.
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
CORPUS="${1:-${NUGWIKI_DATA:-$REPO/data}}"
IMG="${2:-${HDD_IMG:-${HD30:-$REPO/../../build/HD30_nugwiki.hda}}}"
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
	local parent avail_kb need_kb

	parent=$(dirname "$IMG")
	mkdir -p "$parent"
	need_kb=$((size_mb * 1024))
	avail_kb=$(df -k "$parent" | awk 'NR==2 {print $4}')
	if [ -n "$avail_kb" ] && [ "$avail_kb" -lt "$need_kb" ]; then
		echo "Error: not enough free space to create ${size_mb} MiB image" >&2
		echo "  need ~${size_mb} MiB at $parent (df free: $((avail_kb / 1024)) MiB)" >&2
		exit 1
	fi

	echo "Creating $IMG (${size_mb} MiB FAT32, large clusters) ..."
	rm -f "$tmp"
	dd if=/dev/zero of="$tmp" bs=1048576 count="$size_mb" status=none
	new_dev=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$tmp" | awk 'NR==1 {print $1}')
	# MBR + FAT32, then reformat with the largest legal cluster size so
	# NugWiki index seeks stay short even before the kernel cluster map.
	if ! diskutil eraseDisk FAT32 "$VOLNAME" MBRFormat "$new_dev" >/dev/null 2>&1; then
		echo "Error: diskutil eraseDisk failed for $new_dev" >&2
		hdiutil detach "$new_dev" >/dev/null 2>&1 || true
		rm -f "$tmp"
		exit 1
	fi
	diskutil unmountDisk "$new_dev" >/dev/null 2>&1 || true
	local slice="${new_dev}s1"
	local part_secs spc clusters formatted
	# Image size in 512-byte sectors, minus a little MBR slack.
	part_secs=$((size_mb * 2048 - 64))
	spc=128
	while [ "$spc" -gt 1 ]; do
		clusters=$((part_secs / spc))
		# FAT32 needs 65525 clusters; leave slack for reserved/FAT sectors.
		if [ "$clusters" -ge 70000 ]; then
			break
		fi
		spc=$((spc / 2))
	done
	formatted=0
	while [ "$spc" -ge 1 ]; do
		echo "FAT32 cluster size: $((spc * 512)) bytes (${spc} sectors)"
		if newfs_msdos -F 32 -c "$spc" -v "$VOLNAME" "$slice" >/dev/null; then
			formatted=1
			break
		fi
		spc=$((spc / 2))
	done
	if [ "$formatted" -ne 1 ]; then
		echo "Error: newfs_msdos failed for $slice" >&2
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
FILE_COUNT=$(find "$CORPUS" -type f ! -name '._*' ! -name '.DS_Store' | wc -l | tr -d ' ')
DIR_COUNT=$(find "$CORPUS" -type d | wc -l | tr -d ' ')
# Headroom: 5% of corpus + 32 MiB + ~4 KiB/file + ~16 KiB/dir (FAT dir/FAT tables)
# for nested a/DDD shard trees and AppleDouble cleanup slack.
SLACK_KB=$(( NEED_KB / 20 + 32768 + FILE_COUNT * 4 + DIR_COUNT * 16 ))
TARGET_MB=$(( (NEED_KB + SLACK_KB) / 1024 + 32 ))
if [ "$TARGET_MB" -lt 64 ]; then TARGET_MB=64; fi
if [ "$TARGET_MB" -gt 64 ] && [ "$TARGET_MB" -lt 128 ]; then TARGET_MB=128; fi
if [ "$TARGET_MB" -gt 128 ] && [ "$TARGET_MB" -lt 256 ]; then TARGET_MB=256; fi
if [ "$TARGET_MB" -gt 256 ] && [ "$TARGET_MB" -lt 512 ]; then TARGET_MB=512; fi
if [ "$TARGET_MB" -gt 512 ] && [ "$TARGET_MB" -lt 1024 ]; then TARGET_MB=1024; fi
if [ "$TARGET_MB" -gt 1024 ]; then
	TARGET_MB=$(( (TARGET_MB + 255) / 256 * 256 ))
fi

echo "Sizing: corpus ${NEED_KB} KiB, ${FILE_COUNT} files, ${DIR_COUNT} dirs → ${TARGET_MB} MiB image"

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

# Fail loudly if the copy did not fit (should not happen with headroom above).
if [ ! -f "$MNT/wiki.meta" ]; then
	echo "Error: wiki.meta missing after install — image too small or rsync failed" >&2
	exit 1
fi
AVAIL=$(df -k "$MNT" | awk 'NR==2 {print $4}')
if [ -n "$AVAIL" ] && [ "$AVAIL" -lt 1024 ]; then
	echo "Warning: under 1 MiB free on image after install (avail ${AVAIL} KiB)" >&2
fi

echo "Installed:"
ls -la "$MNT" | head -20
if [ -d "$MNT/a" ]; then
	echo "Shard dirs under a/: $(find "$MNT/a" -mindepth 1 -maxdepth 1 -type d | wc -l | tr -d ' ')"
fi
df -h "$MNT"
echo "Done — attach as HD30_nugwiki.hda on SCSI ID 3;"
echo "        the crisp OS mounts /dev/sd3 at /wiki."
