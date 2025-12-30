obj-m += macsmc_peek.o

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

MODNAME := macsmc_peek
MODFILE := $(MODNAME).ko
MODDIR  := /lib/modules/$(shell uname -r)/extra
LOADCFG := /etc/modules-load.d/$(MODNAME).conf

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

install: all
	sudo mkdir -p $(MODDIR)
	sudo install -m 0644 $(MODFILE) $(MODDIR)/
	sudo depmod -a
	@echo "$(MODNAME)" | sudo tee $(LOADCFG) >/dev/null
	@echo "Installed $(MODFILE) to $(MODDIR) and enabled autoload via $(LOADCFG)"
	@echo "Load now with: sudo modprobe $(MODNAME)"

uninstall:
	-sudo modprobe -r $(MODNAME)
	-sudo rm -f $(MODDIR)/$(MODFILE)
	-sudo rm -f $(LOADCFG)
	sudo depmod -a
	@echo "Uninstalled $(MODNAME)"
