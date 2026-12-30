"""Offline installer tests. No real adb, network or monitor needed."""
import hashlib, os, re, shutil, subprocess, tempfile
from pathlib import Path
from xml.etree import ElementTree as ET

root = Path(__file__).resolve().parents[1]
os.chdir(root)
for line in Path("tests/assets.sha256").read_text().splitlines():
    digest, name = line.split()
    for directory in ["Assets", "windows/Assets"]:
        assert hashlib.sha256((Path(directory)/name).read_bytes()).hexdigest() == digest, name

manifest = ET.parse("android/AndroidManifest.xml")
attr = "{http://schemas.android.com/apk/res/android}"
desktop_version = Path("windows/VERSION.txt").read_text().strip()
# The Windows USB build keeps the paired mic.3 companion and wire protocol.
expected_apk = {"1.2.2-usb.1": "1.2.2-mic.3"}.get(desktop_version, desktop_version)
assert manifest.getroot().get(attr+"versionName") == expected_apk
assert all(x.get(attr+"name") != "android.permission.WRITE_SECURE_SETTINGS" for x in manifest.findall("uses-permission"))
assert any(x.get(attr+"name") == "com.gprocontrol.ble.MainActivity$TokenReceiver" and
           x.get(attr+"permission") == "android.permission.WRITE_SECURE_SETTINGS"
           for x in manifest.findall("application/receiver"))
for file in ["macos/Sources/Core/Device.swift","windows/Device.cpp","android/install-apk.sh"]:
    code = Path(file).read_text()
    for keyword in ["ACTION_SET_TOKEN","token_hex","TokenReceiver","Status: ok","Broadcast completed: result=-1"]:
        assert keyword in code, (file,keyword)
    for keyword in ["enabled_accessibility_services","ACTION_CONFIGURE","WRITE_SECURE_SETTINGS"]:
        assert keyword not in code, (file,keyword)
for folder in ["macos/Sources","windows"]:
    for file in Path(folder).rglob("*"):
        if file.suffix in [".cpp",".swift",".iss"]:
            assert "kill-server" not in file.read_text(), file

with tempfile.TemporaryDirectory() as tmp:
    t = Path(tmp)
    shutil.copy("android/install-apk.sh", t)
    (t/"build").mkdir()
    (t/"build/GProControlBLE.apk").touch()
    adb = t/"adb"
    adb.write_text("""#!/bin/bash
echo "$*" >> calls
case "$*" in
*"$FAIL"*) exit 1 ;;
*"am broadcast"*) echo "Broadcast completed: result=$RESULT" ;;
*"am start"*) echo "Status: $STATUS" ;;
esac
""")
    adb.chmod(0o700)
    def run(ok, *args, fail="NEVER", result="-1", status="ok"):
        (t/"calls").write_text("")
        env = dict(os.environ, FAIL=fail, RESULT=result, STATUS=status, PATH=tmp+":"+os.environ["PATH"])
        p = subprocess.run(["bash","install-apk.sh","192.0.2.1",*args],cwd=t,env=env,capture_output=True,text=True)
        assert (p.returncode == 0) == ok and ("Installed." in p.stdout) == ok, p
        assert "CustomTestValue" not in p.stdout+p.stderr
        return (t/"calls").read_text()
    for stage in ["connect","install","pm grant","whitelist","am broadcast","am start"]:
        run(False, fail=stage)
    for result in ["0","-10",""]:
        assert "am start" not in run(False,result=result)
    run(False,status="timeout")
    for invalid in ["","bad\nvalue","x"*114,"GProControlBLE"]:
        assert not run(False,invalid)
    assert "CustomTestValue".encode().hex() in run(True,"CustomTestValue")
    assert run(True) != run(True)
    # Compile the actual Windows install routine against a deterministic fake transport.
    code = Path("windows/Device.cpp").read_text()
    routine = code[code.index("bool Device::InstallCompanionApp("):].replace("Device::InstallCompanionApp","InstallCompanionApp",1)
    cpp = t/"test.cpp"
    cpp.write_text(Path("tests/installer_stub.cpp.in").read_text().replace("// INSERT_ROUTINE", routine))
    subprocess.run(["g++","-std=c++17",str(cpp),"-o",str(t/"test")],check=True)
    subprocess.run([str(t/"test")],check=True)
print("PASS: pinned assets, manifest, platform contracts, 17 shell runs, 12 Windows scenarios")
