# Thiết kế kiểm thử driver sbpipe

Tài liệu này định nghĩa mã yêu cầu (trỏ tới đặc tả của đề bài) và toàn bộ test
case của bộ test. Mỗi test case có: mã số, yêu cầu được kiểm tra, điều kiện ban
đầu, các bước, kết quả mong đợi và tiêu chí đạt/không đạt kiểm tra được khách
quan (giá trị trả về, `errno`, nội dung dữ liệu, thời gian).

## 1. Mã yêu cầu

| Mã  | Nguồn trong đề | Nội dung |
|-----|----------------|----------|
| S1  | Cấu trúc 1 | Một module `sbpipe.ko`, biên dịch không cảnh báo |
| S2  | Cấu trúc 2 | `/dev/sbpipe0`, `/dev/sbpipe1` được tạo tự động (major động, cdev, class, device) |
| S3  | Cấu trúc 3 | Mỗi thiết bị có ring buffer riêng `capacity` byte (tham số module, mặc định 4096); không dùng chung trạng thái |
| S4  | Cấu trúc 4 | Thiết bị là stream: `lseek()` trả `ESPIPE` |
| R1  | Bảng, dòng 1 | `read()` có dữ liệu: trả tối đa số byte yêu cầu, byte cũ nhất trước, xóa khỏi buffer |
| R2  | Bảng, dòng 2 | `read()` buffer rỗng, còn tiến trình ghi mở: ngủ tới khi có dữ liệu |
| R3  | Bảng, dòng 3 | `read()` buffer rỗng, không còn tiến trình ghi: trả 0 (EOF) |
| R4  | Bảng, dòng 4 | `write()` còn chỗ: lưu nhiều byte nhất có thể, trả số byte đã lưu |
| R5  | Bảng, dòng 5 | `write()` buffer đầy: ngủ tới khi tiến trình đọc giải phóng chỗ |
| R6  | Bảng, dòng 6 | `write()` tối đa 64 byte: lưu toàn bộ một lần, không xen kẽ với tiến trình ghi khác |
| R7  | Bảng, dòng 7 | `O_NONBLOCK` mà lẽ ra phải ngủ: `-EAGAIN` |
| R8  | Bảng, dòng 8 | Đang ngủ thì nhận tín hiệu: `-ERESTARTSYS` |
| R9  | Bảng, dòng 9 | Con trỏ user không hợp lệ: `-EFAULT`, buffer không đổi |
| R10 | Bảng, dòng 10 | `poll()`: đọc được khi có dữ liệu, ghi được khi còn chỗ trống |
| R11 | Bảng, dòng 11 | `rmmod` khi còn file mở bị từ chối; đóng hết thì gỡ sạch |
| C1  | Tính đúng đắn 1 | Đọc/ghi đồng thời: mỗi byte ghi được đọc đúng một lần |
| C2  | Tính đúng đắn 2 | Không ngủ khi giữ spinlock; không ngủ khi giữ lock mà phía đánh thức cần |
| C3  | Tính đúng đắn 3 | `dmesg` không có oops, BUG, WARNING trong suốt quá trình test |

## 2. Quy ước chung

- Bộ test chạy bằng root trên máy ảo nhiều CPU, module nạp với `capacity` mặc
  định. `CAP` là giá trị đọc từ `/sys/module/sbpipe/parameters/capacity`.
- Trước mỗi test case, hai thiết bị được rút sạch dữ liệu và không còn phiên mở
  nào (khung test `tests/sbtest.h` tự làm việc này).
- "Đang ngủ" nghĩa là lời gọi chưa trả về sau `SB_BLOCK_MS` = 300 ms.
  "Thức dậy" nghĩa là lời gọi trả về trong `SB_WAKE_MS` = 3000 ms kể từ lúc điều
  kiện được thỏa mãn.
- Mỗi test case có giới hạn thời gian (mặc định 10 giây); quá giới hạn thì tính
  KHÔNG ĐẠT (nghi deadlock).
