include $(TOPDIR)/rules.mk

PKG_NAME:=mobiletrunk
PKG_VERSION:=2026.12.24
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
  # else the package names the folder it was built in
  SOURCE:=feeds/zltphone/trunk/mobiletrunk
endef

define Package/mobiletrunk/description
  mobiled (talks to the modem: AT port, calls, WAN watch), trunkd (Asterisk's
  outbound ARI websocket peer), housecall (the phone menu on extension 880) and
  its voice, modemaudio (pushed to the modem for call audio), the dialplan
  template, and trunk-setup, which wires Asterisk.
endef

define Package/mobiletrunk/conffiles
/etc/config/mobiletrunk
endef

define Build/Prepare
	[ -f $(TRUNK_DIR)/build/modemaudio ] || { echo "build trunk/build/modemaudio first (sh trunk/build.sh does)"; exit 1; }
	mkdir -p $(PKG_BUILD_DIR)/trunk $(PKG_BUILD_DIR)/fxs/slicctl
	$(CP) $(TRUNK_DIR)/common $(TRUNK_DIR)/mobiled $(TRUNK_DIR)/trunkd $(TRUNK_DIR)/housecall $(TRUNK_DIR)/Makefile $(PKG_BUILD_DIR)/trunk/
	$(CP) $(TRUNK_DIR)/../fxs/slicctl/asock.c $(TRUNK_DIR)/../fxs/slicctl/asock.h $(PKG_BUILD_DIR)/fxs/slicctl/
endef

define Build/Compile
	$(MAKE) -C $(PKG_BUILD_DIR)/trunk CC="$(TARGET_CC)" CFLAGS="$(TARGET_CFLAGS)" HCLIBS= mobiled trunkd housecall
endef

define Package/mobiletrunk/install
	$(INSTALL_DIR) $(1)/usr/sbin $(1)/etc/init.d $(1)/etc/config \
		$(1)/etc/hotplug.d/iface $(1)/etc/hotplug.d/tty $(1)/etc/hotplug.d/ntp \
		$(1)/usr/share/mobiletrunk $(1)/usr/share/housecall $(1)/lib/upgrade/keep.d
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/trunk/build/mobiled $(1)/usr/sbin/mobiled
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/trunk/build/trunkd $(1)/usr/sbin/trunkd
	$(INSTALL_BIN) $(PKG_BUILD_DIR)/trunk/build/housecall $(1)/usr/sbin/housecall
	$(INSTALL_BIN) $(TRUNK_DIR)/trunk-setup $(1)/usr/sbin/trunk-setup
	$(INSTALL_BIN) $(TRUNK_DIR)/files/mobiled.init $(1)/etc/init.d/mobiled
	$(INSTALL_BIN) $(TRUNK_DIR)/files/trunkd.init $(1)/etc/init.d/trunkd
	$(INSTALL_DATA) $(TRUNK_DIR)/files/iface.hotplug $(1)/etc/hotplug.d/iface/50-mobiletrunk
	$(INSTALL_BIN) $(TRUNK_DIR)/files/housecall.init $(1)/etc/init.d/housecall
	$(INSTALL_DATA) $(TRUNK_DIR)/files/tty.hotplug $(1)/etc/hotplug.d/tty/50-mobiletrunk
	$(INSTALL_DATA) $(TRUNK_DIR)/files/housecall.ntp $(1)/etc/hotplug.d/ntp/60-housecall
	$(INSTALL_CONF) $(TRUNK_DIR)/files/mobiletrunk.config $(1)/etc/config/mobiletrunk
	$(INSTALL_DATA) $(TRUNK_DIR)/asterisk/extensions_mobiletrunk.conf.in $(1)/usr/share/mobiletrunk/
	$(INSTALL_BIN) $(TRUNK_DIR)/build/modemaudio $(1)/usr/share/mobiletrunk/modemaudio
	$(INSTALL_DATA) $(TRUNK_DIR)/housecall/voice/*.sln $(TRUNK_DIR)/housecall/voice/LICENSE.md $(1)/usr/share/housecall/
	$(INSTALL_DATA) $(TRUNK_DIR)/files/housecall.keep $(1)/lib/upgrade/keep.d/housecall
	# the PINs' folder, empty: root only
	$(INSTALL_DIR) -m0700 $(1)/etc/housecall
endef

$(eval $(call BuildPackage,mobiletrunk))
