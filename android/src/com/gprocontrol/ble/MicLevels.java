package com.gprocontrol.ble;

/** Ten-millisecond mono LE16 frames. Retains only peak and histogram data. */
final class MicLevels {
    // Only digitally empty startup frames count. A quiet room is not a failed source.
    static final class Startup {
        private int zeros;
        boolean empty;
        void observe(byte[] frame) {
            if (zeros < 0 || empty) return;
            if (peak(frame) != 0) zeros = -1;
            else empty = ++zeros >= 200;
        }
    }
    private int peak, window, frames;
    private final int[] histogram = new int[97];
    static int peak(byte[] frame) {
        int p = 0;
        for (int i = 0; i + 1 < frame.length; i += 2)
            p = Math.max(p, Math.abs((frame[i + 1] << 8) | (frame[i] & 255)));
        return p;
    }
    private static int db(int p) {
        return p == 0 ? -96 : Math.max(-96, (int)Math.round(20 * Math.log10(p / 32768.0)));
    }
    int add(byte[] frame) {
        int value = peak(frame);
        peak = Math.max(peak, value);
        window = Math.max(window, value);
        histogram[db(value)+96]++;
        frames++;
        return value;
    }
    int takeWindow() {
        int result = db(window);
        window = 0;
        return result;
    }
    private int percentile(int fraction) {
        int n = 0;
        for (int i=0; i<histogram.length; ++i) {
            n += histogram[i];
            if (n*100 >= frames*fraction) return i-96;
        }
        return 0;
    }
    int score() {
        if (frames < 100 || peak < 32) return 0;
        int swing = percentile(95)-percentile(15);
        return swing >= 6 && percentile(95) >= -55 ? 1 + Math.min(30,swing) : 0;
    }
    String summary() {
        if (frames < 100) return "有效数据不足 1 秒";
        if (peak == 0) return "全静音，请检查麦克风开关";
        return "峰值 " + db(peak) + " dBFS · " + (score() > 0 ? "有明显起伏" : "变化不明显，请复测");
    }
}
