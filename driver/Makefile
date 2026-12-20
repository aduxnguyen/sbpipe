obj-m := sbpipe.o
KDIR ?= /lib/modules/$(shell uname -r)/build

# Bản driver lỗi cố ý, chỉ dùng để chứng minh bộ test bắt được lỗi:
#   make BUG=nolock     bỏ toàn bộ lock
#   make BUG=sleeplock  ngủ khi vẫn giữ lock
ifeq ($(BUG),nolock)
ccflags-y += -DSBPIPE_BUG_NOLOCK
endif
ifeq ($(BUG),sleeplock)
ccflags-y += -DSBPIPE_BUG_SLEEP_LOCKED
endif

# Dùng đúng tên trình biên dịch đã build kernel (ghi trong .config của kernel),
# nếu không Kbuild sẽ in cảnh báo "the compiler differs ..." dù cùng phiên bản.
KERNEL_CC := $(shell sed -n 's/^CONFIG_CC_VERSION_TEXT="\([^ ]*\) .*/\1/p' $(KDIR)/.config 2>/dev/null)
ifneq ($(KERNEL_CC),)
ifneq ($(shell command -v $(KERNEL_CC) 2>/dev/null),)
KBUILD_CC_ARG := CC=$(KERNEL_CC)
endif
endif

all:
	$(MAKE) -C $(KDIR) M=$(CURDIR) $(KBUILD_CC_ARG) modules

clean:
	$(MAKE) -C $(KDIR) M=$(CURDIR) clean

.PHONY: all clean
