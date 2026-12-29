package com.gprocontrol.ble;

public class MicLevelsTest {
    public static void main(String[] args) {
        byte[] data = new byte[960];
        MicLevels silence = new MicLevels(), constant = new MicLevels(), variable = new MicLevels();
        for (int i=0;i<400;i++) {
            data[1] = 0;
            silence.add(data);
            data[1] = 32;
            constant.add(data);
            if (i < 200) data[1] = 0;
            variable.add(data);
        }
        assert silence.score()==0 && silence.takeWindow()==-96 && silence.summary().contains("全静音");
        assert constant.score()==0 && constant.takeWindow()==-12;
        assert variable.score()>0 && variable.takeWindow()==-12;
        assert variable.takeWindow()==-96;
        data[1] = -128;
        assert MicLevels.peak(data)==32768;
        data[0] = -1; data[1] = -1;
        assert MicLevels.peak(data)==1;
        System.out.println("PASS: silence, constant input, changing signal, meter reset, signed PCM extrema");
    }
}
