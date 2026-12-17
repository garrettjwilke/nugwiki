#!/bin/bash
# Install a NugWiki corpus onto the FAT32 Home disk image (macOS).
#
# Usage:
#   ./scripts/install-to-hda.sh CORPUS_DIR [PATH_TO_HD10.hda]
#
# Default image: ../../HD10_home_directory.hda (repo root) or HDD_IMG / HD10.
# If the corpus does not fit, the image is grown (backup kept as *.bak).
set -euo pipefail

REPO="$(cd "$(dirname "$0")/.." && pwd)"
CORPUS="${1:-}"
IMG="${2:-${HDD_IMG:-${HD10:-$REPO/../HD10_home_directory.hda}}}"

if [ -z "$CORPUS" ] || [ ! -d "$CORPUS" ]; then
	echo "Usage: $0 CORPUS_DIR [HD10_home_directory.hda]" >&2
	exit 2
fi
if [ ! -f "$CORPUS/wiki.meta" ]; then
	echo "Error: $CORPUS is not a NugWiki corpus (missing wiki.meta)" >&2
	exit 1
fi
if [ ! -f "$IMG" ]; then
	echo "Error: disk image not found: $IMG" >&2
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

avail_kb() {
	df -k "$MNT" | awk 'NR==2 {print $4}'
}

used_on_mnt_kb() {
	du -sk "$MNT" 2>/dev/null | awk '{print $1}'
}

corpus_kb() {
	du -sk "$CORPUS" | awk '{print $1}'
}

# Recreate IMG as a larger MBR FAT32 raw disk, preserving existing files.
grow_image() {
	local size_mb="$1"
	local tmp="${IMG}.grow.$$"
	local staging="${IMG}.stage.$$"
	local old_dev old_mnt new_dev new_mnt

	echo "Growing $IMG to ${size_mb} MiB (corpus needs more room) ..."
	rm -rf "$staging"
	mkdir -p "$staging"

	attach_img "$IMG"
	# Copy everything except junk / old Wiki (we'll replace Wiki next)
	rsync -a --exclude '._*' --exclude '.DS_Store' \
		--exclude 'Wiki' --exclude 'nugwiki' \
		"$MNT"/ "$staging"/
	detach_img

	rm -f "$tmp"
	dd if=/dev/zero of="$tmp" bs=1048576 count="$size_mb" status=none
	# Partition + format as MBR FAT32 named NUGGETFAT
	new_dev=$(hdiutil attach -nomount -imagekey diskimage-class=CRawDiskImage "$tmp" | awk 'NR==1 {print $1}')
	diskutil eraseDisk FAT32 NUGGETFAT MBRFormat "$new_dev" >/dev/null
	hdiutil detach "$new_dev" >/dev/null

	attach_img "$tmp"
	rsync -a --exclude '._*' --exclude '.DS_Store' "$staging"/ "$MNT"/
	detach_img
	rm -rf "$staging"

	cp -p "$IMG" "${IMG}.bak"
	mv "$tmp" "$IMG"
	echo "Grew image; previous copy at ${IMG}.bak"
}

echo "Corpus: $CORPUS ($(du -sh "$CORPUS" | awk '{print $1}'))"
echo "Image:  $IMG"

NEED_KB=$(corpus_kb)
# Leave ~8 MiB headroom for FAT + prefs
NEED_KB=$((NEED_KB + 8192))

attach_img "$IMG"
echo "Mounted at $MNT ($DEV)"
AVAIL_KB=$(avail_kb)
# If an old corpus dir exists, its space will be freed when we replace it
for old in Wiki nugwiki; do
	if [ -d "$MNT/$old" ]; then
		OLD_KB=$(du -sk "$MNT/$old" | awk '{print $1}')
		AVAIL_KB=$((AVAIL_KB + OLD_KB))
	fi
done

if [ "$NEED_KB" -gt "$AVAIL_KB" ]; then
	USED_KB=$(used_on_mnt_kb)
	# Target size: existing used (minus old corpus) + corpus + 32 MiB slack
	for old in Wiki nugwiki; do
		if [ -d "$MNT/$old" ]; then
			USED_KB=$((USED_KB - $(du -sk "$MNT/$old" | awk '{print $1}')))
		fi
	done
	detach_img
	TARGET_MB=$(( (USED_KB + NEED_KB) / 1024 + 32 ))
	# Round up to nice sizes
	if [ "$TARGET_MB" -lt 256 ]; then TARGET_MB=256; fi
	if [ "$TARGET_MB" -gt 256 ] && [ "$TARGET_MB" -lt 512 ]; then TARGET_MB=512; fi
	if [ "$TARGET_MB" -gt 512 ] && [ "$TARGET_MB" -lt 1024 ]; then TARGET_MB=1024; fi
	if [ "$TARGET_MB" -gt 1024 ]; then
		# round up to next 256 MiB
		TARGET_MB=$(( (TARGET_MB + 255) / 256 * 256 ))
	fi
	grow_image "$TARGET_MB"
	attach_img "$IMG"
	echo "Remounted at $MNT ($DEV)"
fi

echo "Installing nugwiki/ ..."
rm -rf "$MNT/Wiki" "$MNT/nugwiki"
mkdir -p "$MNT/nugwiki"
rsync -a --exclude '._*' --exclude '.DS_Store' "$CORPUS"/ "$MNT/nugwiki/"
find "$MNT/nugwiki" -name '._*' -delete 2>/dev/null || true
sync

echo "Installed:"
ls -la "$MNT/nugwiki" | head -20
df -h "$MNT"
echo "Done — corpus at /root/nugwiki on next boot."
