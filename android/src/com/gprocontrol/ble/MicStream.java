package com.gprocontrol.ble;

import java.io.*;
import java.nio.ByteBuffer;
import java.security.*;
import javax.crypto.*;
import javax.crypto.spec.*;

/** Dedicated binary transport. The legacy control token never authorizes audio. */
final class MicStream {
    static final int RATE = 48000, FRAME = 960; // 10 ms, mono signed LE16
    private final SecureRandom rng = new SecureRandom();
    private final SecretKeySpec key;
    private final byte[] context = new byte[37];
    private final OutputStream out;
    // Single writer per session. Only the storage is reused, never the IV.
    private final Cipher cipher;
    private final ByteBuffer header = ByteBuffer.wrap(context);
    private final byte[] iv = new byte[12], packet = new byte[12 + FRAME + 16];
    private int sequence;

    MicStream(InputStream input, OutputStream output, byte[] secret) throws Exception {
        DataInputStream in = new DataInputStream(input);
        out = output;
        key = new SecretKeySpec(secret, "AES");
        byte[] challenge = new byte[16];
        rng.nextBytes(challenge);
        System.arraycopy(challenge, 0, context, 0, 16);
        out.write(challenge);
        out.flush();
        in.readFully(context, 16, 16);
        byte[] nonce = new byte[12], tag = new byte[16];
        in.readFully(nonce);
        in.readFully(tag);
        Cipher verify = Cipher.getInstance("AES/GCM/NoPadding");
        verify.init(Cipher.DECRYPT_MODE, key, new GCMParameterSpec(128, nonce));
        verify.updateAAD(context);
        verify.doFinal(tag);
        context[32] = 1;
        cipher = Cipher.getInstance("AES/GCM/NoPadding");
    }

    void send(byte[] pcm) throws Exception {
        if (pcm.length != FRAME || sequence == Integer.MAX_VALUE) throw new IOException();
        header.putInt(33, sequence++);
        rng.nextBytes(iv);
        cipher.init(Cipher.ENCRYPT_MODE, key, new GCMParameterSpec(128, iv));
        cipher.updateAAD(context);
        System.arraycopy(iv, 0, packet, 0, 12);
        cipher.doFinal(pcm, 0, FRAME, packet, 12);
        out.write(packet);
    }
}
