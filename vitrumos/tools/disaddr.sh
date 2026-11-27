#!/bin/bash
cd /mnt/d/vitrumos || exit 1
ADDR=${1:-0x102cbf}
objdump -d build/kernel.elf --start-address=$((ADDR-64)) --stop-address=$((ADDR+48))
echo "=== nearest symbol ==="
nm -n build/kernel.elf | awk -v a=$((ADDR)) 'strtonum("0x"$1) <= a { last=$0 } END { print last }'
