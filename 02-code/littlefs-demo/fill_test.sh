#!/usr/bin/env bash
# 第 2 周：写满 / 删除一半 / 再写 / 重挂验证
# 用法：cd 02-code/littlefs-demo && bash fill_test.sh 2>&1 | tee ../../03-tests/week2-fill.log
set -u
cd "$(dirname "$0")"

LFS=../littlefs-fuse/lfs
IMG=flash.img
MNT=lfs-mnt
BS=512
BC=4096

echo "== 0) 清理并重建 2 MB 镜像 =="
fusermount -u "$MNT" 2>/dev/null || true
rm -rf "$MNT" "$IMG"
mkdir -p "$MNT"
dd if=/dev/zero of="$IMG" bs=1M count=2 status=none
"$LFS" -b=$BS --block_count=$BC --format "$IMG"
"$LFS" -b=$BS --block_count=$BC "$IMG" "$MNT"

echo "== 1) 4K 文件写满 =="
i=0
while dd if=/dev/urandom of="$MNT/f$i" bs=4K count=1 status=none 2>/dev/null; do
    i=$((i + 1))
done
echo "wrote=$i"
echo "files=$(ls "$MNT" | wc -l)"
df -h "$MNT" | tail -n 1

echo "== 2) 删一半 =="
half=$((i / 2))
for n in $(seq 0 $((half - 1))); do
    rm -f "$MNT/f$n"
done
echo "files_after_delete=$(ls "$MNT" | wc -l)"
df -h "$MNT" | tail -n 1

echo "== 3) 再写回一半 =="
j=0
while [ "$j" -lt "$half" ]; do
    dd if=/dev/urandom of="$MNT/g$j" bs=4K count=1 status=none 2>/dev/null || break
    j=$((j + 1))
done
echo "rewrote=$j"
echo "files_after_rewrite=$(ls "$MNT" | wc -l)"
df -h "$MNT" | tail -n 1

echo "== 4) 卸载并重挂 =="
fusermount -u "$MNT"
"$LFS" -b=$BS --block_count=$BC "$IMG" "$MNT"
echo "files_after_remount=$(ls "$MNT" | wc -l)"
df -h "$MNT" | tail -n 1
fusermount -u "$MNT"
