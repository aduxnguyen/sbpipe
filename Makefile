# Biên dịch driver và bộ test. Chạy trong máy ảo Ubuntu (xem README.md).
#   make                 driver + test
#   make BUG=nolock      driver lỗi cố ý (bỏ lock) + test
#   make BUG=sleeplock   driver lỗi cố ý (ngủ khi giữ lock) + test
#   make clean

all: driver tests

driver:
	$(MAKE) -C driver BUG=$(BUG)

tests:
	$(MAKE) -k -C tests

clean:
	$(MAKE) -C driver clean
	$(MAKE) -C tests clean

.PHONY: all driver tests clean