- "Mẫu(seed)" là dãy byte tạo bởi `sb_pattern_fill()`; kiểm tra bằng
  `sb_pattern_check()`.
- Phía user, `-ERESTARTSYS` của driver biểu hiện như sau: nếu handler tín hiệu
  cài không có `SA_RESTART` thì lời gọi trả `-1` với `errno = EINTR`; nếu có
  `SA_RESTART` thì kernel tự gọi lại và lời gọi tiếp tục ngủ.

## 3. Danh sách test case

### Nhóm `tests/t_module.sh` (shell)

**TC01 (S1, S2) – Nạp module tạo tự động hai thiết bị**
- Điều kiện ban đầu: module vừa được nạp bằng `insmod`, không chạy `mknod`.
- Bước: kiểm tra `/dev/sbpipe0`, `/dev/sbpipe1`; đọc major/minor của hai node;
  tìm dòng `sbpipe` trong `/proc/devices`; kiểm tra `/sys/class/sbpipe/`.
- Mong đợi: hai node là character device; cùng major và bằng major ghi trong
  `/proc/devices`; minor lần lượt 0 và 1; có `/sys/class/sbpipe/sbpipe0` và
  `/sys/class/sbpipe/sbpipe1`.
- Đạt khi mọi kiểm tra trên đều đúng.

**TC02 (S3) – Tham số `capacity`**
- Điều kiện ban đầu: module đang nạp với tham số mặc định, không có phiên mở.
- Bước: (a) đọc `/sys/module/sbpipe/parameters/capacity`; (b) gỡ module, nạp lại
  với `capacity=128`, đọc lại tham số và đo dung lượng thật bằng cách ghi từng
  byte tới khi buffer đầy (lời gọi ghi bị chặn, bị `timeout` kết thúc), rồi đếm
  số byte đọc lại được; (c) gỡ module, nạp với `capacity=10`; (d) nạp lại với
  tham số mặc định.
- Mong đợi: (a) 4096; (b) tham số là 128 và đọc lại được đúng 128 byte;
  (c) `insmod` thất bại và module không có trong `lsmod`; (d) nạp thành công.
- Đạt khi cả bốn bước đúng.

**TC19 (R11) – `rmmod` khi còn file mở**
- Điều kiện ban đầu: module đang nạp, không có phiên mở.
- Bước: mở giữ `/dev/sbpipe0`; chạy `rmmod sbpipe`; ghi rồi đọc lại vài byte qua
  phiên đang mở; đóng phiên; chạy `rmmod sbpipe`; kiểm tra các dấu vết; nạp lại
  module.
- Mong đợi: `rmmod` lần đầu thất bại (mã thoát khác 0) và module vẫn nạp, thiết
  bị vẫn hoạt động; `rmmod` lần hai thành công; sau đó không còn
  `/dev/sbpipe0`, `/dev/sbpipe1`, dòng `sbpipe` trong `/proc/devices`,
  `/sys/class/sbpipe`, `/sys/module/sbpipe`; nạp lại thành công.
- Đạt khi mọi kiểm tra trên đều đúng. Kết thúc test, module ở trạng thái đang
  nạp với tham số mặc định.

### Nhóm `tests/t_basic.c`

**TC03 (S3) – Hai thiết bị độc lập**
- Điều kiện ban đầu: hai thiết bị rỗng.
- Bước: mở cả hai với `O_RDWR|O_NONBLOCK`; ghi 100 byte Mẫu(1) vào sbpipe0;
  `read()` sbpipe1; `poll()` sbpipe1 với timeout 0; ghi 50 byte Mẫu(2) vào
  sbpipe1; đọc 4096 byte từ sbpipe0; đọc 4096 byte từ sbpipe1.
- Mong đợi: ghi trả 100; `read()` sbpipe1 trả -1/`EAGAIN`; `poll()` sbpipe1
  không có `POLLIN`; ghi trả 50; sbpipe0 trả đúng 100 byte Mẫu(1); sbpipe1 trả
  đúng 50 byte Mẫu(2).

