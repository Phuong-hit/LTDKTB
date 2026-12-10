# sbpipe.ko           : driver dung
# sbpipe_nolock.ko    : bien the co y bo lock          (de kiem chung bo test)
# sbpipe_sleeplock.ko : bien the co y ngu khi giu lock (de kiem chung bo test)
obj-m := sbpipe.o sbpipe_nolock.o sbpipe_sleeplock.o
ccflags-y := -Wall

KDIR ?= /lib/modules/$(shell uname -r)/build
PWD  := $(shell pwd)

all:
	$(MAKE) -C $(KDIR) M=$(PWD) modules

clean:
	$(MAKE) -C $(KDIR) M=$(PWD) clean

.PHONY: all clean
