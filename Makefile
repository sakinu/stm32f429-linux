BUILDROOT_VERSION := 2026.02
ROOT_DIR := $(CURDIR)
BUILDROOT_DIR := $(ROOT_DIR)/buildroot-$(BUILDROOT_VERSION)
BUILDROOT_TAR := buildroot-$(BUILDROOT_VERSION).tar.xz
ASSETS_SRC := cellphone/lv_port_linux/lvgl/demos/cellphone/assets/photos

all: fetch defconfig build doom rootfs-ext2

fetch:
	chmod +x fetch.sh
	./fetch.sh

defconfig:
	make -C $(BUILDROOT_DIR) stm32f429_disco_xip_defconfig

cellphone:
	cellphone/cellphone-build.sh

# Build from the current cellphone/lv_port_linux/ tree as-is (no clone/patches).
cellphone-rebuild:
	cellphone/cellphone-build.sh rebuild

# Export the commits in lv_port_linux/ and its lvgl/ to cellphone/*.patch.
cellphone-patches:
	cellphone/cellphone-build.sh patches

# --- DOOM (doomgeneric) DRM build ---
# Build logic + source set live in doomgeneric/doom-build.sh (mirrors
# cellphone-build.sh). doom1.wad is the shareware IWAD shipped in the source
# (doomgeneric/doomgeneric/doom1.wad); rootfs-ext2 just copies it.
doom:
	doomgeneric/doom-build.sh

# Force a recompile from the current doomgeneric/ source.
doom-rebuild:
	doomgeneric/doom-build.sh rebuild