**TC04 (S4) – `lseek()` trả `ESPIPE`**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: `lseek(fd, 0, SEEK_SET)`, `lseek(fd, 0, SEEK_CUR)`,
  `lseek(fd, 0, SEEK_END)`, `pread(fd, buf, 1, 0)`, `pwrite(fd, "x", 1, 0)`.
- Mong đợi: cả năm lời gọi trả -1 với `errno = ESPIPE`.

**TC05 (R1) – Đọc theo thứ tự FIFO, đọc một phần, xóa khỏi buffer**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: `write(fd, buf, 0)`; `read(fd, buf, 0)`; ghi `"ABCDEFGHIJ"`; đọc 4 byte;
  đọc 100 byte; đọc 1 byte.
- Mong đợi: hai lời gọi độ dài 0 trả 0; ghi trả 10; đọc lần một trả 4 byte
  `"ABCD"`; lần hai trả 6 byte `"EFGHIJ"`; lần ba trả -1/`EAGAIN` (dữ liệu đã
  bị xóa khỏi buffer).

**TC06 (R1) – Dữ liệu đúng khi ring buffer quay vòng**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: lặp 20 vòng, vòng thứ i: ghi `L = CAP*3/4 + 7` byte Mẫu(i), đọc lại L
  byte.
- Mong đợi: mọi lần ghi trả L, mọi lần đọc trả L byte đúng Mẫu(i) (vì L không
  chia hết CAP nên vị trí đầu/cuối quay vòng nhiều lần).

**TC09 (R4) – Ghi một phần khi không đủ chỗ**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: ghi `CAP + 1000` byte Mẫu(7); ghi 100 byte; đọc 200 byte; ghi 500 byte
  Mẫu(8); đọc hết bằng các lần đọc tới khi gặp `EAGAIN`.
- Mong đợi: lần ghi đầu trả đúng CAP; lần ghi 100 byte trả -1/`EAGAIN`; 200 byte
  đọc được là Mẫu(7)[0..200); lần ghi 500 byte trả 200; phần đọc hết dài đúng
  CAP byte, gồm Mẫu(7)[200..CAP) rồi tới Mẫu(8)[0..200).

### Nhóm `tests/t_blocking.c`

**TC07 (R2) – `read()` ngủ khi rỗng và thức dậy khi có dữ liệu**
- Điều kiện ban đầu: thiết bị rỗng; một phiên đọc `O_RDONLY` (blocking) và một
  phiên ghi `O_WRONLY`.
- Bước: gọi `read(fd_r, buf, 100)` trong thread riêng; chờ `SB_BLOCK_MS`; ghi
  `"HELLO"` vào phiên ghi; chờ `read()` trả về.
- Mong đợi: sau `SB_BLOCK_MS` `read()` vẫn đang ngủ; sau khi ghi, `read()` thức
  dậy, trả 5 và dữ liệu là `"HELLO"`.

**TC08 (R3) – EOF khi buffer rỗng và không còn tiến trình ghi**
- Điều kiện ban đầu: thiết bị rỗng, không có phiên ghi.
- Bước: (a) mở `O_RDONLY` (blocking), gọi `read()` trong thread riêng;
  (b) mở thêm phiên ghi `O_WRONLY`, gọi `read()` trong thread riêng, chờ
  `SB_BLOCK_MS`, đóng phiên ghi; (c) mở phiên ghi, ghi 3 byte `"xyz"`, đóng
  phiên ghi, đọc 100 byte hai lần.
- Mong đợi: (a) `read()` trả 0 trong 1000 ms (không ngủ); (b) `read()` đang ngủ
  sau `SB_BLOCK_MS`, và thức dậy trả 0 sau khi phiên ghi cuối đóng;
  (c) lần đọc một trả 3 byte `"xyz"`, lần hai trả 0.

