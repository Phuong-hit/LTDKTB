#!/usr/bin/env bash
# run_tests.sh - chay toan bo bo test cho sbpipe.
#
#   sudo ./run_tests.sh [-m driver/sbpipe.ko] [-t 60] [-T 10] [-o logs]
#
#   -m  module can kiem thu (mac dinh driver/sbpipe.ko; dung
#       driver/sbpipe_nolock.ko hoac driver/sbpipe_sleeplock.ko de chung minh
#       bo test phat hien loi)
#   -t  thoi gian stress test TC15 (giay, mac dinh 60, toi thieu theo de: 60)
#   -T  thoi gian stress test TC16 (giay, mac dinh 10)
#   -o  thu muc luu log (mac dinh logs/)
#
# Ma thoat: 0 neu MOI test case dat, 1 neu co it nhat mot test khong dat.
set -u

HERE="$(cd "$(dirname "$0")" && pwd)"
MODULE="$HERE/driver/sbpipe.ko"
STRESS_SECS=60
ATOMIC_SECS=10
LOGDIR="$HERE/logs"

while getopts "m:t:T:o:h" opt; do
	case "$opt" in
	m) MODULE="$(readlink -f "$OPTARG")" ;;
	t) STRESS_SECS="$OPTARG" ;;
	T) ATOMIC_SECS="$OPTARG" ;;
	o) LOGDIR="$OPTARG" ;;
	*) sed -n '2,14p' "$0"; exit 2 ;;
	esac
done

if [ "$(id -u)" -ne 0 ]; then
	echo "Can chay voi quyen root: sudo $0 $*" >&2
	exit 2
fi

MODNAME="$(basename "$MODULE" .ko)"
SBTEST="$HERE/tests/sbtest"
STAMP="$(date +%Y%m%d-%H%M%S)"
RUNID="sbpipe-test-$STAMP-$$"
mkdir -p "$LOGDIR"
LOG="$LOGDIR/run-$MODNAME-$STAMP.log"
DMESG_LOG="$LOGDIR/dmesg-$MODNAME-$STAMP.log"

# Moi dong in ra man hinh dong thoi ghi vao log
exec > >(tee "$LOG") 2>&1

# Mau loi kernel: bat ky dong nao khop -> test khong dat
BAD_RE='Oops|BUG:|kernel BUG|WARNING:|Call Trace|general protection|scheduling while atomic|sleeping function called from invalid context|possible circular locking|possible recursive locking|inconsistent lock state|lockdep|INFO: task .* blocked|soft lockup|hard LOCKUP|KASAN|UBSAN|KFENCE|refcount_t:|list_add corruption|list_del corruption'

declare -a RESULT_NAME RESULT_STATUS RESULT_NOTE
FAILS=0

record() {	# record <tc> <PASS|FAIL> <ghi chu>
	RESULT_NAME+=("$1"); RESULT_STATUS+=("$2"); RESULT_NOTE+=("$3")
	[ "$2" = PASS ] || FAILS=$((FAILS + 1))
}

kmark() { echo "$RUNID: $*" > /dev/kmsg; }

# In cac dong dmesg tu sau moc "$RUNID: BEGIN $1"
dmesg_since() { dmesg | sed -n "/$RUNID: BEGIN $1\$/,\$p"; }

dmesg_bad() {	# dmesg_bad <moc>: in cac dong loi, tra ve 0 neu CO loi
	dmesg_since "$1" | grep -E "$BAD_RE"
}

unload_all() {
	for m in sbpipe sbpipe_nolock sbpipe_sleeplock; do
		if [ -d "/sys/module/$m" ]; then rmmod "$m" 2>/dev/null || true; fi
	done
}

load() {	# load [tham so module]
	unload_all
	if ! insmod "$MODULE" "$@"; then
		echo "insmod $MODULE $* THAT BAI"; return 1
	fi
	udevadm settle 2>/dev/null || true
	for i in $(seq 1 50); do
		[ -c /dev/sbpipe0 ] && [ -c /dev/sbpipe1 ] && return 0
		sleep 0.1
	done
	echo "/dev/sbpipe0,1 khong xuat hien"; return 1
}

cap() { cat "/sys/module/$MODNAME/parameters/capacity"; }

