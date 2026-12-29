package com.gprocontrol.ble;

import java.io.*;
import java.lang.management.ManagementFactory;
import javax.crypto.Cipher;
import javax.crypto.spec.*;

// JVM microbenchmark. Synthetic handshake and a discard sink, no network or audio device.
public class MicAllocation {
    public static void main(String[] args) throws Exception {
        byte[] reply = new byte[44], key = new byte[16], frame = new byte[MicStream.FRAME];
        OutputStream sink = new OutputStream() {
            public void write(int b) { throw new AssertionError(); }
            public void write(byte[] data) {
                if (data.length == 988) return;
                if (data.length != 16) throw new AssertionError();
                try {
                    byte[] aad = new byte[37];
                    System.arraycopy(data, 0, aad, 0, 16);
                    Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
                    c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(key,"AES"), new GCMParameterSpec(128,new byte[12]));
                    c.updateAAD(aad);
                    System.arraycopy(c.doFinal(), 0, reply, 28, 16);
                } catch (Exception e) { throw new AssertionError(e); }
            }
        };
        MicStream stream = new MicStream(new ByteArrayInputStream(reply), sink, key);
        com.sun.management.ThreadMXBean bean = (com.sun.management.ThreadMXBean)ManagementFactory.getThreadMXBean();
        long id = Thread.currentThread().getId();
        for (int i=0; i<10000; i++) stream.send(frame);
        long before = bean.getThreadAllocatedBytes(id);
        for (int i=0; i<30000; i++) stream.send(frame);
        long after = bean.getThreadAllocatedBytes(id);
        if (before < 0 || after <= before) throw new AssertionError();
        System.out.println("MicStream JVM bytes/frame = " + (after-before)/30000);
    }
}
