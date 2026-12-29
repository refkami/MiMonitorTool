"""Production Java sender and portable Windows framing, using loopback and synthetic samples."""
from pathlib import Path
from subprocess import run, Popen, PIPE
import tempfile, os
os.chdir(Path(__file__).resolve().parents[1])
with tempfile.TemporaryDirectory() as tmp:
    if os.name == "nt":
        exe = tmp + "/peer.exe"
        run(["cl","/nologo","/std:c++17","/EHsc","/utf-8","/DUNICODE","/D_UNICODE","tests/MicWindows.cpp","/Fo"+tmp+"/mic.obj","/Fe:"+exe],check=True)
    else:
        exe = tmp + "/peer"
        run(["g++","-std=c++17","tests/MicInterop.cpp","-lcrypto","-o",exe],check=True)
    run(["javac","-encoding","UTF-8","-d",tmp,"tests/MicPeer.java","tests/MicLevelsTest.java","android/src/com/gprocontrol/ble/MicLevels.java","android/src/com/gprocontrol/ble/MicStream.java"],check=True)
    run(["java","-ea","-cp",tmp,"com.gprocontrol.ble.MicLevelsTest"],check=True)
    with Popen(["java","-cp",tmp,"com.gprocontrol.ble.MicPeer"],stdout=PIPE,text=True) as proc:
        try:
            run([exe,proc.stdout.readline().strip()],check=True,timeout=15)
            assert proc.wait(5)==0
        finally:
            if proc.poll() is None: proc.kill()
