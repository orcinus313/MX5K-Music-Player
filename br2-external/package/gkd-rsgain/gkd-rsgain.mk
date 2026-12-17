GKD_RSGAIN_VERSION = 3.4
GKD_RSGAIN_SITE = $(call github,complexlogic,rsgain,v$(GKD_RSGAIN_VERSION))
GKD_RSGAIN_LICENSE = BSD-2-Clause
GKD_RSGAIN_LICENSE_FILES = LICENSE
GKD_RSGAIN_DEPENDENCIES = host-pkgconf ffmpeg taglib gkd-libebur128 inih fmt
GKD_RSGAIN_CONF_OPTS = -DCMAKE_DISABLE_FIND_PACKAGE_Git=ON
$(eval $(cmake-package))
