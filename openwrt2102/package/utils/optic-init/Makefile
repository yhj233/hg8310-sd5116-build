include $(TOPDIR)/rules.mk

PKG_NAME:=optic-init
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/optic-init
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=SD5171 PON BOB MCU firmware loader (HG8310)
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./src/* $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(TARGET_CC) $(TARGET_CFLAGS) $(TARGET_LDFLAGS) -O2 -o $(PKG_BUILD_DIR)/optic_init $(PKG_BUILD_DIR)/optic_init.c
endef

define Package/optic-init/install
	$(INSTALL_DIR) $(1)/usr/bin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/optic_init $(1)/usr/bin/optic_init
	$(INSTALL_DIR) $(1)/usr/share/optic-init
	$(INSTALL_DATA) ./files/sd5171_app.bin $(1)/usr/share/optic-init/sd5171_app.bin
	$(INSTALL_DATA) ./files/sd5171_gpon_par.bin $(1)/usr/share/optic-init/sd5171_gpon_par.bin
endef

$(eval $(call BuildPackage,optic-init))
