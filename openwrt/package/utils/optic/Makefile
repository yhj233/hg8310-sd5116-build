include $(TOPDIR)/rules.mk

PKG_NAME:=optic
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/optic
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SFF-8472 / SD5171 optic transceiver diagnostic tool
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -O2 -o $(PKG_BUILD_DIR)/optic $(PKG_BUILD_DIR)/optic.c -lm
endef

define Package/optic/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/optic $(1)/usr/bin/optic
endef

$(eval $(call BuildPackage,optic))
