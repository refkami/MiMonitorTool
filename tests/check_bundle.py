"""Check the packaged desktop and Android artifacts, not the source tree."""
import hashlib
import sys
from pathlib import Path
from zipfile import ZipFile

apk = Path(sys.argv[1]).read_bytes()
digest = hashlib.sha256(apk).hexdigest()
with ZipFile(sys.argv[1]) as app:
    dex = app.read("classes.dex")
    for name in ("MicService", "MicCheck", "TvUpdate", "MicCapture", "MicStream"):
        if f"Lcom/gprocontrol/ble/{name};".encode() not in dex:
            raise SystemExit(f"Missing {name} in APK")
print("PASS: microphone classes in APK", digest)

if len(sys.argv) > 2:
    if digest != sys.argv[2]:
        raise SystemExit("Companion changed between build jobs")
    dist = Path("windows/dist")
    archive, = dist.glob("*-Windows-x64.zip")
    installer, = dist.glob("*-Windows-x64-Setup.exe")
    if not installer.stat().st_size:
        raise SystemExit("Empty installer")
    with ZipFile(archive) as bundle:
        entries = {n.replace(chr(92), "/"): n for n in bundle.namelist()}
        if len(entries) != len(bundle.namelist()):
            raise SystemExit("Duplicate ZIP paths")
        if bundle.read(entries["Assets/GProControlBLE.apk"]) != apk:
            raise SystemExit("Wrong APK inside desktop ZIP")
        exe = bundle.read(entries["GProControl.exe"])
        for marker in ("连接麦克风", "GProControl/MonitorMicrophone"):
            if marker.encode("utf-16le") not in exe:
                raise SystemExit(f"Missing Windows marker {marker}")
        for name in ("adb.exe", "AdbWinApi.dll", "AdbWinUsbApi.dll"):
            if not bundle.getinfo(entries["Assets/" + name]).file_size:
                raise SystemExit(f"Empty {name}")
    print("PASS: installer present, desktop ZIP contains receiver, UI, ADB and identical APK")