run_tc() {	# run_tc <tc> <timeout> [tham so sbtest]
	local tc="$1" to="$2"; shift 2
	echo
	echo "================================================================"
	echo "== $tc   ($(date +%T))"
	echo "================================================================"
	kmark "BEGIN $tc"
	timeout -s KILL "$to" "$SBTEST" "$tc" "$@"
	local rc=$?
	kmark "END $tc"
	local bad
	bad="$(dmesg_bad "$tc")"
	if [ -n "$bad" ]; then
		echo "[$tc] FAIL  dmesg co loi kernel:"; echo "$bad"
		record "$tc" FAIL "dmesg co oops/BUG/WARNING"
	elif [ $rc -eq 0 ]; then
		record "$tc" PASS ""
	elif [ $rc -eq 137 ] || [ $rc -eq 124 ]; then
		echo "[$tc] FAIL  bi kill sau ${to}s (treo)"; record "$tc" FAIL "treo, bi kill sau ${to}s"
	elif [ $rc -eq 3 ]; then
		record "$tc" FAIL "watchdog: treo"
	else
		record "$tc" FAIL "ma thoat $rc"
	fi
}

# ------------------------------------------------------------------ #
echo "sbpipe test run $RUNID"
echo "Module      : $MODULE"
echo "Ngay gio    : $(date '+%Y-%m-%d %H:%M:%S %z')"
echo "uname -a    : $(uname -a)"
echo "OS          : $(. /etc/os-release 2>/dev/null; echo "$PRETTY_NAME")"
echo "uname -r    : $(uname -r)"
echo "So CPU      : $(nproc)"
echo "CPU         : $(grep -m1 'model name' /proc/cpuinfo | cut -d: -f2- | sed 's/^ //')"
for f in /proc/config.gz "/boot/config-$(uname -r)"; do
	if [ -r "$f" ]; then
		echo "Kernel debug options ($f):"
		{ [ "$f" = /proc/config.gz ] && zcat "$f" || cat "$f"; } |
			grep -E '^(# )?CONFIG_(PROVE_LOCKING|DEBUG_ATOMIC_SLEEP|DEBUG_MUTEXES|DEBUG_SPINLOCK|LOCKDEP|KASAN|DEBUG_KMEMLEAK)[ =]' |
			sed 's/^/    /'
		break
	fi
done
echo "Stress TC15 : ${STRESS_SECS}s, TC16: ${ATOMIC_SECS}s"

if [ "$(nproc)" -lt 2 ]; then
	echo "LOI: may chi co 1 CPU - de bai yeu cau khong kiem thu tren may mot CPU."
	exit 1
fi
if [ ! -f "$MODULE" ]; then
	echo "Khong thay $MODULE - hay chay 'make' truoc."; exit 1
fi
if [ ! -x "$SBTEST" ]; then
	make -C "$HERE/tests" || exit 1
fi
echo "modinfo     :"; modinfo "$MODULE" | grep -E '^(filename|description|vermagic|parm)' | sed 's/^/    /'

kmark "BEGIN RUN"

# ---- Pha A: nap voi capacity=256 -----------------------------------
echo; echo "######## Pha A: insmod $MODNAME.ko capacity=256"
if load capacity=256; then
	echo "capacity (sysfs) = $(cap)"
	run_tc tc01 30
	run_tc tc02 30 -c "$(cap)"
	[ "$(cap)" = 256 ] || record tc02 FAIL "tham so capacity khong co hieu luc"
else
	record tc01 FAIL "khong nap duoc module"; record tc02 FAIL "khong nap duoc module"
fi

# ---- Pha B: nap voi capacity mac dinh ------------------------------
echo; echo "######## Pha B: insmod $MODNAME.ko (capacity mac dinh)"
if ! load; then
	echo "Khong nap duoc module"; record load FAIL "insmod"; exit 1
fi
CAP="$(cap)"
echo "capacity (sysfs) = $CAP"
[ "$CAP" = 4096 ] || record param FAIL "capacity mac dinh = $CAP, khong phai 4096"
ls -l /dev/sbpipe0 /dev/sbpipe1

for tc in tc03 tc04 tc05 tc06 tc07 tc08 tc09 tc10 tc11 tc12 tc13; do
	run_tc "$tc" 40 -c "$CAP"
done
run_tc tc15 $((STRESS_SECS + 180)) -c "$CAP" -t "$STRESS_SECS"
run_tc tc16 $((ATOMIC_SECS + 90)) -c "$CAP" -t "$ATOMIC_SECS"
run_tc tc17 40 -c "$CAP"

