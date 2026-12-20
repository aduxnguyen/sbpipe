# sbpipe

## 1. Giới thiệu

`sbpipe` là kernel module Linux cài đặt character device hoạt động như một pipe (luồng dữ liệu FIFO trong bộ nhớ).

- **Thiết bị**: khi nạp module, driver đăng ký major động và tạo tự động hai thiết bị độc lập `/dev/sbpipe0` (minor 0) và `/dev/sbpipe1` (minor 1). Hai thiết bị không dùng chung trạng thái hay bộ đệm.
- **Tham số module `capacity`**: dung lượng ring buffer (tính bằng byte) của mỗi thiết bị. Giá trị mặc định là `4096`, hợp lệ trong khoảng từ `64` đến `16777216` (16 MiB), chỉ đọc tại `/sys/module/sbpipe/parameters/capacity`.
- **Hành vi chính**:
  - `read()`: đọc tối đa số byte yêu cầu theo thứ tự FIFO (byte cũ nhất trước) và xóa khỏi buffer. Khi buffer rỗng và còn phiên mở có quyền ghi, tiến trình đọc ngủ tới khi có dữ liệu; khi không còn phiên mở nào có quyền ghi, `read()` trả về `0` (EOF).
  - `write()`: khi còn chỗ trống, lưu nhiều byte nhất có thể và trả về số byte đã lưu. Khi buffer không đủ chỗ, tiến trình ghi ngủ tới khi tiến trình đọc giải phóng chỗ.
  - Ghi nguyên tử: mọi lời gọi `write()` có độ dài tối đa 64 byte (`len <= 64`) sẽ chờ đủ chỗ cho toàn bộ dữ liệu và ghi trọn vẹn trong một lần giữ khóa, không xen kẽ với tiến trình ghi khác.
  - `O_NONBLOCK`: các lời gọi `read()` hoặc `write()` lẽ ra phải ngủ sẽ trả về ngay với `-EAGAIN`.
  - Tín hiệu khi đang ngủ: lời gọi đang ngủ bị ngắt bởi tín hiệu sẽ trả về `-ERESTARTSYS` (phía user nhận `EINTR` nếu không cài `SA_RESTART`, hoặc được kernel tự gọi lại nếu có `SA_RESTART`).
  - Con trỏ user không hợp lệ: `read()` và `write()` trả về `-EFAULT` và giữ nguyên dữ liệu trong buffer.
  - `poll()`: báo sẵn sàng đọc (`EPOLLIN | EPOLLRDNORM`) khi buffer có dữ liệu và sẵn sàng ghi (`EPOLLOUT | EPOLLWRNORM`) khi còn chỗ trống.
  - `lseek()`: thiết bị là luồng tuần tự (`stream_open()`), nên `lseek()`, `pread()` và `pwrite()` trả về `ESPIPE`.
  - Đồng bộ hóa: mỗi thiết bị dùng một `mutex` và hai hàng đợi chờ (`read_wq`, `write_wq`), luôn nhả `mutex` trước khi ngủ và không dùng spinlock.

## 2. Cấu trúc thư mục

```text
sbpipe/
├── Makefile                  # Biên dịch driver và toàn bộ bộ test
├── README.md                 # Tài liệu hướng dẫn biên dịch và chạy
├── run_tests.sh              # Script biên dịch, nạp driver và chạy toàn bộ bộ test
├── run_bug_demo.sh           # Script kiểm chứng bộ test bằng hai bản driver lỗi cố ý
├── docs/
│   └── test-plan.md          # Đặc tả yêu cầu và chi tiết 22 test case (TC01–TC22)
├── driver/
│   ├── Makefile              # Kbuild Makefile biên dịch module sbpipe.ko
│   └── sbpipe.c              # Mã nguồn kernel module driver sbpipe
├── tests/
│   ├── Makefile              # Biên dịch các chương trình test C vào tests/bin/
│   ├── sbtest.h              # Khung test dùng chung (tiến trình con, timeout, mẫu kiểm chứng)
│   ├── t_basic.c             # Test độc lập hai thiết bị, lseek, FIFO, quay vòng, ghi một phần
│   ├── t_blocking.c          # Test ngủ/thức dậy, EOF, ghi nguyên tử <= 64 byte, không giữ lock khi ngủ
│   ├── t_nonblock_signal.c   # Test O_NONBLOCK và xử lý tín hiệu khi đang ngủ
│   ├── t_efault_poll.c       # Test con trỏ user không hợp lệ (-EFAULT) và poll()
│   ├── stress.c              # Test đa luồng: bản ghi 8–64 byte (TC12) và stress 4G/4Đ (TC20)
│   ├── t_module.sh           # Test nạp/gỡ module, tạo node thiết bị, capacity và rmmod khi đang mở
│   └── bin/                  # Thư mục chứa tệp thực thi test sau khi biên dịch
└── logs/
    └── latest/               # Thư mục lưu log lần chạy bộ test gần nhất
```

