ifneq ($(KERNELRELEASE),)
obj-m := bh1750_course.o
else
KDIR ?= /lib/modules/$(shell uname -r)/build
CC ?= cc
DTC ?= dtc
CFLAGS ?= -O2
OVERLAYS := overlay/bh1750-j12-23.dtbo overlay/bh1750-j12-5c.dtbo

.PHONY: all module overlays clean
all: module bh1750_read overlays

module:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" modules

bh1750_read: bh1750_read.c
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -Wall -Wextra -Wpedantic $(LDFLAGS) -o $@ $< $(LDLIBS)

overlays: $(OVERLAYS)

overlay/%.dtbo: overlay/%.dts
	$(DTC) -@ -I dts -O dtb -o $@ $<

clean:
	$(MAKE) -C "$(KDIR)" M="$(CURDIR)" clean
	$(RM) bh1750_read $(OVERLAYS)
endif
