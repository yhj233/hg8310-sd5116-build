include $(TOPDIR)/rules.mk

PKG_NAME:=sfc-tool
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/sfc-tool
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=HiSilicon SD5116 SFC300 SPI NOR flash tool
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -O2 -o $(PKG_BUILD_DIR)/sfc_tool $(PKG_BUILD_DIR)/sfc_tool.c
endef

define Package/sfc-tool/install
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/sfc_tool $(1)/usr/sbin/sfc_tool
endef

$(eval $(call BuildPackage,sfc-tool))
