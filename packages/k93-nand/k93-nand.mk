################################################################################
#
# k93-nand
#
################################################################################

K93_NAND_VERSION = 1
K93_NAND_SITE = $(NERVES_DEFCONFIG_DIR)/packages/k93-nand/src
K93_NAND_SITE_METHOD = local
K93_NAND_LICENSE = GPL-2.0
K93_NAND_MODULE_SUBDIRS = driver/storage-ro prepare

define K93_NAND_BUILD_CMDS
	$(TARGET_CC) $(TARGET_CFLAGS) -Wall -Wextra $(TARGET_LDFLAGS) \
		-o $(@D)/tools/load-module-once $(@D)/tools/load-module-once.c
endef

define K93_NAND_INSTALL_TARGET_CMDS
	$(INSTALL) -D -m 0755 $(@D)/tools/load-module-once $(TARGET_DIR)/usr/lib/k93-nand/load-module-once
	$(INSTALL) -D -m 0755 $(@D)/tools/k93-prepare $(TARGET_DIR)/usr/lib/k93-nand/k93-prepare
endef

$(eval $(kernel-module))
$(eval $(generic-package))
