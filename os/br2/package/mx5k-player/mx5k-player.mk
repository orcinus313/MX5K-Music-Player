MX5K_PLAYER_VERSION = os
MX5K_PLAYER_SITE = $(BR2_EXTERNAL_MX5KOS_PATH)/../player
MX5K_PLAYER_SITE_METHOD = local
MX5K_PLAYER_LICENSE = MIT
MX5K_PLAYER_DEPENDENCIES = host-pkgconf alsa-lib bluez-alsa dbus ffmpeg libdrm mx5k-ebur128 sdl2 sdl2_image sdl2_ttf taglib
MX5K_PLAYER_CONF_OPTS = -DPLAYER_BUILD=$(shell cd $(BR2_EXTERNAL_MX5KOS_PATH)/../player && cat -- *.* | sha256sum | cut -c1-8)
define MX5K_PLAYER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/mx5kplayer $(TARGET_DIR)/usr/bin/mx5kplayer
	$(INSTALL) -D -m 0644 /assets/NotoSansCJKjp-Regular.otf $(TARGET_DIR)/usr/share/mx5k/font.otf
	$(INSTALL) -D -m 0644 /assets/Noto-OFL.txt $(TARGET_DIR)/usr/share/mx5k/font-license.txt
	$(INSTALL) -D -m 0644 /src/firmware/BCM4345C0.hcd $(TARGET_DIR)/lib/firmware/brcm/BCM4345C0.hcd
	$(foreach chip,43455 43456,
		$(INSTALL) -D -m 0644 /src/firmware/brcmfmac$(chip)-sdio.bin $(TARGET_DIR)/lib/firmware/brcm/brcmfmac$(chip)-sdio.bin
		$(INSTALL) -D -m 0644 /src/firmware/nvram_ap6256.txt $(TARGET_DIR)/lib/firmware/brcm/brcmfmac$(chip)-sdio.txt
	)
endef
$(eval $(cmake-package))
