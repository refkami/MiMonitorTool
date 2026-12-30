"""Exercise only the disposable CI emulator, never a connected physical monitor."""
import os, re, subprocess, time
from xml.etree import ElementTree as ET

assert os.environ.get("GITHUB_ACTIONS") == "true"
serial = "emulator-5554"
pkg = "com.gprocontrol.preview"

def adb(*args):
    return subprocess.check_output(["adb","-s",serial,*args],timeout=35).decode("utf8", "replace")

def shell(*args):
    return adb("shell",*args).strip()

def wait_for(label, tap=False, seconds=20):
    deadline=time.monotonic()+seconds
    while time.monotonic()<deadline:
        shell("uiautomator","dump","/data/local/tmp/mic-check.xml")
        xml=shell("cat","/data/local/tmp/mic-check.xml")
        if not xml.startswith("<"): continue
        for node in ET.fromstring(xml).iter("node"):
            if (node.get("text","") == label if label=="开启" else label in node.get("text","")):
                if tap:
                    x,y,r,b=map(int,re.findall(r"\d+",node.get("bounds")))
                    shell("input","tap",str((x+r)//2),str((y+b)//2))
                return
    raise AssertionError("Missing UI state: "+label)

assert shell("getprop","ro.kernel.qemu")=="1"
shell("wm","size","1920x1080")
shell("wm","density","220")
shell("input","keyevent","KEYCODE_WAKEUP")
shell("wm","dismiss-keyguard")
assert "Success" in adb("install","-r","android/build/GProControlBLE.apk")
for name in ("BLUETOOTH_ADVERTISE","BLUETOOTH_SCAN","BLUETOOTH_CONNECT","POST_NOTIFICATIONS"):
    shell("pm","grant",pkg,"android.permission."+name)
def launch():
    assert "Status: ok" in shell("am","start","-W","-n",pkg+"/com.gprocontrol.ble.MainActivity")
def stopped():
    return "MicService" not in shell("dumpsys","activity","services",pkg)
launch()
wait_for("机身麦克风自检")
assert stopped()
assert "android.permission.RECORD_AUDIO: granted=true" not in shell("dumpsys","package",pkg)
print("PASS: cold start with microphone off; no implicit grant")
shell("pm","grant",pkg,"android.permission.RECORD_AUDIO")
launch()
wait_for("机身麦克风自检",True)
wait_for("自检结束",seconds=30)
assert stopped()
wait_for("完成",True)
print("PASS: local check terminated without starting the network mic service")
wait_for("开启机身麦克风",True)
wait_for("允许配对电脑")
wait_for("取消",True)
assert stopped()
wait_for("开启机身麦克风",True)
wait_for("开启",True)
wait_for("关闭机身麦克风")
assert not stopped()
shell("input","keyevent","KEYCODE_HOME")
time.sleep(2)
assert not stopped()
launch()
wait_for("关闭机身麦克风",True)
wait_for("开启机身麦克风")
assert stopped()
assert "FATAL EXCEPTION" not in adb("logcat","-b","crash","-d","-s","AndroidRuntime")
print("PASS: decline, explicit start, background and manual stop")

# Reinstall the signed build without clearing user data or microphone permissions.
assert "Success" in adb("install","-r","android/build/GProControlBLE.apk")
assert "android.permission.RECORD_AUDIO: granted=true" in shell("dumpsys","package",pkg)
launch()
wait_for("机身麦克风自检")
assert stopped()
shell("input","swipe","1530","940","1530","240","350")
wait_for("检查更新")
print("PASS: TV update control present and permission retained across signed install -r")
