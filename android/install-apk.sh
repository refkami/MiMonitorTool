#!/bin/bash
set -euo pipefail
cd "$(dirname "$0")"

if [[ $# -lt 1 || $# -gt 2 || ! $1 =~ ^[0-9]{1,3}(\.[0-9]{1,3}){3}(:[0-9]{1,5})?$ ]]; then
    echo "Usage: $0 <monitor_ip[:5555]> [token]" >&2
    exit 2
fi

export LC_ALL=C
serial="$1"
[[ "$serial" == *:* ]] || serial="$serial:5555"
token="${2-$(od -An -N16 -tx1 /dev/urandom | tr -d '[:space:]')}"
if [[ "$token" == GProControlBLE ]]; then echo "Choose a unique token" >&2; exit 2; fi
if [[ ${#token} -lt 1 || ${#token} -gt 113 || "$token" =~ [[:cntrl:]] ]]; then
    echo "Token must be 1-113 bytes without control characters." >&2
    exit 2
fi
token_hex="$(printf '%s' "$token" | od -An -v -tx1 | tr -d '[:space:]')"

apk="$PWD/build/GProControlBLE.apk"
if [[ ! -f "$apk" ]]; then
    echo "Run ./android/build-apk.sh first." >&2
    exit 1
fi
adb_path="$(command -v adb || true)"
if [[ -z "$adb_path" ]]; then
    adb_path="${ANDROID_SDK_ROOT:-${ANDROID_HOME:-$HOME/Library/Android/sdk}}/platform-tools/adb"
fi
if [[ ! -x "$adb_path" ]]; then
    echo "adb not found in PATH or ANDROID_HOME." >&2
    exit 1
fi

package="com.gprocontrol.preview"
device=("$adb_path" -s "$serial")

"$adb_path" connect "$serial"
"${device[@]}" install -r -d "$apk"
for permission in BLUETOOTH_ADVERTISE BLUETOOTH_CONNECT BLUETOOTH_SCAN POST_NOTIFICATIONS; do
    "${device[@]}" shell pm grant "$package" "android.permission.$permission"
done
"${device[@]}" shell cmd deviceidle whitelist "+$package"

result="$( "${device[@]}" shell "am broadcast --include-stopped-packages \
    -n '$package/com.gprocontrol.ble.MainActivity\$TokenReceiver' -a $package.ACTION_SET_TOKEN --es token_hex $token_hex" )"
if ! grep -Eq 'Broadcast completed: result=-1([,[:space:]]|$)' <<< "$result"; then
  echo "Pairing not confirmed" >&2
  exit 1
fi
launch="$("${device[@]}" shell am start -W -n "$package/com.gprocontrol.ble.MainActivity")"
[[ "$launch" == *"Status: ok"* ]] || { echo "Launch unconfirmed. Check pairing on monitor." >&2; exit 1; }
echo "Installed. Read the pairing code on the monitor."
