#!/bin/bash
# run_tests.sh - biên dịch, nạp driver sbpipe và chạy toàn bộ bộ test.
#
# Mã thoát: 0 khi mọi test case đều đạt, khác 0 nếu có test case không đạt.
#
#   sudo ./run_tests.sh                    chạy đầy đủ (stress test 60 giây)
#   sudo STRESS_SECS=10 ./run_tests.sh     rút ngắn stress test khi phát triển
#   sudo BUG=nolock ./run_tests.sh         chạy trên bản driver lỗi cố ý
#
# Log của lần chạy được lưu trong logs/latest/ (hoặc $LOGDIR):
#   test.log   toàn bộ kết quả chương trình test
#   dmesg.log  kernel log trong suốt quá trình test
#   build.log  kết quả biên dịch
#   env.txt    thông tin nền tảng

set -u
cd "$(dirname "$0")" || exit 2
ROOT=$PWD
export STRESS_SECS=${STRESS_SECS:-60}
BUG=${BUG:-}
LOGDIR=${LOGDIR:-$ROOT/logs/latest}
export SBPIPE_KO=$ROOT/driver/sbpipe.ko

# Mọi test case bắt buộc phải có kết quả; thiếu test case nào thì tính không đạt.
EXPECTED_TCS="TC01 TC02 TC03 TC04 TC05 TC06 TC07 TC08 TC09 TC10 TC11 TC12 TC13
TC14 TC15 TC16 TC17 TC18 TC19 TC20 TC21 TC22"

# Dòng kernel log bị coi là lỗi (oops, BUG, WARNING và các cảnh báo debug).
BAD_DMESG='BUG:|kernel BUG|WARNING:|Oops|Call Trace:|scheduling while atomic|sleeping function called from invalid context|general protection fault|[Uu]nable to handle|KASAN|UBSAN|possible (circular|recursive) locking|INFO: task .* blocked|soft lockup|rcu.*stall'

if [ "$(id -u)" -ne 0 ]; then
	echo "Phai chay bang quyen root: sudo ./run_tests.sh" >&2
	exit 2
fi

mkdir -p "$LOGDIR"
rm -f "$LOGDIR"/test.log "$LOGDIR"/dmesg.log "$LOGDIR"/build.log "$LOGDIR"/env.txt

RUN_ID="sbpipe-test-$$-$(date +%s)"
DMESG_SEEN=0
DMESG_BAD=0

# Kernel log kể từ dòng đánh dấu của lần chạy này.
run_dmesg() {
	dmesg | sed -n "/$RUN_ID BEGIN/,\$p"
}

# Kiểm tra phần kernel log mới xuất hiện kể từ lần kiểm tra trước.
check_dmesg() {
	local new
	new=$(run_dmesg | tail -n +"$((DMESG_SEEN + 1))")
	DMESG_SEEN=$(run_dmesg | wc -l)
	if echo "$new" | grep -Eq "$BAD_DMESG"; then
		DMESG_BAD=1
		echo "[FAIL] TC22 (C3) kernel log co loi/canh bao sau nhom $1:"
		echo "$new" | grep -E "$BAD_DMESG" | sed 's/^/    /'
	fi
}

# Chạy một nhóm test: run_suite <tên> <giới hạn giây> <lệnh...>
run_suite() {
	local name=$1 limit=$2 rc
	shift 2
	echo
	echo "--- $name ---"
	if [ ! -e "$1" ] && [ ! -e "${2:-}" ]; then
		echo "[FAIL] SUITE $name: khong tim thay chuong trinh test"
		return
	fi
	timeout --signal=KILL "$limit" "$@"
	rc=$?
	if [ "$rc" -ne 0 ] && [ "$rc" -ne 1 ]; then
		echo "[FAIL] SUITE $name: ket thuc bat thuong (ma thoat $rc)"
	fi
	# Không để tiến trình test nào sót lại giữ thiết bị (ví dụ khi driver bị deadlock).
	pkill -KILL -f '^tests/bin/' 2>/dev/null
	check_dmesg "$name"
}

unload_module() {
	if lsmod | grep -q '^sbpipe '; then
		rmmod sbpipe
	fi
}