## 3. Nền tảng

Môi trường phát triển và kiểm thử:

- Máy ảo Ubuntu 26.04 x86-64
- Kernel: `7.0.0-44-generic`
- CPU: 4 CPU (không kiểm thử trên máy một CPU; `run_tests.sh` yêu cầu ít nhất 2 CPU)
- Trình biên dịch: `gcc` 15.2

Cài đặt các gói cần thiết (`build-essential`, `linux-headers` của kernel đang chạy và `pahole`):

```bash
sudo apt update
sudo apt install -y build-essential linux-headers-$(uname -r) pahole
```

## 4. Biên dịch

Chạy lệnh sau tại thư mục gốc của repo để biên dịch cả driver và bộ test:

```bash
make
```

Kết quả sau khi biên dịch:

- Kernel module: `driver/sbpipe.ko`
- Các chương trình test người dùng: `tests/bin/` (`t_basic`, `t_blocking`, `t_nonblock_signal`, `t_efault_poll`, `stress`)

Để xóa các tệp đã biên dịch:

```bash
make clean
```

## 5. Nạp, dùng thử và gỡ module

Nạp module với dung lượng mặc định (`capacity=4096`):

```bash
sudo insmod driver/sbpipe.ko
```

Hoặc nạp với dung lượng ring buffer tùy chỉnh, ví dụ 8192 byte:

```bash
sudo insmod driver/sbpipe.ko capacity=8192
```

Kiểm tra hai node thiết bị đã được tạo và xem thông báo trong kernel log:

```bash
ls -l /dev/sbpipe*
dmesg | tail -n 5
```

Dùng thử bằng hai terminal với `echo` và `cat`:

- Terminal 1 (ghi dữ liệu vào `/dev/sbpipe0`):

```bash
sudo sh -c 'echo "xin chao sbpipe" > /dev/sbpipe0'
```

- Terminal 2 (đọc dữ liệu từ `/dev/sbpipe0`):

```bash
sudo cat /dev/sbpipe0
```

`cat` sẽ in dòng `xin chao sbpipe` rồi kết thúc (EOF) vì không còn tiến trình ghi nào đang mở thiết bị.

Sau khi đã đóng mọi tiến trình đang sử dụng thiết bị, gỡ module bằng lệnh:

```bash
sudo rmmod sbpipe
```

## 6. Chạy bộ test

Chạy toàn bộ bộ test bằng quyền root thông qua `bash` (cần gọi qua `bash` vì tệp tải lên từ Windows có thể không còn quyền thực thi):

```bash
sudo bash run_tests.sh
```

- Thời gian chạy toàn bộ bộ test khoảng 2 phút với thời lượng stress test mặc định `STRESS_SECS=60` (60 giây).
- Có thể thay đổi thời lượng stress test bằng biến môi trường `STRESS_SECS`, ví dụ chạy nhanh 10 giây khi phát triển:

```bash
sudo STRESS_SECS=10 bash run_tests.sh
```

- **Mã thoát**: trả về `0` khi biên dịch không cảnh báo và mọi test case (`TC01`–`TC22`) đều đạt; trả về khác `0` nếu có bất kỳ lỗi hoặc test case nào không đạt.
- **Vị trí log**: kết quả mỗi lần chạy được lưu trong `logs/latest/` (có thể đổi qua biến `LOGDIR`), gồm:
  - `logs/latest/test.log`: toàn bộ kết quả chạy và tổng kết các test case.
  - `logs/latest/dmesg.log`: kernel log thu thập trong suốt quá trình chạy test.
  - `logs/latest/build.log`: log biên dịch driver và bộ test.
  - `logs/latest/env.txt`: thông tin kernel, số CPU, phiên bản gcc và `modinfo`.

