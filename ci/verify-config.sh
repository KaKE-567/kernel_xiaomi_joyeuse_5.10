#!/usr/bin/env bash
set -euo pipefail

CFG="${1:?usage: verify-config.sh <path/to/.config>}"

require_y() {
  local sym="$1"
  if ! grep -q "^${sym}=y$" "$CFG"; then
    echo "ERROR: Required symbol ${sym}=y is missing in ${CFG}!" >&2
    grep -E "^(# )?${sym}[= ]" "$CFG" || true
    exit 1
  fi
}

require_not_y() {
  local sym="$1"
  if grep -q "^${sym}=y$" "$CFG"; then
    echo "ERROR: Forbidden symbol ${sym}=y is set in ${CFG}!" >&2
    exit 1
  fi
}

echo "=== Verifying Linux 5.10 joyeuse / APatch / SuSFS / Android 17 config ==="

# APatch / KernelPatch symbol lookup and compact image profile
require_y CONFIG_KALLSYMS
require_not_y CONFIG_KALLSYMS_ALL
require_y CONFIG_LTO_NONE
require_not_y CONFIG_LTO_CLANG_THIN
require_y CONFIG_TRACEPOINTS
require_y CONFIG_ANDROID_VENDOR_HOOKS
require_y CONFIG_KPROBES
require_not_y CONFIG_KPROBE_EVENTS
require_not_y CONFIG_UPROBE_EVENTS
require_not_y CONFIG_BPF_EVENTS
require_not_y CONFIG_HIST_TRIGGERS
require_y CONFIG_OVERLAY_FS
require_y CONFIG_TMPFS_XATTR

# SuSFS v2.4.0 standalone
require_y CONFIG_KSU_SUSFS
require_y CONFIG_KSU_SUSFS_SUS_PATH
require_y CONFIG_KSU_SUSFS_SUS_MOUNT
require_y CONFIG_KSU_SUSFS_SUS_KSTAT
require_y CONFIG_KSU_SUSFS_SPOOF_UNAME
require_y CONFIG_KSU_SUSFS_SPOOF_CMDLINE_OR_BOOTCONFIG
require_y CONFIG_KSU_SUSFS_OPEN_REDIRECT
require_y CONFIG_KSU_SUSFS_SUS_MAP

# Non-mainline CAF/CLO + joyeuse boot-critical hardware
# Ensure mainline drivers/gpu/drm/msm is NOT built (CLO techpack/display builds msm_drm)
if grep -qE "^[[:space:]]*obj-\$\(CONFIG_DRM_MSM\)[[:space:]]*\+=[[:space:]]*msm/" drivers/gpu/drm/Makefile; then
  echo "ERROR: Mainline drivers/gpu/drm/msm is still enabled in drivers/gpu/drm/Makefile!" >&2
  exit 1
fi
require_y CONFIG_DRM
require_y CONFIG_DRM_MSM
require_y CONFIG_QCOM_GDSC_REGULATOR
require_y CONFIG_QCOM_MDSS_PLL
require_y CONFIG_ARCH_QCOM
require_y CONFIG_SC_GCC_7180
require_y CONFIG_PINCTRL_SC7180
require_y CONFIG_QCOM_RPMH
require_y CONFIG_QCOM_COMMAND_DB
require_y CONFIG_QCOM_SMEM
require_y CONFIG_QCOM_PDC
require_y CONFIG_REGULATOR_QCOM_RPMH
require_y CONFIG_SCSI_UFS_QCOM
require_y CONFIG_PHY_QCOM_UFS_V3
require_y CONFIG_USB_DWC3_QCOM
require_y CONFIG_PHY_QCOM_QUSB2
require_y CONFIG_QCOM_KGSL
require_y CONFIG_QSEECOM
require_y CONFIG_QCOM_IOMMU_UTIL
require_y CONFIG_QCOM_MEM_BUF_DEV
require_y CONFIG_INTERCONNECT_QCOM_DEBUG
require_y CONFIG_PSTORE_RAM
require_y CONFIG_TOUCHSCREEN_FTS_SPI
require_y CONFIG_FINGERPRINT_FPC1020
require_y CONFIG_NFC_QTI_I2C
require_y CONFIG_QPNP_REVID
require_y CONFIG_REGULATOR_QPNP_LCDB
require_y CONFIG_BACKLIGHT_QCOM_SPMI_WLED
require_y CONFIG_QPNP_QG
require_y CONFIG_QPNP_SMB5
require_y CONFIG_ICNSS2
require_y CONFIG_QCOM_PDR_HELPERS
require_y CONFIG_QCA_CLD_WLAN
require_y CONFIG_MSM_ADSPRPC
require_y CONFIG_RMNET
require_y CONFIG_VIDEO_QCOM_VENUS
require_y CONFIG_LEDS_QPNP_FLASH_V2
require_y CONFIG_USB_PD_POLICY
require_y CONFIG_MSM_BT_POWER
require_y CONFIG_SND_SOC_TAS2562
require_y CONFIG_QCOM_Q6V5_PAS

# Android 17 core
require_y CONFIG_BPF_SYSCALL
require_y CONFIG_BPF_JIT
require_y CONFIG_CGROUP_BPF
require_y CONFIG_EROFS_FS
require_y CONFIG_F2FS_FS
require_y CONFIG_ANDROID_BINDER_IPC
require_y CONFIG_ANDROID_BINDERFS
require_y CONFIG_SECURITY_SELINUX
require_y CONFIG_SCHED_TUNE

echo "OK: All required APatch, SuSFS, Android 17, and joyeuse 5.10 config checks passed!"
