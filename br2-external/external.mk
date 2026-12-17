# Phase 4A uses only standard Buildroot packages.

ifeq ($(BR2_PACKAGE_GKD_DAP_UI),y)
SDL2_CONF_OPTS += --enable-video-dummy
endif

include $(sort $(wildcard $(BR2_EXTERNAL_GKD_MUSIC_PATH)/package/*/*.mk))
