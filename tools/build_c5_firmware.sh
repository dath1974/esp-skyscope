#!/usr/bin/env bash
# Builds the ESP-Hosted firmware for the dual-band NANO's ESP32-C5: ESPHome's own recipe
# (https://github.com/esphome/esp-hosted-firmware, .github/workflows/build.yml), but for a chip whose partition table
# is at 0xc000, where Waveshare put it. boards/esp-hosted/README.md says when and why.
#
#   tools/build_c5_firmware.sh <ESP-Hosted version> <an empty folder to build in>
#
# Needs ESP-IDF (IDF_PATH, its Python and its tools on the PATH, as after its export.sh), the version ESPHome's
# release of that firmware names, and the network. Leaves network_adapter_esp32c5-<version>.bin in the folder.
set -euo pipefail
version=${1:?which ESP-Hosted version} work=${2:?a folder to build in}
here=$(cd "$(dirname "$0")/.." && pwd)
idf() { python "$IDF_PATH/tools/idf.py" "$@"; }

mkdir -p "$work" && cd "$work"
git clone -q --depth 1 -b "v$version" https://github.com/esphome/esp-hosted-firmware.git recipe
idf create-project-from-example --path cp \
  "espressif/esp_hosted==$version:bluetooth/esp_hosted_nimble/bleprph_wifi_coex/cp"
cd cp
mkdir -p components && cp -r ../recipe/slave-overlay components/esp_now_hosted
echo "$version" > version.txt
sed -i -E '/^CONFIG_(ESP_WIFI_ENTERPRISE_SUPPORT|COMPILER_OPTIMIZATION_(PERF|SIZE|DEBUG|NONE)|PARTITION_TABLE_)/d' \
  sdkconfig.defaults*
cp "$here/boards/esp-hosted/c5-partitions.csv" partitions_skyscope.csv
cat >> sdkconfig.defaults <<'EOF'

CONFIG_ESP_WIFI_ENTERPRISE_SUPPORT=y
CONFIG_ESP_HOSTED_CP_FEAT_WIFI_EXT_ENT=y
CONFIG_COMPILER_OPTIMIZATION_SIZE=y
CONFIG_PARTITION_TABLE_CUSTOM=y
CONFIG_PARTITION_TABLE_CUSTOM_FILENAME="partitions_skyscope.csv"
CONFIG_PARTITION_TABLE_OFFSET=0xC000
EOF
idf set-target esp32c5
idf build
out="../network_adapter_esp32c5-$version.bin"
cp build/eh_cp_bt_wifi_hosted_hci_mcu.bin "$out"
python3 "$here/tools/c5_table.py" "$out" 0xc000
sha256sum "$out"
