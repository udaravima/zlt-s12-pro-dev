include $(TOPDIR)/rules.mk

PKG_NAME:=mobiletrunk
PKG_VERSION:=2026.12.22
PKG_RELEASE:=1
PKG_LICENSE:=GPL-2.0-only

# trunk/ checkout this package lives in (the SDK sees it through a symlink)
TRUNK_DIR:=$(shell readlink -f $(CURDIR))/..

include $(INCLUDE_DIR)/package.mk

define Package/mobiletrunk
  SECTION:=utils
  CATEGORY:=Utilities
  TITLE:=Mobile line as a trunk for the house Asterisk (ZLT S12 Pro)
  DEPENDS:=+adb
endef

define Package/mobiletrunk/description
  mobiled (talks to the modem: AT port, calls, WAN watch), trunkd (Asterisk's
  outbound ARI websocket peer), modemaudio (pushed to the modem for call
  audio), the dialplan template, and trunk-setup, which wires Asterisk.
endef

define Package/mobiletrunk/conffiles
/etc/config/mobiletrunk
endef

define Build/Prepare
	[ -f $(TRUNK_DIR)/build/modemaudio ] || { echo "build trunk/build/modemaudio first (sh trunk/build.sh does)"; exit 1; }
	mkdir -p $(PKG_BUILD_DIR)
	$(CP) $(TRUNK_DIR)/common $(TRUNK_DIR)/mobiled $(TRUNK_DIR)/trunkd $(TRUNK_DIR)/Makefile $(PKG_BUILD_DIR)/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR) CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS)" mobiled trunkd
endef

define Package/mobiletrunk/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config \
		$(1)/etc/hotplug.d/iface $(1)/etc/hotplug.d/tty $(1)/usr/share/mobiletrunk
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/build/mobiled $(1)/usr/sbin/mobiled
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/build/trunkd $(1)/usr/sbin/trunkd
	$(INSTALL_BIN) $(TRUNK_DIR)/trunk-setup $(1)/usr/sbin/trunk-setup
	$(INSTALL_BIN) $(TRUNK_DIR)/files/mobiled.init $(1)/etc/init.d/mobiled
	$(INSTALL_BIN) $(TRUNK_DIR)/files/trunkd.init $(1)/etc/init.d/trunkd
	$(INSTALL_DATA) $(TRUNK_DIR)/files/iface.hotplug $(1)/etc/hotplug.d/iface/50-mobiletrunk
	$(INSTALL_DATA) $(TRUNK_DIR)/files/tty.hotplug $(1)/etc/hotplug.d/tty/50-mobiletrunk
	$(INSTALL_CONF) $(TRUNK_DIR)/files/mobiletrunk.config $(1)/etc/config/mobiletrunk
	$(INSTALL_DATA) $(TRUNK_DIR)/asterisk/extensions_mobiletrunk.conf.in $(1)/usr/share/mobiletrunk/
	$(INSTALL_BIN) $(TRUNK_DIR)/build/modemaudio $(1)/usr/share/mobiletrunk/modemaudio
endef

$(eval $(call BuildPackage,mobiletrunk))