**TC10 (R5) – `write()` ngủ khi đầy và thức dậy khi có chỗ**
- Điều kiện ban đầu: thiết bị rỗng; phiên ghi `O_WRONLY` (blocking), phiên đọc
  `O_RDONLY`.
- Bước: ghi đủ CAP byte Mẫu(3); gọi `write(fd_w, Mẫu(4), 100)` trong thread
  riêng; chờ `SB_BLOCK_MS`; đọc 10 byte; chờ `write()` trả về; đóng phiên ghi;
  đọc hết tới EOF.
- Mong đợi: `write()` đang ngủ sau `SB_BLOCK_MS`; 10 byte đọc được là
  Mẫu(3)[0..10); `write()` thức dậy và trả 10; phần đọc hết dài CAP byte gồm
  Mẫu(3)[10..CAP) rồi Mẫu(4)[0..10).

**TC11 (R6) – Ghi tối đa 64 byte là nguyên tử (một tiến trình ghi)**
- Điều kiện ban đầu: thiết bị rỗng; phiên ghi blocking `fd_w` (`O_WRONLY`),
  phiên ghi non-blocking `fd_wn` (`O_WRONLY|O_NONBLOCK`), phiên đọc
  non-blocking `fd_r` (`O_RDONLY|O_NONBLOCK`).
- Bước và mong đợi:
  1. Ghi `CAP - 10` byte Mẫu(5) qua `fd_w` (còn trống 10 byte).
  2. `write(fd_wn, 64 byte)` trả -1/`EAGAIN` (không được ghi một phần 10 byte).
  3. `write(fd_wn, "0123456789", 10)` trả 10 (buffer đầy).
  4. Đọc 30 byte: đúng Mẫu(5)[0..30) (còn trống 30 byte).
  5. Gọi `write(fd_w, Mẫu(6), 64)` trong thread riêng: sau `SB_BLOCK_MS` vẫn
     đang ngủ.
  6. Đọc 33 byte: đúng Mẫu(5)[30..63) (còn trống 63 byte); sau `SB_BLOCK_MS`
     `write()` vẫn đang ngủ.
  7. Đọc 1 byte: đúng Mẫu(5)[63]; `write()` thức dậy và trả 64.
  8. Đọc hết tới `EAGAIN`: đúng thứ tự Mẫu(5)[64..CAP-10), `"0123456789"`,
     Mẫu(6)[0..64); tổng CAP byte.

**TC21 (C2) – Tiến trình đang ngủ không giữ lock của thiết bị**
- Điều kiện ban đầu: thiết bị rỗng; `fd_r` (`O_RDONLY`, blocking), `fd_r2`
  (`O_RDONLY|O_NONBLOCK`), `fd_w` (`O_WRONLY|O_NONBLOCK`).
- Bước: (a) gọi `read(fd_r)` trong thread riêng và chờ `SB_BLOCK_MS`; trong lúc
  nó ngủ, gọi `poll(fd_w, POLLOUT, 0)`, `read(fd_r2)`, rồi `write(fd_w, "A", 1)`,
  đo thời gian từng lời gọi. (b) Ghi đầy buffer, gọi `write()` 64 byte qua một
  phiên ghi blocking trong thread riêng và chờ `SB_BLOCK_MS`; trong lúc nó ngủ,
  gọi `poll(fd_r2, POLLIN, 0)`, `write(fd_w, "B", 1)`, rồi `read(fd_r2, 100)`.
- Mong đợi: (a) `poll()` báo `POLLOUT`, `read(fd_r2)` trả -1/`EAGAIN`,
  `write()` trả 1, mỗi lời gọi xong trong 1000 ms, và `read(fd_r)` thức dậy
  nhận `"A"`; (b) `poll()` báo `POLLIN`, `write(fd_w)` trả -1/`EAGAIN`,
  `read(fd_r2)` trả 100 byte, mỗi lời gọi xong trong 1000 ms, và `write()` đang
  ngủ thức dậy trả 64.
