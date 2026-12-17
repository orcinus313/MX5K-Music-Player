GKD_REPLAYGAIN_WORKER_VERSION = 1
GKD_REPLAYGAIN_WORKER_SITE = $(BR2_EXTERNAL_GKD_MUSIC_PATH)/../scripts
GKD_REPLAYGAIN_WORKER_SITE_METHOD = local
GKD_REPLAYGAIN_WORKER_DEPENDENCIES = ffmpeg python3 python-mutagen gkd-rsgain
GKD_REPLAYGAIN_WORKER_LICENSE = Unverified project source, internal evaluation only

define GKD_REPLAYGAIN_WORKER_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/gkd-replaygain-worker.py $(TARGET_DIR)/usr/libexec/gkd/gkd-replaygain-worker.py
	$(INSTALL) -D -m 0644 $(@D)/gkd-replaygain.py $(TARGET_DIR)/usr/libexec/gkd/gkd-replaygain.py
	$(INSTALL) -D -m 0755 $(@D)/gkd-mpd-maintenance.py $(TARGET_DIR)/usr/libexec/gkd/gkd-mpd-maintenance.py
endef
$(eval $(generic-package))
