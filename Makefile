# SPDX-License-Identifier: GPL-2.0-only

M ?= $(CURDIR)
KERNEL_SRC ?= /lib/modules/$(shell uname -r)/build

KBUILD_OPTIONS += KCFLAGS=-D__ANDROID_COMMON_KERNEL__

all: modules

modules:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) modules $(KBUILD_OPTIONS)

modules_install:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) modules_install $(KBUILD_OPTIONS)

%:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) $@ $(KBUILD_OPTIONS)

clean:
	$(MAKE) -C $(KERNEL_SRC) M=$(M) clean
