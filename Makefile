# SPDX-License-Identifier: GPL-2.0-only
BOARD ?= arm64
ifeq ($(BOARD),arm64)
arch := arm64
cpu := aarch64
else ifeq ($(BOARD),riscv64)
arch := riscv
cpu := riscv64
else
$(error BOARD must be arm64 or riscv64)
endif

cross := $(cpu)-linux-gnu-
out := build/$(BOARD)
kbuild := ARCH=$(arch) CROSS_COMPILE=$(cross)
tools := $(cross)gcc $(cross)ld $(cross)objcopy qemu-system-$(cpu) dtc cpp \
	fdtoverlay cpio curl dpkg-deb pahole python3 sha256sum
.DEFAULT_GOAL := test
.PHONY: test matrix modules debug doctor clean distclean

matrix:
	$(MAKE) test BOARD=arm64
	$(MAKE) test BOARD=riscv64

doctor:
	@for tool in $(tools); do command -v "$$tool" >/dev/null || { \
		echo "Missing $$tool (see host-packages)" >&2; exit 1; }; done
	@test "$$(uname -m)" = x86_64 || { echo "Debian kbuild requires amd64"; exit 1; }

clean:
	rm -rf build/arm64 build/riscv64

distclean: clean
	rm -rf build/cache

# Kbuild rejects whitespace in absolute paths. Stage just the source inputs.
ifneq ($(words $(CURDIR)),1)
test modules debug: doctor
	+@set -eu; work=$$(mktemp -d /tmp/virt-bsp.XXXXXXXX); \
	trap 'rm -rf "$$work"' EXIT; \
	cp -r Makefile drivers prepare.sh packages.lock debug.config init check.c board.dtso boot.py "$$work"; \
	mkdir -p build/cache $(out) "$$work/build"; \
	ln -s "$$PWD/build/cache" "$$work/build/cache"; \
	rc=0; $(MAKE) -C "$$work" $@ || rc=$$?; \
	for f in serial.log modules debug-modules; do \
		if test -e "$$work/$(out)/$$f"; then cp -r "$$work/$(out)/$$f" $(out)/; fi; \
	done; exit $$rc
else
$(out)/.ready: packages.lock prepare.sh | doctor
	sh prepare.sh $(BOARD)

$(out)/check: check.c | $(out)/.ready
	$(cross)gcc $(GUEST_CFLAGS) -std=gnu11 -Wall -Wextra -Werror -O2 -static -s $< -o $@

define build_modules
	mkdir -p $(out)/$(1)
	@for f in drivers/*; do cmp -s "$$f" "$(out)/$(1)/$$(basename "$$f")" || cp "$$f" $(out)/$(1)/; done
	$(MAKE) -C $(2) $(kbuild) M=$(CURDIR)/$(out)/$(1) W=1 modules
endef

modules: $(out)/.ready
	$(call build_modules,modules,$(out)/usr/src/linux-headers-*-$(BOARD))

test: modules $(out)/check
	python3 boot.py $(BOARD)

debug: $(out)/check
	@test "$(BOARD)" = arm64 || { echo 'Debug kernel requires BOARD=arm64'; exit 1; }
	test -f /usr/src/linux-source-6.12.tar.xz
	mkdir -p $(out)/linux
	test -f $(out)/linux/.extracted || { \
		tar -xf /usr/src/linux-source-6.12.tar.xz -C $(out)/linux --strip-components=1 && \
		touch $(out)/linux/.extracted; }
	$(MAKE) -C $(out)/linux $(kbuild) KCONFIG_ALLCONFIG=$(CURDIR)/debug.config alldefconfig
	@grep '^CONFIG_.*=y' debug.config | while read -r opt; do \
		grep -Fxq "$$opt" $(out)/linux/.config || { echo "Missing $$opt"; exit 1; }; done
	$(MAKE) -C $(out)/linux $(kbuild) Image modules
	$(call build_modules,debug-modules,$(out)/linux)
	python3 boot.py arm64 --debug
endif