## 7. Kiểm chứng bộ test bằng driver lỗi cố ý

Để kiểm chứng bộ test có khả năng phát hiện lỗi đồng bộ hóa thực tế, chạy:

```bash
sudo bash run_bug_demo.sh
```

Script biên dịch và chạy lại bộ test trên hai bản driver cài sẵn lỗi, sau đó biên dịch khôi phục bản driver đúng:

- `BUG=nolock`: biên dịch với `-DSBPIPE_BUG_NOLOCK`, bỏ toàn bộ khóa `mutex` bảo vệ ring buffer; kiểm chứng các test đa luồng (`TC12`, `TC20`) phát hiện được race condition (mất, lặp hoặc trộn dữ liệu).
- `BUG=sleeplock`: biên dịch với `-DSBPIPE_BUG_SLEEP_LOCKED`, khiến `sbpipe_read()` ngủ chờ dữ liệu khi vẫn giữ `mutex` mà tiến trình ghi cần; kiểm chứng các test blocking/locking (`TC07`, `TC21`) phát hiện được deadlock.

Script trả về mã thoát `0` khi bộ test phát hiện được lỗi ở cả hai bản. Log của từng bản được lưu tại `logs/bug-nolock/` và `logs/bug-sleeplock/`.

## 8. Bảng tóm tắt các test case

Chi tiết điều kiện ban đầu, các bước thực hiện và tiêu chí đạt của từng test case xem tại [docs/test-plan.md](docs/test-plan.md).

| Mã số | Yêu cầu | Mô tả |
|-------|---------|-------|
| TC01 | S1, S2 | Nạp module tạo tự động `/dev/sbpipe0` và `/dev/sbpipe1` đúng major/minor |
| TC02 | S3 | Kiểm tra tham số `capacity` (mặc định 4096, hợp lệ 128, từ chối 10) |
| TC03 | S3 | Hai thiết bị `/dev/sbpipe0` và `/dev/sbpipe1` hoạt động độc lập |
| TC04 | S4 | `lseek()`, `pread()`, `pwrite()` trả về `-1` với `errno = ESPIPE` |
| TC05 | R1 | Đọc theo thứ tự FIFO, đọc một phần, xóa dữ liệu đã đọc khỏi buffer |
| TC06 | R1 | Bảo toàn dữ liệu khi ring buffer quay vòng nhiều lần |
| TC07 | R2 | `read()` ngủ khi buffer rỗng và thức dậy khi có dữ liệu |
| TC08 | R3 | `read()` trả `0` (EOF) khi buffer rỗng và không còn tiến trình ghi |
| TC09 | R4 | `write()` ghi một phần khi không đủ chỗ và trả về số byte đã lưu |
| TC10 | R5 | `write()` ngủ khi buffer đầy và thức dậy khi tiến trình đọc giải phóng chỗ |
| TC11 | R6 | Ghi tối đa 64 byte là nguyên tử (một tiến trình ghi) |
| TC12 | R6, C1 | Bản ghi nguyên tử độ dài 8–64 byte với 4 luồng ghi và 1 luồng đọc |
| TC13 | R7 | Chế độ `O_NONBLOCK` trả `-1` với `errno = EAGAIN` thay vì ngủ |
| TC14 | R8 | `read()` đang ngủ nhận tín hiệu (`EINTR` hoặc tự gọi lại với `SA_RESTART`) |
| TC15 | R8 | `write()` đang ngủ nhận tín hiệu (`EINTR` hoặc tự gọi lại với `SA_RESTART`) |
| TC16 | R9 | `read()` với con trỏ user không hợp lệ trả `-EFAULT`, buffer không đổi |
| TC17 | R9 | `write()` với con trỏ user không hợp lệ trả `-EFAULT`, buffer không đổi |
| TC18 | R10 | `poll()` báo `POLLIN`/`POLLOUT` đúng trạng thái và thức dậy khi thay đổi |
| TC19 | R11 | `rmmod` bị từ chối khi còn file mở và gỡ sạch sau khi đóng hết |
| TC20 | C1, R6 | Stress test 4 luồng ghi và 4 luồng đọc bản ghi 64 byte (mặc định 60 giây) |
| TC21 | C2 | Tiến trình đang ngủ không giữ lock của thiết bị |
| TC22 | C3 | Kernel log (`dmesg`) không có oops, BUG, WARNING trong suốt quá trình test |
