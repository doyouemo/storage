#!/usr/bin/env bash
# 第 2 周：掉电测试（kill -9 littlefs-fuse 进程 → 重新挂载校验）
# 用法：cd 02-code/littlefs-demo && bash powerloss_test.sh 2>&1 | tee ../../03-tests/week2-powerloss.log
# 结果 CSV：03-tests/week2-powerloss.csv
set -u
cd "$(dirname "$0")"

LFS="$(cd ../littlefs-fuse && pwd)/lfs"
IMG="$PWD/flash.img"
MNT="$PWD/lfs-mnt"
BS=512
BC=4096
N=${1:-100}
CSV="$PWD/../../03-tests/week2-powerloss.csv"

LFS_PID=""

start_mount() {
    "$LFS" -f -b=$BS --block_count=$BC "$IMG" "$MNT" >/dev/null 2>&1 &
    LFS_PID=$!
    for _ in $(seq 1 200); do
        if grep -qs " $MNT " /proc/mounts; then return 0; fi
        if ! kill -0 "$LFS_PID" 2>/dev/null; then return 1; fi
        sleep 0.01
    done
    return 1
}

stop_mount() {
    fusermount -zu "$MNT" 2>/dev/null || true
    if [ -n "${LFS_PID:-}" ]; then
        kill "$LFS_PID" 2>/dev/null || true
        wait "$LFS_PID" 2>/dev/null || true
        LFS_PID=""
    fi
}

echo "iter,committed,missing,corrupted,remount_ok" > "$CSV"
loss_total=0
corrupt_total=0
fsfail_total=0

for it in $(seq 1 "$N"); do
    stop_mount
    rm -rf "$MNT" "$IMG"
    mkdir -p "$MNT"
    dd if=/dev/zero of="$IMG" bs=1M count=2 status=none
    if ! "$LFS" -b=$BS --block_count=$BC --format "$IMG" >/dev/null 2>&1; then
        echo "iter $it: format failed" >&2
        continue
    fi
    if ! start_mount; then
        echo "iter $it: mount failed" >&2
        echo "$it,0,0,0,0" >> "$CSV"
        fsfail_total=$((fsfail_total + 1))
        continue
    fi

    MF=$(mktemp)
    (
        idx=0
        while [ "$idx" -lt 100 ]; do
            if yes "payload-$idx" | head -c 4096 > "$MNT/f$idx" 2>/dev/null; then
                echo "$idx" >> "$MF"
                idx=$((idx + 1))
            else
                break
            fi
        done
    ) 2>/dev/null &
    WPID=$!

    sleep 0.$((RANDOM % 30))
    kill -9 "$LFS_PID" 2>/dev/null || true
    wait "$WPID" 2>/dev/null || true
    wait "$LFS_PID" 2>/dev/null || true
    LFS_PID=""
    fusermount -zu "$MNT" 2>/dev/null || true

    remount_ok=0
    if start_mount; then
        remount_ok=1
    else
        fsfail_total=$((fsfail_total + 1))
    fi

    committed=$(wc -l < "$MF")
    missing=0
    corrupted=0
    if [ "$remount_ok" -eq 1 ]; then
        while read -r n; do
            [ -z "$n" ] && continue
            if [ ! -f "$MNT/f$n" ]; then
                missing=$((missing + 1))
                continue
            fi
            exp=$(yes "payload-$n" | head -c 4096 | md5sum | cut -d' ' -f1)
            got=$(md5sum "$MNT/f$n" 2>/dev/null | cut -d' ' -f1)
            if [ "$exp" != "$got" ]; then
                corrupted=$((corrupted + 1))
            fi
        done < "$MF"
    fi
    rm -f "$MF"
    stop_mount

    loss_total=$((loss_total + missing))
    corrupt_total=$((corrupt_total + corrupted))
    echo "$it,$committed,$missing,$corrupted,$remount_ok" >> "$CSV"
done

echo "iterations=$N"
echo "loss_total=$loss_total"
echo "corrupt_total=$corrupt_total"
echo "fsfail_total=$fsfail_total"
echo "csv=$CSV"