main() {
	echo "=== sbpipe: chay bo test luc $(date '+%Y-%m-%d %H:%M:%S') ==="
	echo "kernel=$(uname -r) cpus=$(nproc) gcc=$(gcc -dumpfullversion)" \
	     "STRESS_SECS=$STRESS_SECS BUG=${BUG:-none}"
	{
		uname -a
		echo "cpus: $(nproc)"
		gcc --version | head -1
	} > "$LOGDIR/env.txt"

	if [ "$(nproc)" -lt 2 ]; then
		echo "[FAIL] ENV may chi co 1 CPU: khong duoc kiem thu tren may mot CPU"
	fi

	echo
	echo "--- build ---"
	if ! make -C "$ROOT" BUG="$BUG" > "$LOGDIR/build.log" 2>&1; then
		cat "$LOGDIR/build.log"
		echo "[FAIL] BUILD bien dich that bai"
		return 1
	fi
	if grep -qi 'warning' "$LOGDIR/build.log"; then
		grep -i 'warning' "$LOGDIR/build.log" | sed 's/^/    /'
		echo "[FAIL] BUILD bien dich co canh bao"
	else
		echo "[PASS] BUILD bien dich driver va bo test khong co canh bao"
	fi

	if ! unload_module; then
		echo "[FAIL] ENV khong go duoc module sbpipe dang nap"
		return 1
	fi
	echo "$RUN_ID BEGIN" > /dev/kmsg
	if ! insmod "$SBPIPE_KO"; then
		echo "[FAIL] ENV insmod sbpipe.ko that bai"
		return 1
	fi
	modinfo "$SBPIPE_KO" | grep -E '^(vermagic|description|parm)' >> "$LOGDIR/env.txt"

	run_suite t_basic 300 tests/bin/t_basic
	run_suite t_blocking 300 tests/bin/t_blocking
	run_suite t_nonblock_signal 300 tests/bin/t_nonblock_signal
	run_suite t_efault_poll 300 tests/bin/t_efault_poll
	# Giới hạn của nhóm stress phải lớn hơn tổng giới hạn của TC12 (90 s) và TC20 (STRESS_SECS + 120 s).
	run_suite stress "$((STRESS_SECS + 300))" tests/bin/stress
	# t_module.sh tự gỡ/nạp lại module nên chạy sau cùng.
	run_suite t_module 300 bash tests/t_module.sh

	echo
	echo "--- kernel log ---"
	if [ "$DMESG_BAD" -eq 0 ]; then
		echo "[PASS] TC22 (C3) kernel log khong co oops/BUG/WARNING trong suot qua trinh test"
	fi

	unload_module
	echo "$RUN_ID END" > /dev/kmsg
	run_dmesg > "$LOGDIR/dmesg.log"
	return 0
}

main 2>&1 | tee "$LOGDIR/test.log"
MAIN_RC=${PIPESTATUS[0]}

{
	echo
	echo "=== Tong ket ==="
	# Đếm trên bản chụp của log trước khi khối này ghi thêm vào test.log.
	cp "$LOGDIR/test.log" "$LOGDIR/.snapshot"
	PASS=$(grep -c '^\[PASS\]' "$LOGDIR/.snapshot")
	FAIL=$(grep -c '^\[FAIL\]' "$LOGDIR/.snapshot")
	for tc in $EXPECTED_TCS; do
		if ! grep -Eq "^\[(PASS|FAIL)\] $tc " "$LOGDIR/.snapshot"; then
			echo "[FAIL] $tc khong co ket qua (test case khong chay)"
			FAIL=$((FAIL + 1))
		fi
	done
	rm -f "$LOGDIR/.snapshot"
	echo "Dat: $PASS   Khong dat: $FAIL"
	if [ "$MAIN_RC" -eq 0 ] && [ "$FAIL" -eq 0 ] && [ "$PASS" -gt 0 ]; then
		echo "KET QUA: TAT CA TEST CASE DEU DAT"
		echo 0 > "$LOGDIR/.rc"
	else
		echo "KET QUA: CO TEST CASE KHONG DAT"
		echo 1 > "$LOGDIR/.rc"
	fi
} 2>&1 | tee -a "$LOGDIR/test.log"

RC=$(cat "$LOGDIR/.rc")
rm -f "$LOGDIR/.rc"

# Khi chạy qua sudo, trả quyền sở hữu các tệp vừa sinh ra cho người gọi lệnh
# để sau đó "make clean" không cần quyền root.
if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
	chown -R "$SUDO_UID:$SUDO_GID" "$ROOT/driver" "$ROOT/tests" "$ROOT/logs" "$LOGDIR" 2>/dev/null
fi
exit "$RC"
