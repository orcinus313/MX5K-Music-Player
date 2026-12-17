GKD_DAP_UI_VERSION = phase3c7
GKD_DAP_UI_SITE = /ui-source
GKD_DAP_UI_SITE_METHOD = local
GKD_DAP_UI_DEPENDENCIES = host-pkgconf libmpdclient pulseaudio sdl2 sdl2_image sdl2_ttf
GKD_DAP_UI_LICENSE = Unverified project source, internal evaluation only

define GKD_DAP_UI_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/gkd-dap-ui $(TARGET_DIR)/usr/bin/gkd-dap-ui
endef

$(eval $(cmake-package))
