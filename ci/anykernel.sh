# AnyKernel3 Ramdisk Mod Script for Xiaomi Redmi Note 9 Pro (joyeuse / miatoll)
# Linux 5.10 CLO Android 17 Bring-Up (APatch + SuSFS)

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
supported.versions=14-17
supported.patchlevels=
'; }

block=/dev/block/bootdevice/by-name/boot;
is_slot_device=0;
ramdisk_compression=auto;
patch_vbmeta_flag=auto;

. tools/ak3-core.sh;

dump_boot;

write_boot;
