// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;

import java.io.File;

/**
 * The iPhone firmware configuration (tools/fwprep/install.go lists the same members).
 * Uses files/ directly.
 */
enum Device {
    PHONE("iPhone14,7", "iPhone 14", "iPhone", "iOS", "27.2.1", "24B156",
            "https://updates.cdn-apple.com/2026FallFCS/c88fcdd7-5c0b-4f57-81f3-42fc081327fc/"
                    + "iPhone14,7_27.2.1_24B156_Restore.ipsw",
            11435790353L,
            new String[] {"Firmware/all_flash/DeviceTree.d27ap.im4p", "141-09773-235.dmg.aea", "141-10327-223.dmg.aea"},
            new long[] {51588L, 2415919104L, 8388608000L},
            new long[] {14_487_942_246L, 6_388_701_698L, 10_000_000L, 10_000_000L, 300_000_000L},
            50_000_000_000L, 1170f / 2532f, 1170);

    /** The model, as fwprep's `-device` takes it, and what the guide calls the device and its system. */
    final String model, name, kind, system, version, build;
    final String ipswUrl;
    final long ipswSize;
    /** The IPSW's members the app downloads, the device tree first, with their sizes in the archive. */
    final String[] members;
    final long[] sizes;
    /**
     * FirmwareInstall's weights in step order (system, cryptex, cache, registry, data).
     * The cryptex estimate uses the phone's bytes written, excluding dyld symbols and atlas.
     * Unpacking now includes rebasing. Only the final patches remain in the cache step.
     */
    final long[] installWeights;
    /** Free storage the whole installation needs (Setup.storageNeededWhole). */
    final long storageNeeded;
    /** The panel's shape until the first frame says. */
    final float aspect;
    /** The panel's width in its own pixels, likewise. */
    final int panelWidth;

    Device(String model, String name, String kind, String system, String version, String build, String ipswUrl,
           long ipswSize, String[] members, long[] sizes, long[] installWeights, long storageNeeded, float aspect, int panelWidth) {
        this.model = model;
        this.name = name;
        this.kind = kind;
        this.system = system;
        this.version = version;
        this.build = build;
        this.ipswUrl = ipswUrl;
        this.ipswSize = ipswSize;
        this.members = members;
        this.sizes = sizes;
        this.installWeights = installWeights;
        this.storageNeeded = storageNeeded;
        this.aspect = aspect;
        this.panelWidth = panelWidth;
    }

    /** What is downloaded, in all. */
    long downloadTotal() {
        long n = 0;
        for (long s : sizes) n += s;
        return n;
    }

    boolean ios() {
        return true;
    }

    /** The device tree's file name (the download keeps the base name). */
    String deviceTree() {
        return members[0].substring(members[0].lastIndexOf('/') + 1);
    }

    /** Where this device's root, firmware and logs are. */
    File home(Context c) {
        return c.getFilesDir();
    }

    /** Whether this device's firmware is installed (Kernel.hasFirmware, makes no directory). */
    boolean installed(Context c) {
        return new File(c.getFilesDir(), "root/sbin/launchd").exists();
    }

    static int displayWidth(android.content.SharedPreferences prefs) {
        return PhoneDisplay.savedWidth(prefs.getInt(PhoneDisplay.WIDTH, PhoneDisplay.DEFAULT_WIDTH),
                prefs.getInt(PhoneDisplay.SCALE, PhoneDisplay.DEFAULT_SCALE),
                prefs.getBoolean(PhoneDisplay.WIDTH_CONFIRMED, false));
    }

    static boolean pixelPerfect(android.content.SharedPreferences prefs) {
        boolean nativeMode = displayWidth(prefs) == 360
                && prefs.getInt(PhoneDisplay.SCALE, PhoneDisplay.DEFAULT_SCALE) == 3;
        return prefs.getBoolean(PhoneDisplay.PIXEL_PERFECT, nativeMode);
    }

    /** Resolve the same physical panel for the settings preview and both guest renderers. */
    static PhoneDisplay phoneDisplay(Context c, int points, int quality) {
        android.hardware.display.DisplayManager dm = c.getSystemService(android.hardware.display.DisplayManager.class);
        android.view.Display d = dm == null ? null : dm.getDisplay(android.view.Display.DEFAULT_DISPLAY);
        android.view.Display.Mode mode = d == null ? null : d.getMode();
        int w = mode == null ? 1080 : mode.getPhysicalWidth();
        int h = mode == null ? 2424 : mode.getPhysicalHeight();
        android.os.PowerManager power = c.getSystemService(android.os.PowerManager.class);
        return new PhoneDisplay(points, quality, power != null && power.isPowerSaveMode(),
                Math.min(w, h), Math.max(w, h));
    }

    static Device current(Context c) {
        return PHONE;
    }
}
