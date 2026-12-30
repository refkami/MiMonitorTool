package com.gprocontrol.ble;

import android.app.Activity;
import android.app.AlertDialog;
import android.os.SystemClock;
import android.view.View;
import android.view.WindowManager;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;

/** Foreground-only test. No sockets, raw files or audio playback. */
final class MicCheck {
    private final Activity activity;
    private final AlertDialog dialog;
    private final TextView message;
    private final ProgressBar meter;
    private volatile boolean cancelled;

    MicCheck(Activity activity) {
        this.activity = activity;
        LinearLayout panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        int pad = (int)(24 * activity.getResources().getDisplayMetrics().density);
        panel.setPadding(pad, pad / 2, pad, pad / 2);
        message = new TextView(activity);
        message.setTextSize(18);
        message.setText("每轮先安静 1 秒，再对显示器说“一二三”。声音不保存、不发送。");
        meter = new ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal);
        meter.setMax(72);
        panel.addView(message);
        panel.addView(meter);
        dialog = new AlertDialog.Builder(activity).setView(panel).setTitle("机身麦克风自检 · 两轮各 4 秒")
                .setNegativeButton("停止", null).create();
        dialog.setOnDismissListener(d -> cancelled = true);
        dialog.getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON | WindowManager.LayoutParams.FLAG_SECURE);
    }

    void show() {
        dialog.show();
        new Thread(this::run, "mic-local-check").start();
    }

    void close() {
        cancelled = true;
        dialog.dismiss();
    }

    private void run() {
        StringBuilder lines = new StringBuilder();
        int best = 0, bestScore = 0;
        for (int source : new int[]{MicCapture.VOICE, MicCapture.STANDARD}) {
            if (cancelled || MicService.armed) return;
            MicLevels levels = new MicLevels();
            String label = MicCapture.name(source);
            long start = SystemClock.elapsedRealtime();
            long[] next = {0};
            try {
                MicCapture.read(activity, source,
                        () -> cancelled || MicService.armed || SystemClock.elapsedRealtime()-start >= 4000,
                        pcm -> {
                            levels.add(pcm);
                            long elapsed = SystemClock.elapsedRealtime()-start;
                            if (elapsed < next[0]) return;
                            next[0] = elapsed + 100;
                            int db = levels.takeWindow();
                            String text = label + " · 机身输入 · " + db + " dBFS\n" +
                                    (elapsed < 1000 ? "先保持安静" : "现在请说“一二三”") +
                                    "  ·  剩余 " + Math.max(1, 4-elapsed/1000) + " 秒";
                            activity.runOnUiThread(() -> {
                                if (cancelled) return;
                                message.setText(text);
                                meter.setProgress(Math.max(0, db+72));
                            });
                        });
                lines.append(label).append("：").append(levels.summary()).append('\n');
                int score = levels.score();
                if (score > bestScore) {
                    bestScore = score;
                    best = source;
                }
            } catch (MicCapture.Unavailable e) {
                lines.append(label).append("：").append(e.getMessage()).append('\n');
                if (e.getMessage().startsWith("M01")) break;
            } catch (SecurityException denied) {
                lines.append("M09 · 录音权限受限\n");
                break;
            } catch (Exception e) {
                lines.append(label).append("：M10 · ").append(e.getClass().getSimpleName()).append('\n');
            }
        }
        int selected = best;
        activity.runOnUiThread(() -> {
            if (cancelled || !dialog.isShowing()) return;
            if (selected != 0) {
                activity.getSharedPreferences("mic", Activity.MODE_PRIVATE).edit().putInt("source", selected).apply();
                lines.append("已选用").append(MicCapture.name(selected)).append("。请继续验证电脑端录音。");
            } else lines.append("未确认有效输入。请检查隐私开关和系统占用。");
            dialog.setTitle("自检结束 · 已停止采集");
            message.setText(lines.toString());
            meter.setVisibility(View.GONE);
            dialog.getButton(AlertDialog.BUTTON_NEGATIVE).setText("完成");
        });
    }
}
