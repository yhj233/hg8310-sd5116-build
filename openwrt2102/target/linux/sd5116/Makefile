# SPDX-License-Identifier: GPL-2.0-only
#
# HiSilicon SD5116 GPON ONU target (Huawei EchoLife HG8310)
# OpenWrt 21.02 port: kernel 5.4.238 (openwrt-21.02), luci + uhttpd included.
#
include $(TOPDIR)/rules.mk

ARCH:=arm
BOARD:=sd5116
BOARDNAME:=HiSilicon SD5116 (GPON ONU)
FEATURES:=squashfs
SUBTARGETS:=generic
CPU_TYPE:=cortex-a9

KERNEL_PATCHVER:=5.4
KERNELNAME:=zImage dtbs

define Target/Description
	Build firmware images for HiSilicon SD5116 based GPON ONU boards
	(Huawei EchoLife HG8310). 32 MB RAM, 16 MB SPI NOR, single 100M LAN.
	CPU has no usable FPU (CPACR locked by SoC) -> soft-float userspace.
	OpenWrt 21.02 (kernel 5.4) with a 32 MB RAM diet: firewall/odhcpd/ppp
	stripped, dnsmasq kept for DHCP, LuCI + uhttpd for a web UI.
endef

include $(INCLUDE_DIR)/target.mk

# 32 MB RAM: 21.02 DEFAULT_PACKAGES.router pulls in firewall/iptables/ip6tables/
# odhcp6c/odhcpd-ipv6only/ppp/ppp-mod-pppoe.  Strip them from the default list
# itself so `make defconfig` cannot re-add them (see seed.config as well).
DEFAULT_PACKAGES := $(filter-out firewall ip6tables iptables kmod-ipt-offload odhcp6c odhcpd-ipv6only ppp ppp-mod-pppoe,$(DEFAULT_PACKAGES))

DEFAULT_PACKAGES += sfc-tool phy-patch optic optic-init gpon-init luci-app-pon

$(eval $(call BuildTarget))
