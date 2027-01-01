# SPDX-License-Identifier: GPL-2.0-only
#
# HiSilicon SD5116 GPON ONU target (Huawei EchoLife HG8310)
#
include $(TOPDIR)/rules.mk

ARCH:=arm
BOARD:=sd5116
BOARDNAME:=HiSilicon SD5116 (GPON ONU)
FEATURES:=squashfs rootfs-part
SUBTARGETS:=generic
CPU_TYPE:=cortex-a9

KERNEL_PATCHVER:=6.18
KERNELNAME:=zImage dtbs

define Target/Description
	Build firmware images for HiSilicon SD5116 based GPON ONU boards
	(Huawei EchoLife HG8310). 32 MB RAM, 16 MB SPI NOR, single GE LAN.
	CPU has no usable FPU (CPACR locked by SoC) -> soft-float userspace.
endef

include $(INCLUDE_DIR)/target.mk

# 32 MB RAM: DEFAULT_PACKAGES.router pulls in firewall4/nftables/odhcpd/ppp/ustp.
# A plain "# CONFIG_PACKAGE_x is not set" in seed.config is discarded by
# `make defconfig`, so strip them from the default list itself.
DEFAULT_PACKAGES := $(filter-out firewall4 nftables kmod-nft-offload odhcp6c odhcpd-ipv6only ppp ppp-mod-pppoe ustp,$(DEFAULT_PACKAGES))

DEFAULT_PACKAGES += sfc-tool phy-patch optic

$(eval $(call BuildTarget))
