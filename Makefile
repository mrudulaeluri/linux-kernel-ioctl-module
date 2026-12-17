obj-m += kmod.o
kmod-y += kmod-main.o kmod-ioctl.o

KDIR ?= /lib/modules/$(shell uname -r)/build

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

install:
	sudo rmmod kmod || true
	sudo insmod kmod.ko

remove:
	sudo rmmod kmod || true