- Không đạt nếu bất kỳ lời gọi nào bị treo (driver ngủ khi giữ lock).

### Nhóm `tests/t_nonblock_signal.c`

**TC13 (R7) – `O_NONBLOCK` trả `EAGAIN`**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: đọc 10 byte; ghi `CAP` byte; ghi 1 byte; ghi 100 byte; đọc 10 byte.
- Mong đợi: đọc khi rỗng trả -1/`EAGAIN`; ghi CAP byte trả CAP; ghi 1 byte và
  ghi 100 byte khi đầy đều trả -1/`EAGAIN`; đọc khi có dữ liệu trả 10 byte đúng
  mẫu; mỗi lời gọi trả về trong 500 ms.

**TC14 (R8) – `read()` đang ngủ nhận tín hiệu**
- Điều kiện ban đầu: thiết bị rỗng; phiên đọc blocking và một phiên ghi đang mở.
- Bước: (a) cài handler `SIGUSR1` không có `SA_RESTART`; gọi `read()` trong
  thread riêng; chờ `SB_BLOCK_MS`; gửi `SIGUSR1` tới đúng thread đó bằng
  `pthread_kill()`. (b) cài lại handler với `SA_RESTART`; gọi `read()` trong
  thread riêng; chờ `SB_BLOCK_MS`; gửi `SIGUSR1`; chờ `SB_BLOCK_MS`; ghi 4 byte
  `"DATA"`.
- Mong đợi: (a) `read()` trả -1/`EINTR`; sau đó ghi 3 byte rồi đọc lại vẫn đúng
  (thiết bị không bị hỏng trạng thái). (b) handler đã chạy (biến đếm tăng) nhưng
  `read()` vẫn đang ngủ sau `SB_BLOCK_MS` (kernel tự gọi lại vì driver trả
  `-ERESTARTSYS`); sau khi ghi, `read()` trả 4 byte `"DATA"`.

**TC15 (R8) – `write()` đang ngủ nhận tín hiệu**
- Điều kiện ban đầu: buffer được ghi đầy CAP byte Mẫu(9); phiên ghi blocking và
  phiên đọc non-blocking đang mở.
- Bước: (a) handler `SIGUSR1` không có `SA_RESTART`; gọi `write()` 64 byte trong
  thread riêng; chờ `SB_BLOCK_MS`; gửi `SIGUSR1`. (b) handler có `SA_RESTART`;
  gọi `write()` 64 byte Mẫu(10) trong thread riêng; chờ `SB_BLOCK_MS`; gửi
  `SIGUSR1`; chờ `SB_BLOCK_MS`; đọc 100 byte.
- Mong đợi: (a) `write()` trả -1/`EINTR`. (b) handler đã chạy nhưng `write()`
  vẫn đang ngủ; sau khi đọc 100 byte (đúng Mẫu(9)[0..100)), `write()` trả 64.
  Cuối cùng đọc hết: Mẫu(9)[100..CAP) rồi Mẫu(10)[0..64), không có byte nào của
  lần ghi bị ngắt ở bước (a).

### Nhóm `tests/t_efault_poll.c`

**TC16 (R9) – `read()` với con trỏ user không hợp lệ**
- Điều kiện ban đầu: thiết bị chứa đúng 10 byte `"HELLOWORLD"`, mở
  `O_RDWR|O_NONBLOCK`.
- Bước: `read(fd, sb_bad_ptr(), 10)`; `read(fd, sb_edge_ptr(4), 10)` (chỉ 4 byte
  đầu hợp lệ); `read(fd, buf, 100)`; `read(fd, buf, 1)`.
- Mong đợi: hai lời gọi đầu trả -1/`EFAULT`; lời gọi thứ ba trả đúng 10 byte
  `"HELLOWORLD"` (buffer không đổi, không mất byte nào); lời gọi thứ tư trả
  -1/`EAGAIN`.

