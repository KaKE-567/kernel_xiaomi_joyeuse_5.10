# auto-detect subdirs
ifeq ($(QTI_TECHPACK), true)
LEGACY_PATH=$(PWD)/../../../vendor/qcom/opensource/audio-kernel
else
LEGACY_PATH=$(PWD)/../vendor/qcom/opensource/audio-kernel/legacy
endif
ifneq ($(CONFIG_ARCH_QTI_VM), y)
ifeq ($(CONFIG_QTI_QUIN_GVM), y)
include $(LEGACY_PATH)/config/gvmauto.conf
endif
ifeq ($(CONFIG_ARCH_SDXPOORWILLS), y)
include $(LEGACY_PATH)/config/sdxpoorwillsauto.conf
export
endif
ifeq ($(CONFIG_ARCH_SM8150), y)
include $(LEGACY_PATH)/config/sm8150auto.conf
export
endif
ifeq ($(CONFIG_ARCH_SDMSHRIKE), y)
include $(LEGACY_PATH)/config/sm8150auto.conf
export
endif
ifeq ($(CONFIG_ARCH_KONA), y)
include $(LEGACY_PATH)/config/konaauto.conf
endif
ifeq ($(CONFIG_ARCH_LAHAINA), y)
include $(LEGACY_PATH)/config/lahainaauto.conf
endif
ifeq ($(CONFIG_ARCH_HOLI), y)
include $(LEGACY_PATH)/config/holiauto.conf
endif
ifeq ($(CONFIG_ARCH_SA8155), y)
include $(LEGACY_PATH)/config/sa8155auto.conf
endif
ifeq ($(CONFIG_ARCH_SA6155), y)
include $(LEGACY_PATH)/config/sa6155auto.conf
endif
ifeq ($(CONFIG_ARCH_SM6150), y)
include $(LEGACY_PATH)/config/sm6150auto.conf
endif
endif
# Use USERINCLUDE when you must reference the UAPI directories only.
USERINCLUDE     += \
                -I$(LEGACY_PATH)/include/uapi/audio

# Use LINUXINCLUDE when you must reference the include/ directory.
# Needed to be compatible with the O= option
LINUXINCLUDE    += \
                -I$(LEGACY_PATH)/include/uapi \
                -I$(LEGACY_PATH)/include/uapi/audio \
                -I$(LEGACY_PATH)/include/asoc \
                -I$(LEGACY_PATH)/include

ifeq ($(CONFIG_QTI_QUIN_GVM), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/gvmautoconf.h
endif
ifeq ($(CONFIG_ARCH_SDXPOORWILLS), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sdxpoorwillsautoconf.h
endif
ifeq ($(CONFIG_ARCH_SM8150), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sm8150autoconf.h
endif
ifeq ($(CONFIG_ARCH_SDMSHRIKE), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sm8150autoconf.h
endif
ifeq ($(CONFIG_ARCH_KONA), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/konaautoconf.h
endif
ifeq ($(CONFIG_ARCH_LAHAINA), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/lahainaautoconf.h
endif
ifeq ($(CONFIG_ARCH_HOLI), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/holiautoconf.h
endif
ifeq ($(CONFIG_ARCH_SA8155), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sa8155autoconf.h
endif
ifeq ($(CONFIG_ARCH_SA6155), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sa6155autoconf.h
endif
ifeq ($(CONFIG_ARCH_SM6150), y)
LINUXINCLUDE    += \
                -include $(LEGACY_PATH)/config/sm6150autoconf.h
endif

ifeq ($(CONFIG_SC_GCC_7180), y)
include $(srctree)/techpack/audio/config/atollauto.conf
export
LINUXINCLUDE += -include $(srctree)/techpack/audio/config/atollautoconf.h
ccflags-y += -Wno-error -Wno-strict-prototypes
endif

obj-y += soc/
obj-y += dsp/
obj-y += ipc/
obj-y += asoc/

M=$(PWD)
AUDIO_ROOT=$(KERNEL_SRC)/$(M)

KBUILD_OPTIONS+=  AUDIO_ROOT=$(AUDIO_ROOT)

all: modules

clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) clean

%:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) $@ $(KBUILD_OPTIONS)
