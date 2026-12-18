# 外部内核模块 Makefile
# 用法： make            （编译 keypad_drv.ko）
#        make app        （用 arm-linux-gcc 编用户态测试程序）
#        make clean
#
# KDIR 指向编译过的内核源码树（要和板子内核 3.0.8-FriendlyARM 一致）

KDIR ?= /home/lab/kbuild/linux-3.0.8
ARCH ?= arm
CROSS_COMPILE ?= arm-linux-

obj-m := keypad_drv.o

all:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(PWD) modules

app:
	$(CROSS_COMPILE)gcc -static -o test_keypad test_keypad.c

clean:
	$(MAKE) -C $(KDIR) ARCH=$(ARCH) CROSS_COMPILE=$(CROSS_COMPILE) M=$(PWD) clean
	rm -f test_keypad
