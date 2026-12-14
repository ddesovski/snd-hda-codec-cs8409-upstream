# Directory of this Makefile (valid both from CLI and when kbuild includes it)
SRC_DIR := $(patsubst %/,%,$(dir $(abspath $(lastword $(MAKEFILE_LIST)))))

# Single source of truth for driver/DKMS version
PKG_NAME := snd-hda-codec-cs8409
PKG_VER := $(shell sed -n 's/^PACKAGE_VERSION="\(.*\)"/\1/p' $(SRC_DIR)/dkms.conf)

snd-hda-codec-cs8409-objs := cs8409.o cs8409-tables.o cs8409-apple.o cs8409-apple-i2c.o cs8409-apple-hw.o
obj-m += snd-hda-codec-cs8409.o

ccflags-y += -I$(SRC_DIR)/compat

KVER ?= $(shell uname -r)
KDIR := /lib/modules/$(KVER)

DKMS_SRC := /usr/src/$(PKG_NAME)-$(PKG_VER)
DKMS_FILES := cs8409.c cs8409.h cs8409-tables.c cs8409-apple.c cs8409-apple.h cs8409-apple-i2c.c cs8409-apple-hw.c Makefile dkms.conf

.PHONY: all clean install verify-abi dkms-build dkms-install dkms-uninstall dkms-remove

all:
	$(MAKE) -C $(KDIR)/build M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR)/build M=$(CURDIR) clean

verify-abi:
	python3 $(SRC_DIR)/scripts/verify-abi.py --kver $(KVER) $(CURDIR)/snd-hda-codec-cs8409.ko

dkms-build: all
	python3 $(SRC_DIR)/scripts/verify-abi.py --kver $(KVER) --allow-missing-btf $(CURDIR)/snd-hda-codec-cs8409.ko

install:
	mkdir -p $(KDIR)/updates/
	cp snd-hda-codec-cs8409.ko $(KDIR)/updates/
	depmod -a $(KVER)

dkms-install:
	@case "$(PKG_VER)" in \
		""|*[!0-9A-Za-z._-]*) echo "Invalid PACKAGE_VERSION in dkms.conf: '$(PKG_VER)'" >&2; exit 1 ;; \
	esac
	for v in $$(dkms status -m $(PKG_NAME) | sed -n 's|^$(PKG_NAME)/\([^,:]*\).*|\1|p' | sort -u); do \
		case "$$v" in ""|*[!0-9A-Za-z._-]*) continue ;; esac; \
		dkms remove -m $(PKG_NAME) -v "$$v" --all; \
		rm -rf "/usr/src/$(PKG_NAME)-$$v"; \
	done
	rm -f "$(KDIR)/updates/snd-hda-codec-cs8409.ko"
	rm -rf "$(DKMS_SRC)"
	mkdir -p "$(DKMS_SRC)"
	cp $(DKMS_FILES) "$(DKMS_SRC)/"
	cp -r "$(SRC_DIR)/compat" "$(DKMS_SRC)/"
	cp -r "$(SRC_DIR)/scripts" "$(DKMS_SRC)/"
	chown -R root:root "$(DKMS_SRC)"
	chmod -R u=rwX,go=rX "$(DKMS_SRC)"
	dkms add -m $(PKG_NAME) -v "$(PKG_VER)"
	dkms build -m $(PKG_NAME) -v "$(PKG_VER)" -k "$(KVER)"
	dkms install -m $(PKG_NAME) -v "$(PKG_VER)" -k "$(KVER)"

dkms-uninstall:
	for v in $$(dkms status -m $(PKG_NAME) | sed -n 's|^$(PKG_NAME)/\([^,:]*\).*|\1|p' | sort -u); do \
		case "$$v" in ""|*[!0-9A-Za-z._-]*) continue ;; esac; \
		dkms remove -m $(PKG_NAME) -v "$$v" --all || true; \
		rm -rf "/usr/src/$(PKG_NAME)-$$v"; \
	done
	@case "$(PKG_VER)" in ""|*[!0-9A-Za-z._-]*) ;; *) rm -rf "$(DKMS_SRC)" ;; esac

dkms-remove: dkms-uninstall
