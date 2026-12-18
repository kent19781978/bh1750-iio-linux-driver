#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
set -euo pipefail

bus=7
sys=/sys/bus/i2c/devices
expected=/sys/firmware/devicetree/base/bus@0/i2c@c250000

if [[ ${1:-} == --help ]]; then
    echo "Usage: sudo $0 [auto|0x23|0x5c]"
    exit 0
fi
if [[ $# -gt 1 || ! ${1:-auto} =~ ^(auto|0x23|0x5c)$ ]]; then
    echo "Usage: sudo $0 [auto|0x23|0x5c]" >&2
    exit 2
fi
if [[ $(readlink -f "$sys/i2c-$bus/of_node") != "$expected" ||
      $(cat "$sys/i2c-$bus/name") != c250000.i2c ]]; then
    echo "Bus $bus does not match the J12 c250000.i2c adapter." >&2
    exit 1
fi
if [[ ! -r /dev/i2c-$bus || ! -w /dev/i2c-$bus ]]; then
    echo "Need read and write permission on /dev/i2c-$bus. Run via sudo." >&2
    exit 1
fi
printf '\n[%s] BH1750 I2C baseline on /dev/i2c-%d\n' "$(TZ=Asia/Taipei date -Iseconds)" "$bus"
addresses=(0x23 0x5c)
if [[ ${1:-auto} != auto ]]; then
    addresses=("$1")
fi

available() {
    local client="$sys/$bus-00${1#0x}"
    if [[ -e $client ]]; then
        printf 'Skipping %s: I2C client %s exists (driver: %s)\n' \
            "$1" "${client##*/}" "$(readlink "$client/driver" || printf unbound)" >&2
        return 1
    fi
}

transfer() {
    printf '$ i2ctransfer -y %s %s\n' "$bus" "$*" >&2
    i2ctransfer -y "$bus" "$@"
}

found=0
failed=0
for addr in "${addresses[@]}"; do
    if ! available "$addr"; then
        failed=1
        continue
    fi
    if ! transfer "w1@$addr" 0x01; then
        continue
    fi
    if ! { transfer "w1@$addr" 0x07 && transfer "w1@$addr" 0x42 &&
           transfer "w1@$addr" 0x65 && transfer "w1@$addr" 0x20; }; then
        transfer "w1@$addr" 0x00 || true
        failed=1
        continue
    fi
    sleep 0.20
    if ! bytes=$(transfer "r2@$addr"); then
        transfer "w1@$addr" 0x00 || true
        failed=1
        continue
    fi
    if [[ ! $bytes =~ ^0x([[:xdigit:]]{2})[[:space:]]+0x([[:xdigit:]]{2})$ ]]; then
        printf 'Unexpected response at %s: %s\n' "$addr" "$bytes" >&2
        failed=1
        continue
    fi
    raw=$(( (16#${BASH_REMATCH[1]} << 8) | 16#${BASH_REMATCH[2]} ))
    lux=$(LC_ALL=C awk -v raw="$raw" 'BEGIN { printf "%.3f", raw * 5 / 6 }')
    printf 'address=%s bytes="%s" raw=%d lux=%s\n' "$addr" "$bytes" "$raw" "$lux"
    ((++found))
done
if (( found > 1 )); then
    echo 'Both addresses responded. Identify the device before registering a driver.' >&2
    exit 1
fi
if (( found != 1 || failed )); then
    echo 'A complete, unambiguous baseline was not obtained.' >&2
    exit 1
fi
