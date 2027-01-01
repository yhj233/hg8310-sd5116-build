include $(TOPDIR)/rules.mk

PKG_NAME:=luci-app-pon
PKG_VERSION:=1.0
PKG_RELEASE:=1

include $(INCLUDE_DIR)/package.mk

define Package/luci-app-pon
  SECTION:=luci
  CATEGORY:=LuCI
  SUBMENU:=3. Applications
  TITLE:=LuCI support for SD5116/HG8310 GPON PON configuration and status
  DEPENDS:=+luci-base +gpon-init +optic
  PKGARCH:=all
endef

define Package/luci-app-pon/description
  LuCI page "Network -> PON" for the HG8310 GPON board: shows PON
  module/GPON MAC status and stores ONU registration parameters
  (SN / PLOAM password / LOID / VLAN) in /etc/config/pon.
endef

define Build/Prepare
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) ./root $(PKG_BUILD_DIR)/
	$(CP) ./htdocs $(PKG_BUILD_DIR)/
endef

define Build/Compile
endef

define Package/luci-app-pon/install
	$(INSTALL_DIR) $(1)/www/luci-static/resources/view
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/htdocs/luci-static/resources/view/pon.js $(1)/www/luci-static/resources/view/pon.js
	$(INSTALL_DIR) $(1)/usr/share/luci/menu.d
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/root/usr/share/luci/menu.d/luci-app-pon.json $(1)/usr/share/luci/menu.d/luci-app-pon.json
	$(INSTALL_DIR) $(1)/usr/share/rpcd/acl.d
	$(INSTALL_DATA) $(PKG_BUILD_DIR)/root/usr/share/rpcd/acl.d/luci-app-pon.json $(1)/usr/share/rpcd/acl.d/luci-app-pon.json
	$(INSTALL_DIR) $(1)/usr/sbin
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/root/usr/sbin/ponctl $(1)/usr/sbin/ponctl
	$(INSTALL_DIR) $(1)/etc/config
	$(INSTALL_CONF) $(PKG_BUILD_DIR)/root/etc/config/pon $(1)/etc/config/pon
endef

$(eval $(call BuildPackage,luci-app-pon))
