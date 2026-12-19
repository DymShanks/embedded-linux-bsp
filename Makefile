BOARD ?= arm64
ifeq ($(BOARD),arm64)
arch := arm64
cross := aarch64-linux-gnu-
else ifeq ($(BOARD),riscv64)
arch := riscv
cross := riscv64-linux-gnu-
else
$(error BOARD must be arm64 or riscv64)
endif

out := $(CURDIR)/build/$(BOARD)
.PHONY: test matrix modules
test: modules
	$(cross)gcc $(GUEST_CFLAGS) -std=gnu11 -Wall -Wextra -Werror -O2 -static -s check.c -o $(out)/check
	python3 boot.py $(BOARD)

matrix:
	$(MAKE) test BOARD=arm64
	$(MAKE) test BOARD=riscv64

$(out)/.ready: packages.lock prepare.sh
	sh prepare.sh $(BOARD)

modules: $(out)/.ready
	mkdir -p $(out)/modules
	cp drivers/* $(out)/modules/
	$(MAKE) -C $(out)/usr/src/linux-headers-*-$(BOARD) ARCH=$(arch) \
		CROSS_COMPILE=$(cross) M=$(out)/modules W=1 modules
