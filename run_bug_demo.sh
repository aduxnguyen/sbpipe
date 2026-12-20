#!/bin/bash
# run_bug_demo.sh - chứng minh bộ test phát hiện được lỗi thật.
#
# Biên dịch hai bản driver lỗi cố ý rồi chạy lại toàn bộ bộ test trên từng bản:
#   BUG=nolock     bỏ toàn bộ lock bảo vệ ring buffer
#   BUG=sleeplock  read() ngủ chờ dữ liệu khi vẫn giữ lock
#
# Mã thoát: 0 khi bộ test phát hiện được lỗi ở CẢ HAI bản (mỗi bản có ít nhất
# một test case không đạt), khác 0 nếu có bản lỗi mà bộ test vẫn báo đạt.
#
#   sudo ./run_bug_demo.sh
#   sudo BUG_STRESS_SECS=30 ./run_bug_demo.sh   thời gian stress test trên bản lỗi
#
# Log của từng bản nằm trong logs/bug-nolock/ và logs/bug-sleeplock/.

set -u
cd "$(dirname "$0")" || exit 2
ROOT=$PWD
SECS=${BUG_STRESS_SECS:-20}

if [ "$(id -u)" -ne 0 ]; then
	echo "Phai chay bang quyen root: sudo ./run_bug_demo.sh" >&2
	exit 2
fi

DETECTED=0
for bug in nolock sleeplock; do
	echo "=== Ban driver loi co y: BUG=$bug (stress $SECS giay) ==="
	make -C "$ROOT/driver" clean > /dev/null 2>&1
	LOGDIR="$ROOT/logs/bug-$bug" BUG=$bug STRESS_SECS=$SECS \
		bash "$ROOT/run_tests.sh" > /dev/null 2>&1
	rc=$?
	log="$ROOT/logs/bug-$bug/test.log"
	nfail=$(grep -c '^\[FAIL\] TC' "$log" 2>/dev/null)
	grep '^\[FAIL\]' "$log" 2>/dev/null | sed 's/^/    /'
	if [ "$rc" -ne 0 ] && [ "${nfail:-0}" -gt 0 ]; then
		echo "=> PHAT HIEN: bo test bao $nfail test case khong dat (ma thoat $rc)"
		DETECTED=$((DETECTED + 1))
	else
		echo "=> KHONG PHAT HIEN: bo test van bao dat tren ban loi $bug"
	fi
	echo
done

# Trả lại bản driver đúng.
make -C "$ROOT/driver" clean > /dev/null 2>&1
make -C "$ROOT" > /dev/null 2>&1
if [ -n "${SUDO_UID:-}" ] && [ -n "${SUDO_GID:-}" ]; then
	chown -R "$SUDO_UID:$SUDO_GID" "$ROOT/driver" "$ROOT/tests" "$ROOT/logs" 2>/dev/null
fi

if [ "$DETECTED" -eq 2 ]; then
	echo "KET QUA: bo test phat hien duoc ca hai ban loi co y"
	exit 0
fi
echo "KET QUA: bo test KHONG phat hien du cac ban loi co y"
exit 1
