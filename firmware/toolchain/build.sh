#!/bin/bash
set -euo pipefail
cd /sdk
tar -xf /sdk.tar
# 关闭默认 blinky 示例（同样占用 GPIO 2，会与本工程板载 LED 执行器冲突）。
config=build/config/target_config/ws63/menuconfig/acore/ws63_liteos_app.config
grep -q '^CONFIG_SAMPLE_SUPPORT_BLINKY=y' "$config"
sed -i 's/^CONFIG_SAMPLE_SUPPORT_BLINKY=y.*/# CONFIG_SAMPLE_SUPPORT_BLINKY is not set/' "$config"
mkdir application/samples/custom
cp -R /project/src /project/CMakeLists.txt application/samples/custom/
if [[ -f /project/board.local.h ]]; then
    cp /project/board.local.h application/samples/custom/src/board/board.local.h
fi
python3 build.py ws63-liteos-app -j6
target=ws63-liteos-app
app=output/ws63/acore/$target
pkg=output/ws63/fwpkg/$target/${target}_all.fwpkg
test -s "$pkg"
test -s "$app/$target.elf"
readelf -h "$app/$target.elf" | grep 'Machine:.*RISC-V'
strings "$app/$target.elf" | grep -F 'WLWTXJS: boot'
cp "$pkg" "$app/$target.elf" "$app/$target.map" /out/
cd /out
sha256sum *.elf *.map *.fwpkg > SHA256SUMS

case "${1:-build}" in
  build) exit 0 ;;
  plan|flash) ;;
  *) exit 2 ;;
esac

baud="${WS63_BAUD:-1000000}"
if [[ ! $baud =~ ^[0-9]+$ ]] || (( baud <= 0 || baud > 4000000 )); then
  echo "WS63_BAUD must be an integer between 1 and 4000000" >&2
  exit 2
fi

# 仅允许写入/擦除应用分区 imageA [0x230000, 0x470000)，保护启动区、FOTA、用户区与 NV。
cat > /tmp/app.conf <<'LAYOUT'
size=0x600000
protect=0:0x230000
protect=0x470000:0x190000
LAYOUT
args=("$pkg" "${target}-sign.bin" --layout /tmp/app.conf)
cd /sdk
ws63flash flash --dry-run --baud "$baud" "${args[@]}" --json > /out/plan.json
python3 - <<'PY'
import json
with open('/out/plan.json') as stream:
    plan = json.load(stream)['plan']
if len(plan) != 1 or plan[0]['address'] != 0x230000 or not plan[0]['erase_size']:
    raise SystemExit('Expected one application image at 0x230000 with erase metadata')
PY
cat /out/plan.json
if [[ $1 == flash ]]; then
  ws63flash flash --baud "$baud" /dev/ttyUSB0 "${args[@]}"
fi
