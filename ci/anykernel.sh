### AnyKernel3 Ramdisk Mod Script for Xiaomi Redmi Note 9 Pro (joyeuse / miatoll)
### Linux 5.10 CLO Android 17 Bring-Up (APatch + SuSFS)

properties() { '
kernel.string=joyeuse-5.10-a17-apatch-susfs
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

split_boot;
flash_boot;
flash_generic dtbo;