initromfs: cellphone
	make -C init
	rm -rf rootfs
	mkdir rootfs
	mkdir -p rootfs/bin
	mkdir -p rootfs/dev
	mkdir -p rootfs/lib
	mkdir -p rootfs/proc
	mkdir -p rootfs/root
	mkdir -p rootfs/usr/lib/ts
	mkdir -p rootfs/usr/lib
	mv init/init rootfs
	cp -a -d $(BUILDROOT_DIR)/output/target/lib/libc.so rootfs/lib
	cp -a -d $(BUILDROOT_DIR)/output/target/lib/ld-musl-arm.so.1 rootfs/lib
	cp -d cellphone/build/lib/libts.so.* rootfs/usr/lib
	cp -a $(BUILDROOT_DIR)/output/target/usr/lib/*libdrm* rootfs/usr/lib
	cp -a $(BUILDROOT_DIR)/output/target/usr/lib/*libevdev* rootfs/usr/lib
	$(BUILDROOT_DIR)/output/host/bin/arm-linux-strip rootfs/usr/lib/lib*
	$(BUILDROOT_DIR)/output/host/bin/arm-linux-strip rootfs/lib/*
	$(BUILDROOT_DIR)/output/host/bin/genromfs -d rootfs -f $(BUILDROOT_DIR)/output/images/rootfs.romfs

# Receiver for swdpush (docs/RemoteUpdate.md): only runs during a transfer.
swdrecv:
	mkdir -p swdpush/build
	$(BUILDROOT_DIR)/output/host/bin/arm-linux-gcc -O2 -Wall -Wextra -o swdpush/build/swdrecv swdpush/swdrecv.c
	$(BUILDROOT_DIR)/output/host/bin/arm-linux-strip swdpush/build/swdrecv

# Copy files to the SD card through the ST-Link: make push FILES="cellphone/build/bin/lvglsim"
push:
	swdpush/swdpush.py $(FILES)

rootfs-ext2: swdrecv
	rm -rf rootfs-ext2
	mkdir rootfs-ext2
	mkdir -p rootfs-ext2/etc
	mkdir -p rootfs-ext2/bin
	mkdir -p rootfs-ext2/assets/photos
	cp cellphone/build/bin/lvglsim rootfs-ext2
	cp cellphone/build/bin/doomdrm rootfs-ext2           # Phase-B DOOM on DRM display (double-buffered)
	cp cellphone/build/bin/doomdrm-single rootfs-ext2    # single-buffer build for A/B comparison
	cp doomgeneric/doomgeneric/doom1.wad rootfs-ext2     # DOOM shareware IWAD
	cp $(BUILDROOT_DIR)/output/build/busybox-1.37.0/busybox rootfs-ext2/bin
	$(BUILDROOT_DIR)/output/host/bin/arm-linux-strip rootfs-ext2/bin/busybox
	ln -s busybox rootfs-ext2/bin/sh
	cp swdpush/build/swdrecv rootfs-ext2/bin
	cp cellphone/ts.conf rootfs-ext2/etc
	cp cellphone/pointercal rootfs-ext2/etc
	cp -a $(ASSETS_SRC)/thumbs rootfs-ext2/assets/photos/
	cp -a $(ASSETS_SRC)/view rootfs-ext2/assets/photos/
	mke2fs -t ext2 -d rootfs-ext2/ rootfs-ext2.img 32M -F

# Flash rootfs-ext2.img onto the SD card's rootfs partition (mmcblk0p1 on the
# board). SDCARD_DEV must be the PARTITION (e.g. /dev/sdb1), not the whole
# disk, and must be explicitly given -- there is no default, so a typo can't
# silently target the wrong device. Usage: make sdcard SDCARD_DEV=/dev/sdb1
sdcard: rootfs-ext2
	@if [ -z "$(SDCARD_DEV)" ]; then \
		echo "ERROR: set SDCARD_DEV to the SD card's rootfs partition, e.g. make sdcard SDCARD_DEV=/dev/sdb1"; \
		echo ""; \
		lsblk -o NAME,SIZE,TYPE,TRAN,RM,MOUNTPOINT; \
		exit 1; \
	fi
	@case "$(SDCARD_DEV)" in \
		/dev/sd[a-z][0-9]*|/dev/mmcblk[0-9]p[0-9]*) ;; \
		*) echo "ERROR: $(SDCARD_DEV) doesn't look like a partition (expected /dev/sdX<N> or /dev/mmcblkXpY). Refusing to dd onto what may be a whole disk."; exit 1 ;; \
	esac
	@test -e "$(SDCARD_DEV)" || { echo "ERROR: $(SDCARD_DEV) does not exist"; exit 1; }
	@ROOT_DISK=/dev/$$(lsblk -no PKNAME "$$(findmnt -no SOURCE /)" 2>/dev/null); \
	 TARGET_DISK=/dev/$$(lsblk -no PKNAME "$(SDCARD_DEV)" 2>/dev/null); \
	 if [ -n "$$TARGET_DISK" ] && [ "$$TARGET_DISK" = "$$ROOT_DISK" ]; then \
		echo "ERROR: $(SDCARD_DEV) is on $$TARGET_DISK, which also holds this machine's root filesystem. Refusing."; \
		exit 1; \
	 fi
	@echo "About to overwrite $(SDCARD_DEV) with rootfs-ext2.img. This is DESTRUCTIVE and cannot be undone."
	@lsblk "$(SDCARD_DEV)"
	@read -p "Type the device path again to confirm ($(SDCARD_DEV)): " confirm; \
	 if [ "$$confirm" != "$(SDCARD_DEV)" ]; then \
		echo "Confirmation did not match, aborting."; \
		exit 1; \
	 fi
	sudo dd if=rootfs-ext2.img of=$(SDCARD_DEV) bs=4M conv=fsync status=progress
	sync

build:
	make -C $(BUILDROOT_DIR) -j`nproc`
	make initromfs

linux-rebuild:
	make -C $(BUILDROOT_DIR) linux-rebuild -j`nproc`

linux-menuconfig:
	make -C $(BUILDROOT_DIR) linux-menuconfig

flash:
	$(BUILDROOT_DIR)/board/stmicroelectronics/stm32f429-disco/flash.sh $(BUILDROOT_DIR)/output stm32f429discovery

.PHONY: fetch defconfig build linux-rebuild flash cellphone cellphone-rebuild cellphone-patches doom doom-rebuild rootfs-ext2 sdcard swdrecv push
