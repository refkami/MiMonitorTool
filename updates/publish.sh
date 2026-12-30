#!/usr/bin/env bash
set -euo pipefail
version=$(cat windows/VERSION.txt)
[[ $version =~ ^[0-9]{1,6}\.[0-9]{1,6}\.[0-9]{1,6}-usb\.[1-9][0-9]{0,7}$ ]]
tag="usb-$version"
exe="windows/dist/GProControl-$version-Windows-x64-Setup.exe"
apk=updates/GProControlBLE.apk
code=$(python3 -c 'from xml.etree.ElementTree import parse; print(parse("android/AndroidManifest.xml").getroot().get("{http://schemas.android.com/apk/res/android}versionCode"))')
[[ $code =~ ^[1-9][0-9]{0,8}$ ]]
test -s "$exe" && test -s "$apk"
body="GPRO1 $version $code $(sha256sum "$exe" | cut -d' ' -f1) $(sha256sum "$apk" | cut -d' ' -f1)"
gh release create "$tag" "$exe" "$apk" --repo "$GITHUB_REPOSITORY" --target "$GITHUB_SHA" --prerelease --draft --title "GProControl USB 测试版 $version" --notes "$body"
gh release edit "$tag" --repo "$GITHUB_REPOSITORY" --draft=false --prerelease
