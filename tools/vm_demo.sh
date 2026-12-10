#!/usr/bin/env bash
# Chay demo day du tren may ao (VirtualBox shared folder "sbpipe" -> /media/sf_sbpipe).
#   sudo bash /media/sf_sbpipe/tools/vm_demo.sh [nguoi-dung]
# Chep ma nguon vao thu muc nha, build, chay bo test voi 3 module, chep log
# tro lai thu muc chia se (logs/).
SRC=/media/sf_sbpipe
USR="${1:-${SUDO_USER:-$USER}}"
DST="$(getent passwd "$USR" | cut -d: -f6)/sbpipe"

rm -rf "$DST"
cp -r "$SRC" "$DST"
rm -rf "$DST/logs" "$DST/logs-wsl"
cd "$DST" || exit 1

echo "=== build driver ($(uname -r), $(nproc) CPU)"
make -C driver clean >/dev/null 2>&1
make -C driver 2>&1 | tee logs-build.txt
echo "=== build tests"
make -C tests clean >/dev/null 2>&1
make -C tests 2>&1 | tee -a logs-build.txt
if grep -qE "\.c:[0-9]+:[0-9]+: warning" logs-build.txt; then echo "!!! CO CANH BAO KHI BIEN DICH"; else echo "=== bien dich khong co canh bao"; fi

for m in sbpipe_nolock sbpipe_sleeplock sbpipe; do
	echo "=== run_tests.sh -m driver/$m.ko  ($(date +%T))"
	./run_tests.sh -m "driver/$m.ko" -t 60 -T 10 -o logs > /dev/null 2>&1
	echo "    $m: exit=$?"
done
chown -R "$USR:$USR" "$DST"

mkdir -p "$SRC/logs"
cp logs/* "$SRC/logs/"
cp logs-build.txt "$SRC/logs/build-$(uname -r).txt"
echo "=== XONG. Log da chep vao $SRC/logs:"
ls -1 "$SRC/logs"
grep -h "KET QUA" logs/run-*.log
