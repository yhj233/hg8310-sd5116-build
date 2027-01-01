include $(TOPDIR)/rules.mk

PKG_NAME:=gpon-init
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/gpon-init
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SD5116 PON SerDes + GPON MAC bring-up probe/init (HG8310)
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -O2 -o $(PKG_BUILD_DIR)/gpon_probe $(PKG_BUILD_DIR)/gpon_probe.c
endef

define Package/gpon-init/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/gpon_probe $(1)/usr/bin/gpon_probe
endef

$(eval $(call BuildPackage,gpon-init))