**TC17 (R9) – `write()` với con trỏ user không hợp lệ**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước: `write(fd, sb_bad_ptr(), 10)`; `read(fd, buf, 10)`; ghi `"ABC"`;
  `write(fd, sb_edge_ptr(4), 10)`; `write(fd, sb_edge_ptr(4), 100)`;
  `read(fd, buf, 100)`; `read(fd, buf, 1)`.
- Mong đợi: lần ghi đầu trả -1/`EFAULT` và lần đọc ngay sau trả -1/`EAGAIN`
  (buffer vẫn rỗng); ghi `"ABC"` trả 3; hai lần ghi bằng con trỏ chỉ hợp lệ một
  phần đều trả -1/`EFAULT`; đọc 100 byte trả đúng 3 byte `"ABC"`; lần đọc cuối
  trả -1/`EAGAIN`.

**TC18 (R10) – `poll()`**
- Điều kiện ban đầu: thiết bị rỗng, mở `O_RDWR|O_NONBLOCK`.
- Bước và mong đợi (`poll()` với `events = POLLIN|POLLOUT`, timeout 0 trừ khi ghi
  khác):
  1. Rỗng: có `POLLOUT`, không có `POLLIN`.
  2. Sau khi ghi 1 byte: có cả `POLLIN` và `POLLOUT`.
  3. Sau khi ghi đầy (tổng CAP byte): có `POLLIN`, không có `POLLOUT`.
  4. Sau khi đọc 1 byte: có cả `POLLIN` và `POLLOUT`.
  5. Sau khi đọc hết: có `POLLOUT`, không có `POLLIN`.
  6. Rỗng, `events = POLLIN`, timeout 200 ms: `poll()` trả 0 sau khoảng 200 ms.
  7. Rỗng, `events = POLLIN`, timeout 3000 ms, một thread khác ghi 1 byte sau
     200 ms: `poll()` trả 1 với `POLLIN` trong khoảng 150–2500 ms.
  8. Đầy, `events = POLLOUT`, timeout 3000 ms, một thread khác đọc 10 byte sau
     200 ms: `poll()` trả 1 với `POLLOUT` trong khoảng 150–2500 ms.

### Nhóm `tests/stress.c`

**TC12 (R6, C1) – Bản ghi nguyên tử độ dài thay đổi, 4 luồng ghi và 1 luồng đọc**
- Điều kiện ban đầu: `/dev/sbpipe1` rỗng.
- Bước: 4 thread ghi, mỗi thread mở phiên `O_WRONLY` riêng và ghi liên tục các
  bản ghi dài ngẫu nhiên 8–64 byte bằng đúng một lời gọi `write()` cho mỗi bản
  ghi. Bản ghi tự kiểm chứng: byte 0 = độ dài, byte 1 = số hiệu thread ghi,
  byte 2–5 = số thứ tự (little-endian), phần còn lại = mẫu sinh từ (thread, số
  thứ tự), byte cuối = XOR của các byte trước. Một thread đọc với kích thước mỗi
  lần đọc ngẫu nhiên 1–300 byte, ghép thành luồng byte và tách lần lượt từng bản
  ghi. Chạy `min(10, STRESS_SECS)` giây; sau đó các thread ghi đóng phiên, thread
  đọc đọc tới EOF.
- Mong đợi: mọi `write()` trả đúng độ dài bản ghi; mọi bản ghi tách ra đều hợp
  lệ (độ dài 8–64, số hiệu thread 0–3, đúng mẫu, đúng XOR); với mỗi thread ghi,
  số thứ tự nhận được tăng liên tiếp từ 0, không thiếu, không lặp; không còn
  byte thừa khi gặp EOF; tổng số bản ghi đọc bằng tổng số bản ghi đã ghi.
- Đạt khi không có vi phạm nào. Khi không đạt, in vi phạm đầu tiên.

