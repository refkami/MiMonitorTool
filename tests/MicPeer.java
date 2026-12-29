package com.gprocontrol.ble;
import java.io.*;
import java.net.*;

public class MicPeer {
    public static void main(String[] args) throws Exception {
        try (ServerSocket ss = new ServerSocket(0, 1, InetAddress.getByName("127.0.0.1"))) {
            ss.setSoTimeout(15000);
            System.out.println(ss.getLocalPort());
            for (int run=0;run<6;run++) {
                try (Socket s = ss.accept()) {
                    s.setSoTimeout(3000);
                    MicStream stream = new MicStream(s.getInputStream(),s.getOutputStream(),new byte[16]);
                    if (run==0) throw new AssertionError("accepted incorrect key");
                    if (run==4) {
                        s.getOutputStream().write(new byte[300]);
                        continue;
                    }
                    int frames = run==1 ? 1000 : run==5 ? 3 : 2;
                    for (int i=0;i<frames;i++) {
                        byte[] pcm = new byte[MicStream.FRAME];
                        for (int j=0;j<pcm.length;j++) pcm[j]=(byte)(i+j);
                        stream.send(pcm);
                    }
                } catch (javax.crypto.AEADBadTagException e) {
                    if (run!=0) throw e;
                }
            }
        }
    }
}
