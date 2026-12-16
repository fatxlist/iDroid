// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.util.Log;

/** Plays iOS's haptic events on the Pixel 10 vibrator motor. */
@SuppressWarnings("deprecation")
class Haptics implements HapticDetector.Sink {
    static final String TAG = "iDroidHaptic";
    /** iOS's taps up to here are dull ones, above sharp: the middle of its 80 to 300 Hz. */
    private static final float SHARP_HZ = 180;
    private static final int[] TAP_EFFECTS = {
        VibrationEffect.EFFECT_TICK, VibrationEffect.EFFECT_CLICK, VibrationEffect.EFFECT_HEAVY_CLICK
    };
    private static final int LONG_MS = 10_000;  // a vibration's pulse, renewed before it ends
    // Not touch feedback, which Android's own setting turns off: iOS has its settings.
    private static final AudioAttributes ATTRIBUTES = new AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME)
            .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();

    private final Vibrator vibrator;
    private final boolean amplitude, primitives;
    private final int[] tapSupport;
    private long until;      // when the vibration under way ends by itself; 0: none
    private int amplitudeNow;

    static Haptics of(Context c) {
        return new Haptics(c);
    }

    Haptics(Context c) {
        vibrator = (Vibrator) c.getSystemService(Context.VIBRATOR_SERVICE);
        amplitude = vibrator.hasAmplitudeControl();
        primitives = vibrator.areAllPrimitivesSupported(
                VibrationEffect.Composition.PRIMITIVE_CLICK, VibrationEffect.Composition.PRIMITIVE_TICK);
        tapSupport = amplitude && !primitives ? vibrator.areEffectsSupported(TAP_EFFECTS) : null;
    }

    private void play(VibrationEffect e) {
        try {
            vibrator.vibrate(e, ATTRIBUTES);
        } catch (RuntimeException x) {
            Log.w(TAG, "vibrate", x);
        }
    }

    private static int amplitude(float strength) {
        return Math.max(1, Math.min(255, Math.round(255 * felt(strength))));
    }

    /**
     * The strength played for one iOS asks for. iOS's light taps (the keyboard's, a switch's) come
     * out of the detector at a few percent of full scale, which a Galaxy S24 Ultra's motor plays
     * below what a hand feels (logcat: TICK at scale 0.05, finished, not felt). A floor of 0.3
     * and a square root keep the order of strengths and make the lightest one felt.
     */
    static float felt(float strength) {
        float s = Math.max(0, Math.min(1, strength));
        return 0.3f + 0.7f * (float) Math.sqrt(s);
    }

    @Override
    public void tap(float strength, float hz) {
        boolean sharp = hz >= SHARP_HZ;
        if (primitives) {
            play(VibrationEffect.startComposition().addPrimitive(sharp && strength < 0.5f
                    ? VibrationEffect.Composition.PRIMITIVE_TICK : VibrationEffect.Composition.PRIMITIVE_CLICK,
                    felt(strength)).compose());
            return;
        }
        int tap = strength < 0.45f ? 0 : strength < 0.85f ? 1 : 2;
        if (!amplitude || (tapSupport != null && tapSupport[tap] == Vibrator.VIBRATION_EFFECT_SUPPORT_YES)) {
            play(VibrationEffect.createPredefined(TAP_EFFECTS[tap]));
            return;
        }
        if (amplitude) {
            play(VibrationEffect.createOneShot(sharp ? 8 : 12, amplitude(strength)));
        } else {
            play(VibrationEffect.createOneShot(Math.round(8 + 14 * strength), VibrationEffect.DEFAULT_AMPLITUDE));
        }
    }

    @Override
    public void sustain(float strength, float hz) {
        long now = SystemClock.uptimeMillis();
        int a = amplitude ? amplitude(strength) : VibrationEffect.DEFAULT_AMPLITUDE;
        // What plays already, and until after the detector's next word, is left alone: each pulse
        // starts the motor anew.
        if (a == amplitudeNow && until - now > 2 * HapticDetector.AGAIN_MS) return;
        play(VibrationEffect.createOneShot(LONG_MS, a));
        amplitudeNow = a;
        until = now + LONG_MS;
    }

    @Override
    public void sustainEnd() {
        if (until != 0) vibrator.cancel();
        until = 0;
    }
}