**TC20 (C1, R6) – Stress test 4 luồng ghi và 4 luồng đọc, ít nhất 60 giây**
- Điều kiện ban đầu: `/dev/sbpipe0` rỗng.
- Bước: 4 thread ghi và 4 thread đọc, mỗi thread một phiên mở riêng (blocking),
  chạy `STRESS_SECS` giây (mặc định 60). Mỗi `write()` ghi đúng một bản ghi 64
  byte: 4 byte nhận dạng `"SBP1"`, số hiệu thread ghi (u32), số thứ tự (u64), 44
  byte mẫu sinh từ (thread, số thứ tự), 4 byte tổng kiểm tra. Mỗi `read()` yêu
  cầu đúng 64 byte. Mỗi thread đọc kiểm tra bản ghi vừa nhận và đánh dấu (thread
  ghi, số thứ tự) vào một bitmap dùng chung bằng thao tác nguyên tử. Hết thời
  gian, các thread ghi đóng phiên; các thread đọc đọc tới EOF.
- Mong đợi: mọi `write()` trả 64; mọi `read()` trả đúng 64 (hoặc 0 khi EOF);
  mọi bản ghi đúng nhận dạng, đúng mẫu, đúng tổng kiểm tra (không bị trộn lẫn);
  không bản ghi nào được đánh dấu hai lần (không đọc hai lần); sau khi kết thúc,
  mọi số thứ tự từ 0 tới số bản ghi đã ghi của từng thread đều được đánh dấu
  (không mất); với mỗi cặp (thread đọc, thread ghi), số thứ tự nhận được tăng
  dần.
- Đạt khi không có vi phạm nào và tổng số bản ghi đọc bằng tổng số bản ghi ghi.
  Chương trình in số bản ghi của từng thread và tổng số byte đã truyền.

### Do `run_tests.sh` kiểm tra

**TC22 (C3) – Kernel log sạch**
- Điều kiện ban đầu: ghi một dòng đánh dấu vào kernel log trước khi nạp module.
- Bước: sau mỗi nhóm test, lọc phần kernel log mới xuất hiện kể từ dòng đánh dấu.
- Mong đợi: không có dòng nào khớp `BUG:`, `WARNING:`, `Oops`, `Call Trace:`,
  `scheduling while atomic`, `sleeping function called from invalid context`,
  cùng các cảnh báo debug khác (KASAN, UBSAN, lockdep, soft lockup, RCU stall).
- Đạt khi không có dòng nào khớp trong suốt lần chạy.

## 4. Kiểm chứng bộ test bằng driver lỗi cố ý

`run_bug_demo.sh` biên dịch hai bản driver lỗi (`make BUG=nolock` bỏ toàn bộ
lock; `make BUG=sleeplock` ngủ khi vẫn giữ lock) và chạy lại bộ test trên từng
bản. Bộ test đạt yêu cầu khi có ít nhất một test case KHÔNG ĐẠT trên mỗi bản
lỗi: bản `nolock` phải bị TC20/TC12 phát hiện (mất, lặp hoặc trộn byte), bản
`sleeplock` phải bị TC07/TC21 phát hiện (lời gọi treo, quá thời gian).

## 5. Bảng đối chiếu yêu cầu – test case

| Yêu cầu | Test case |
|---------|-----------|
| S1 | BUILD (trong `run_tests.sh`), TC01 |
| S2 | TC01 |
| S3 | TC02, TC03 |
| S4 | TC04 |
| R1 | TC05, TC06 |
| R2 | TC07 |
| R3 | TC08 |
| R4 | TC09, TC10 |
| R5 | TC10 |
| R6 | TC11, TC12, TC20 |
| R7 | TC13, TC11 (bước 2) |
| R8 | TC14, TC15 |
| R9 | TC16, TC17 |
| R10 | TC18 |
| R11 | TC19 |
| C1 | TC20, TC12 |
| C2 | TC21, TC07, TC10, TC22 |
| C3 | TC22 |
