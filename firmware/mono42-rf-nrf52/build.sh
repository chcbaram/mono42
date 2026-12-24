#!/bin/bash
# 무선 모듈 펌웨어 빌드 (NCS v3.1.0). 결과: build/mono42-rf-nrf52/zephyr/zephyr.bin (플래시 0 부터)
#   ./build.sh          바뀐 것만
#   ./build.sh clean    처음부터
# NCS 는 저장소 밖에 둔다. 자리가 다르면 NCS_ROOT · NCS_TC 로 준다.
set -e
P=$(cd "$(dirname "$0")" && pwd)
NCS_ROOT=${NCS_ROOT:-/opt/nordic/ncs/v3.1.0}
NCS_TC=${NCS_TC:-/opt/nordic/ncs/toolchains/5c0d382932}
export PATH=$NCS_TC/bin:$PATH
export ZEPHYR_BASE=$NCS_ROOT/zephyr
export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
export ZEPHYR_SDK_INSTALL_DIR=$NCS_TC/opt/zephyr-sdk

OPT=auto
[ "$1" = "clean" ] && OPT=always
cd "$NCS_ROOT"
west build --build-dir "$P/build" "$P" --pristine $OPT --board mono42_rf/nrf52840 -- -DBOARD_ROOT="$P"
ls -l "$P/build/mono42-rf-nrf52/zephyr/zephyr.bin"
