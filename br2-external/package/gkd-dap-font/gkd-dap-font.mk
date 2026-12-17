GKD_DAP_FONT_VERSION = 2.004
GKD_DAP_FONT_SITE = /noto-source
GKD_DAP_FONT_SITE_METHOD = local
GKD_DAP_FONT_LICENSE = OFL-1.1
GKD_DAP_FONT_LICENSE_FILES = Noto-OFL.txt Noto-font-notices.txt

define GKD_DAP_FONT_BUILD_CMDS
	cd $(@D) && printf '%s\n' \
		'6a73f9541c2de74158c0e7cf6b0a58ef774f5a780bf191f2d7ec9cc53efe2bf2  Noto-OFL.txt' \
		'6228351b3c07657db6a410ce8794a9ec876d03ca301bff98eb230b8577751686  Noto-font-notices.txt' \
		'68a3fc98800b2a27b371f2fb79991daf3633bd89309d4ffaa6946fd587f375b5  NotoSansCJKjp-Regular.otf' | sha256sum -c -
endef

define GKD_DAP_FONT_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0644 $(@D)/NotoSansCJKjp-Regular.otf $(TARGET_DIR)/usr/share/fonts/gkd/NotoSansCJKjp-Regular.otf
	$(INSTALL) -D -m 0644 $(@D)/Noto-OFL.txt $(TARGET_DIR)/usr/share/licenses/gkd/Noto-OFL.txt
	$(INSTALL) -D -m 0644 $(@D)/Noto-font-notices.txt $(TARGET_DIR)/usr/share/licenses/gkd/Noto-font-notices.txt
endef

$(eval $(generic-package))
