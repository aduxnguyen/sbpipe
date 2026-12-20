#!/bin/bash
# tests/t_module.sh - kiem thu nap/go module va tao thiet bi tu dong (TC01, TC02, TC19).

SBPIPE_KO=${SBPIPE_KO:-driver/sbpipe.ko}
FAILED=0

pass_tc() {
	echo "[PASS] $1 ($2) $3"
}

fail_tc() {
	echo "[FAIL] $1 ($2) $3 -- $4"
	FAILED=1
}

ensure_default_module() {
	local cur_cap=""

	if lsmod 2>/dev/null | grep -q '^sbpipe '; then
		if [ -r /sys/module/sbpipe/parameters/capacity ]; then
			cur_cap=$(cat /sys/module/sbpipe/parameters/capacity 2>/dev/null)
		fi
		if [ "$cur_cap" = "4096" ] && [ -c /dev/sbpipe0 ] && [ -c /dev/sbpipe1 ]; then
			return 0
		fi
		rmmod sbpipe 2>/dev/null || return 1
	fi
	insmod "$SBPIPE_KO" 2>/dev/null
}

tc01() {
	local id="TC01" req="S1,S2" desc="nap module tao tu dong hai thiet bi"
	local proc_lines proc_count proc_major
	local hex_maj0 hex_min0 hex_maj1 hex_min1
	local maj0 min0 maj1 min1

	if [ ! -c /dev/sbpipe0 ] || [ ! -c /dev/sbpipe1 ]; then
		fail_tc "$id" "$req" "$desc" "thieu character device /dev/sbpipe0 hoac /dev/sbpipe1"
		return
	fi

	proc_lines=$(sed -n '/^Character devices:/,/^Block devices:/p' /proc/devices 2>/dev/null | grep -E '^[[:space:]]*[0-9]+[[:space:]]+sbpipe$')
	if [ -z "$proc_lines" ]; then
		fail_tc "$id" "$req" "$desc" "khong tim thay sbpipe trong /proc/devices"
		return
	fi
	proc_count=$(echo "$proc_lines" | wc -l)
	if [ "$proc_count" -ne 1 ]; then
		fail_tc "$id" "$req" "$desc" "co nhieu hon 1 dong sbpipe trong /proc/devices"
		return
	fi
	proc_major=$(echo "$proc_lines" | sed -E 's/^[[:space:]]*([0-9]+)[[:space:]]+sbpipe$/\1/')

	if ! read -r hex_maj0 hex_min0 < <(stat -c '%t %T' /dev/sbpipe0 2>/dev/null); then
		fail_tc "$id" "$req" "$desc" "khong doc duoc major/minor cua /dev/sbpipe0"
		return
	fi
	if ! read -r hex_maj1 hex_min1 < <(stat -c '%t %T' /dev/sbpipe1 2>/dev/null); then
		fail_tc "$id" "$req" "$desc" "khong doc duoc major/minor cua /dev/sbpipe1"
		return
	fi
	maj0=$((16#$hex_maj0))
	min0=$((16#$hex_min0))
	maj1=$((16#$hex_maj1))
	min1=$((16#$hex_min1))

	if [ "$maj0" -ne "$proc_major" ] || [ "$maj1" -ne "$proc_major" ]; then
		fail_tc "$id" "$req" "$desc" "major khong khop /proc/devices (dev0=$maj0, dev1=$maj1, proc=$proc_major)"
		return
	fi
	if [ "$min0" -ne 0 ] || [ "$min1" -ne 1 ]; then
		fail_tc "$id" "$req" "$desc" "minor khong dung (dev0=$min0, dev1=$min1, mong doi 0 va 1)"
		return
	fi

	if [ ! -d /sys/class/sbpipe ] || [ ! -e /sys/class/sbpipe/sbpipe0 ] || [ ! -e /sys/class/sbpipe/sbpipe1 ]; then
		fail_tc "$id" "$req" "$desc" "thieu /sys/class/sbpipe/sbpipe0 hoac sbpipe1"
		return
	fi

	pass_tc "$id" "$req" "$desc"
}

tc02() {
	local id="TC02" req="S3" desc="tham so capacity"
	local cap dd_rc count w_err r_err r_rc tmp_err

	if [ ! -f "$SBPIPE_KO" ]; then
		fail_tc "$id" "$req" "$desc" "khong tim thay $SBPIPE_KO"
		return
	fi

	cap=$(cat /sys/module/sbpipe/parameters/capacity 2>/dev/null)
	if [ "$cap" != "4096" ]; then
		fail_tc "$id" "$req" "$desc" "capacity mac dinh la '$cap', mong doi 4096"
		return
	fi

	if ! rmmod sbpipe 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "rmmod that bai o buoc (b)"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if ! insmod "$SBPIPE_KO" capacity=128 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "insmod capacity=128 that bai"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	cap=$(cat /sys/module/sbpipe/parameters/capacity 2>/dev/null)
	if [ "$cap" != "128" ]; then
		fail_tc "$id" "$req" "$desc" "tham so sau insmod la '$cap', mong doi 128"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if [ ! -c /dev/sbpipe0 ]; then
		fail_tc "$id" "$req" "$desc" "khong thay /dev/sbpipe0 sau insmod capacity=128"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	w_err=$(timeout 0.5 dd if=/dev/zero bs=1 count=8192 status=none 2>&1 >/dev/sbpipe0)
	dd_rc=$?
	if [ "$dd_rc" -eq 0 ]; then
		timeout 5 dd if=/dev/sbpipe0 of=/dev/null iflag=nonblock status=none 2>/dev/null
		fail_tc "$id" "$req" "$desc" "ghi khong bi chan khi day (rc=$dd_rc)"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	tmp_err=$(mktemp)
	count=$(timeout 5 dd if=/dev/sbpipe0 iflag=nonblock status=none 2>"$tmp_err" | wc -c)
	r_rc=$?
	r_err=$(cat "$tmp_err" 2>/dev/null)
	rm -f "$tmp_err"
	if [ -z "$count" ] || ! [ "$count" -eq 128 ] 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "dung luong do duoc la '$count' byte, mong doi 128 (dd_rc=$dd_rc w_err='$w_err' r_rc=$r_rc r_err='$r_err')"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	if ! rmmod sbpipe 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "rmmod that bai o buoc (c)"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if insmod "$SBPIPE_KO" capacity=10 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "insmod capacity=10 lai thanh cong"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if lsmod 2>/dev/null | grep -q '^sbpipe '; then
		fail_tc "$id" "$req" "$desc" "module van co trong lsmod sau insmod capacity=10"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	if ! insmod "$SBPIPE_KO" 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "nap lai tham so mac dinh that bai"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	cap=$(cat /sys/module/sbpipe/parameters/capacity 2>/dev/null)
	if [ "$cap" != "4096" ]; then
		fail_tc "$id" "$req" "$desc" "capacity sau nap lai la '$cap', mong doi 4096"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	pass_tc "$id" "$req" "$desc"
}

tc19() {
	local id="TC19" req="R11" desc="rmmod khi con file mo"
	local got wrc rrc cap

	if [ ! -c /dev/sbpipe0 ]; then
		fail_tc "$id" "$req" "$desc" "khong thay /dev/sbpipe0 truoc khi test"
		return
	fi

	if ! exec 3<>/dev/sbpipe0 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "khong mo duoc /dev/sbpipe0"
		return
	fi

	if rmmod sbpipe 2>/dev/null; then
		exec 3>&- 2>/dev/null
		fail_tc "$id" "$req" "$desc" "rmmod thanh cong du van con phien mo"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if ! lsmod 2>/dev/null | grep -q '^sbpipe '; then
		exec 3>&- 2>/dev/null
		fail_tc "$id" "$req" "$desc" "module bi go du rmmod that bai"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	timeout 5 printf 'SBPIPE' >&3 2>/dev/null
	wrc=$?
	got=$(timeout 5 head -c 6 <&3 2>/dev/null)
	rrc=$?
	if [ "$wrc" -ne 0 ] || [ "$rrc" -ne 0 ] || [ "$got" != "SBPIPE" ]; then
		exec 3>&- 2>/dev/null
		fail_tc "$id" "$req" "$desc" "thiet bi khong hoat dong sau rmmod that bai (wrc=$wrc rrc=$rrc)"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	exec 3>&- 2>/dev/null

	if ! rmmod sbpipe 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "rmmod that bai sau khi da dong het phien"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	if [ -e /dev/sbpipe0 ] || [ -e /dev/sbpipe1 ]; then
		fail_tc "$id" "$req" "$desc" "van con /dev/sbpipe0 hoac /dev/sbpipe1 sau rmmod"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if grep -qE '^[[:space:]]*[0-9]+[[:space:]]+sbpipe$' /proc/devices 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "van con sbpipe trong /proc/devices sau rmmod"
		ensure_default_module >/dev/null 2>&1
		return
	fi
	if [ -e /sys/class/sbpipe ] || [ -e /sys/module/sbpipe ]; then
		fail_tc "$id" "$req" "$desc" "van con /sys/class/sbpipe hoac /sys/module/sbpipe sau rmmod"
		ensure_default_module >/dev/null 2>&1
		return
	fi

	if ! insmod "$SBPIPE_KO" 2>/dev/null; then
		fail_tc "$id" "$req" "$desc" "nap lai module sau rmmod that bai"
		return
	fi
	cap=$(cat /sys/module/sbpipe/parameters/capacity 2>/dev/null)
	if [ "$cap" != "4096" ] || [ ! -c /dev/sbpipe0 ] || [ ! -c /dev/sbpipe1 ]; then
		fail_tc "$id" "$req" "$desc" "module nap lai khong dung trang thai mac dinh"
		return
	fi

	pass_tc "$id" "$req" "$desc"
}

tc01
tc02
tc19

ensure_default_module >/dev/null 2>&1

exit "$FAILED"