# ---- TC14: rmmod khi con file mo -----------------------------------
echo
echo "================================================================"
echo "== tc14   ($(date +%T))  rmmod khi con file mo / go module sach se"
echo "================================================================"
kmark "BEGIN tc14"
tc14_ok=1
tc14_chk() {	# tc14_chk <dieu kien dung?> <mo ta>
	if [ "$1" = 0 ]; then echo "[tc14] ok    $2"; else echo "[tc14] FAIL  $2"; tc14_ok=0; fi
}
exec 3</dev/sbpipe0
echo "[tc14] info  mo /dev/sbpipe0 tren fd 3; refcnt=$(cat /sys/module/$MODNAME/refcnt)"
rmmod "$MODNAME" 2>/tmp/sbpipe_rmmod.err; rc=$?
echo "[tc14] info  rmmod -> ma thoat $rc: $(cat /tmp/sbpipe_rmmod.err)"
[ $rc -ne 0 ]; tc14_chk $? "rmmod bi tu choi khi con file mo"
[ -d "/sys/module/$MODNAME" ] && [ -c /dev/sbpipe0 ]; tc14_chk $? "module va /dev/sbpipe0 van ton tai"
echo hi >/dev/sbpipe1 2>/dev/null; tc14_chk $? "thiet bi van hoat dong binh thuong"
exec 3<&-
cat /dev/sbpipe1 >/dev/null 2>&1   # doc het 'hi' (khong con writer -> EOF)
echo "[tc14] info  da dong fd 3; refcnt=$(cat /sys/module/$MODNAME/refcnt 2>/dev/null)"
rmmod "$MODNAME"; tc14_chk $? "rmmod thanh cong sau khi dong het file"
udevadm settle 2>/dev/null || true
sleep 0.3
[ ! -e /dev/sbpipe0 ] && [ ! -e /dev/sbpipe1 ]; tc14_chk $? "/dev/sbpipe0, /dev/sbpipe1 da bi xoa"
[ ! -e /sys/class/sbpipe ]; tc14_chk $? "/sys/class/sbpipe da bi xoa"
! grep -qw sbpipe /proc/devices; tc14_chk $? "/proc/devices khong con 'sbpipe' (da giai phong major)"
[ ! -e "/sys/module/$MODNAME" ]; tc14_chk $? "/sys/module/$MODNAME da bi xoa"
! lsmod | grep -qw "$MODNAME"; tc14_chk $? "lsmod khong con $MODNAME"
if [ -w /sys/kernel/debug/kmemleak ]; then
	echo scan > /sys/kernel/debug/kmemleak; sleep 1; echo scan > /sys/kernel/debug/kmemleak
	! grep -q sbpipe /sys/kernel/debug/kmemleak; tc14_chk $? "kmemleak khong bao ro ri bo nho tu sbpipe"
else
	echo "[tc14] info  kmemleak khong bat (CONFIG_DEBUG_KMEMLEAK) - bo qua kiem tra ro ri"
fi
dmesg_since tc14 | grep -E 'sbpipe: (loaded|unloaded)' | sed 's/^/[tc14] dmesg /'
kmark "END tc14"
if [ -n "$(dmesg_bad tc14)" ]; then tc14_ok=0; dmesg_bad tc14; fi
if [ $tc14_ok = 1 ]; then record tc14 PASS ""; else record tc14 FAIL "xem log tc14"; fi

# ---- TC18: dmesg sach trong toan bo qua trinh ----------------------
kmark "END RUN"
dmesg_since RUN > "$DMESG_LOG"
echo
echo "================================================================"
echo "== tc18   dmesg trong toan bo lan chay (luu tai $DMESG_LOG)"
echo "================================================================"
bad="$(grep -E "$BAD_RE" "$DMESG_LOG")"
if [ -z "$bad" ]; then
	echo "[tc18] ok    khong co Oops/BUG/WARNING/lockdep trong $(wc -l < "$DMESG_LOG") dong dmesg"
	record tc18 PASS ""
else
	echo "[tc18] FAIL  dmesg co loi:"; echo "$bad"
	record tc18 FAIL "dmesg co loi kernel"
fi

# ---- Tong ket -------------------------------------------------------
echo
echo "================================================================"
echo " TONG KET  ($MODNAME, $(uname -r), $(nproc) CPU)"
echo "================================================================"
printf ' %-6s  %-5s  %s\n' TC KQ "Ghi chu"
for i in "${!RESULT_NAME[@]}"; do
	printf ' %-6s  %-5s  %s\n' "${RESULT_NAME[$i]}" "${RESULT_STATUS[$i]}" "${RESULT_NOTE[$i]}"
done
echo
echo "Log: $LOG"
echo "dmesg: $DMESG_LOG"
unload_all
if [ $FAILS -eq 0 ]; then
	echo "KET QUA: TAT CA TEST DAT"
	exit 0
fi
echo "KET QUA: $FAILS TEST KHONG DAT"
exit 1
