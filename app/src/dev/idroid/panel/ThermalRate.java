// SPDX-License-Identifier: GPL-3.0-or-later
package dev.idroid.panel;

import android.os.PowerManager;

/** Optional guest pacing for sustained heat. The Android display mode stays untouched. */
final class ThermalRate {
    private boolean limited;

    void update(boolean enabled, int status) {
        if (!enabled || status <= PowerManager.THERMAL_STATUS_LIGHT) limited = false;
        else if (status >= PowerManager.THERMAL_STATUS_SEVERE) limited = true;
        // Hold the previous state at MODERATE to avoid alternating between rates.
    }

    float limit(float hz) {
        return limited ? Math.min(hz, 60f) : hz;
    }
}
