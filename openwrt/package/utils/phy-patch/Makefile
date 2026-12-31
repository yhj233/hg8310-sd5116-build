include $(TOPDIR)/rules.mk

PKG_NAME:=phy-patch
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/phy-patch
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SD5116S built-in PHY firmware patch downloader
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -O2 -o $(PKG_BUILD_DIR)/phy_patch $(PKG_BUILD_DIR)/phy_patch.c
endef

define Package/phy-patch/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/phy_patch $(1)/usr/bin/phy_patch
endef

$(eval $(call BuildPackage,phy-patch))
