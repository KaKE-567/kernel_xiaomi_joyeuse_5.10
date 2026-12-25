### AnyKernel3 Ramdisk Mod Script for Xiaomi Redmi Note 9 Pro (joyeuse / curtana / miatoll)
### Linux 5.10 CLO Android 17 (clang-r416183b + FullLTO + CFI + SCS)

properties() { '
kernel.string=joyeuse-5.10-cfi-lto
do.devicecheck=1
do.modules=0
do.systemless=1
do.cleanup=1
do.cleanuponabort=0
device.name1=joyeuse
device.name2=miatoll
device.name3=curtana
device.name4=excalibur
device.name5=gram
supported.versions=
supported.patchlevels=
supported.vendorpatchlevels=
'; }

boot_attributes() {
  set_perm_recursive 0 0 755 644 $RAMDISK/*;
  set_perm_recursive 0 0 750 750 $RAMDISK/init* $RAMDISK/sbin;
}

BLOCK=auto;
IS_SLOT_DEVICE=0;
RAMDISK_COMPRESSION=auto;
PATCH_VBMETA_FLAG=auto;

. tools/ak3-core.sh;

# Save previous boot logs (pstore + logdump JDIAGLOG slots) BEFORE flashing!
save_disk_log() {
  local dev="$1" dst="$2" pre="$3" i=0 h seq len;
  [ -e "$dev" ] || return 1;
  while [ $i -lt 16 ]; do
    h=$(dd if="$dev" bs=4096 skip=$((i*1024)) count=1 2>/dev/null | head -n 1 | tr -d '\000' | head -c 200);
    case "$h" in
      "JDIAGLOG seq="*)
        seq=${h#*seq=}; seq=${seq%% *}; len=${h#*len=}; len=${len%% *};
        dd if="$dev" bs=4096 skip=$((i*1024+1)) count=$((len/4096+1)) 2>/dev/null | head -c $len > "$dst/${pre}flash-boot$seq.txt" && echo "boot $seq: $len bytes";
      ;;
    esac;
    i=$((i+1));
  done;
}

save_boot_log() {
  local src=${JLOG_SRC:-/sys/fs/pstore} dst=${JLOG_DST:-/sdcard/Documents/joyeuse-log} t f n=0 b;
  ls $src/* >/dev/null 2>&1 || mount -t pstore pstore $src 2>/dev/null;
  mkdir -p $dst 2>/dev/null || return 0;
  t=$(date +%m%d-%H%M%S);
  for f in $src/*; do
    [ -f "$f" ] && cat "$f" > "$dst/$t-${f##*/}" 2>/dev/null && n=$((n+1));
  done;
  b=${JLOG_DEV:-/dev/block/by-name/logdump}; [ -e $b ] || b=/dev/block/bootdevice/by-name/logdump;
  [ -n "$(save_disk_log $b $dst $t-)" ] && n=$((n+1));
  [ $n -gt 0 ] || { ui_print " " "No log of the previous boot found"; return 0; }
  chown -R 1023:1023 $dst 2>/dev/null; chmod 775 $dst 2>/dev/null; chmod 664 $dst/* 2>/dev/null;
  ui_print " " "Saved $n log file(s) to Documents/joyeuse-log";
}
save_boot_log;

split_boot;
flash_boot;
flash_generic dtbo;
