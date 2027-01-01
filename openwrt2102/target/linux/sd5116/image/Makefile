# SPDX-License-Identifier: GPL-2.0-only
include $(TOPDIR)/rules.mk
include $(INCLUDE_DIR)/image.mk

# Copy the assembled squashfs rootfs unchanged (flashed to mtd6 "rootfs")
define Build/pack-squashfs-rootfs
	cp $(IMAGE_ROOTFS) $@
endef

define Device/Default
	KERNEL_NAME := zImage
	KERNEL := kernel-bin
	FILESYSTEMS := squashfs
endef

# NOTE: kernel 5.4 has a flat arch/arm/boot/dts directory (no hisilicon/
# subdirectory), so DEVICE_DTS_DIR is left unset -> defaults to $(DTS_DIR).
define Device/huawei_hg8310
	DEVICE_VENDOR := Huawei
	DEVICE_MODEL := EchoLife HG8310
	DEVICE_DTS := sd5116-huawei-hg8310
	IMAGES := squashfs-rootfs.img
	IMAGE/squashfs-rootfs.img := pack-squashfs-rootfs
	DEVICE_PACKAGES := sfc-tool phy-patch optic
endef
TARGET_DEVICES += huawei_hg8310

$(eval $(call BuildImage))
