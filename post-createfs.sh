#!/bin/sh
set -e
# The slot's boot image: kernel, device tree and initramfs in the form the
# launcher on iOS hands to iBEC.
"$NERVES_DEFCONFIG_DIR/initramfs/build.sh"
"$NERVES_DEFCONFIG_DIR/boot/build.sh"

FWUP_CONFIG=$NERVES_DEFCONFIG_DIR/fwup.conf
$BR2_EXTERNAL_NERVES_PATH/board/nerves-common/post-createfs.sh $TARGET_DIR $FWUP_CONFIG
