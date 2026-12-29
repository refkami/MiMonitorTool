"""Production Java sender and portable Windows framing, using loopback and synthetic samples."""
from pathlib import Path
from subprocess import run, Popen, PIPE
import tempfile, os
os.chdir(Path(__file__).resolve().parents[1])
with tempfile.TemporaryDirectory() as tmp:
    exe = tmp + "/peer"
    run(["g++","-std=c++17","tests/MicInterop.cpp","-lcrypto","-o",exe],check=True)
    run(["javac","-d",tmp,"tests/MicPeer.java","android/src/com/gprocontrol/ble/MicStream.java"],check=True)
    with Popen(["java","-cp",tmp,"com.gprocontrol.ble.MicPeer"],stdout=PIPE,text=True) as proc:
        try:
            run([exe,proc.stdout.readline().strip()],check=True,timeout=15)
            assert proc.wait(5)==0
        finally:
            if proc.poll() is None: proc.kill()
