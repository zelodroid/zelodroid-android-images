package com.zelodroid.check;

import android.app.Activity;
import android.content.Context;
import android.os.Build;
import android.provider.Settings;
import android.webkit.WebSettings;

import org.json.JSONArray;
import org.json.JSONObject;

import java.lang.reflect.Method;
import java.util.Locale;
import java.util.TimeZone;
import java.util.regex.Pattern;

/**
 * The 18 "third-party ad SDK" checks, ported from the lab adsprobe app
 * (com.zelodroid.adsprobe): advertising ID, limit-ad-tracking, Play services,
 * installer and the device fingerprint an ad network reads before it scores an
 * impression.
 */
final class AdsSuite {
    private static final String[] SU_PATHS = {
            "/system/bin/su", "/system/xbin/su", "/sbin/su", "/su/bin/su",
    };

    private static final String[] QEMU_FILES = {
            "/dev/qemu_pipe", "/dev/goldfish_pipe", "/dev/socket/qemud",
            "/system/bin/qemud", "/sys/qemu_trace",
    };
    private static final String[] QEMU_PROPS = {
            "ro.kernel.qemu", "ro.boot.qemu", "ro.boot.qemu.avd_name",
            "init.svc.qemud", "qemu.hw.mainkeys", "ro.dalvik.vm.native.bridge",
    };

    private AdsSuite() {
    }

    static JSONObject collect(Activity activity) {
        JSONArray checks = new JSONArray();
        int flagged = 0;
        try {
            String gaid = "";
            boolean limit = true;
            try {
                Class<?> client = Class.forName("com.google.android.gms.ads.identifier.AdvertisingIdClient");
                Method getInfo = client.getMethod("getAdvertisingIdInfo", Context.class);
                Object info = getInfo.invoke(null, activity);
                gaid = String.valueOf(info.getClass().getMethod("getId").invoke(info));
                limit = (Boolean) info.getClass().getMethod("isLimitAdTrackingEnabled").invoke(info);
            } catch (Throwable error) {
                gaid = "error: " + error.getClass().getSimpleName();
            }
            boolean gaidValid = Pattern.matches(
                    "[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}",
                    gaid);
            flagged += add(checks, "ads.gaid", "high", !gaidValid, gaid);
            flagged += add(checks, "ads.limit_ad_tracking", "high", limit, "limit=" + limit);

            String gmsVersion = "";
            try {
                gmsVersion = activity.getPackageManager().getPackageInfo("com.google.android.gms", 0).versionName;
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "ads.play_services", "high", gmsVersion.isEmpty(), gmsVersion);

            boolean playStore;
            try {
                activity.getPackageManager().getPackageInfo("com.android.vending", 0);
                playStore = true;
            } catch (Throwable error) {
                playStore = false;
            }
            flagged += add(checks, "ads.play_store", "high", !playStore, "");

            String installer = null;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                try {
                    installer = activity.getPackageManager().getInstallSourceInfo(activity.getPackageName())
                            .getInstallingPackageName();
                } catch (Throwable ignored) {
                }
            }
            flagged += add(checks, "ads.installer", "high", installer == null, String.valueOf(installer));

            String androidId = Settings.Secure.getString(
                    activity.getContentResolver(), Settings.Secure.ANDROID_ID);
            boolean androidIdValid = androidId != null && Pattern.matches("[0-9a-fA-F]{16}", androidId);
            flagged += add(checks, "ads.android_id", "medium", !androidIdValid, String.valueOf(androidId));

            flagged += add(checks, "ads.build_fingerprint", "high",
                    Build.FINGERPRINT.contains("test-keys") || Build.FINGERPRINT.contains("redroid"),
                    Build.FINGERPRINT);
            flagged += add(checks, "ads.build_hardware", "high",
                    "redroid".equals(Build.HARDWARE), Build.HARDWARE);

            String qemu = qemuProps();
            flagged += add(checks, "ads.emulator_props", "high", !qemu.isEmpty(), qemu);
            flagged += add(checks, "ads.emulator_files", "high", Probes.anyExists(QEMU_FILES), Probes.existing(QEMU_FILES));

            flagged += add(checks, "ads.root_su", "high", Probes.anyExists(SU_PATHS), Probes.existing(SU_PATHS));
            boolean magisk;
            try {
                activity.getPackageManager().getPackageInfo("com.topjohnwu.magisk", 0);
                magisk = true;
            } catch (Throwable error) {
                magisk = false;
            }
            flagged += add(checks, "ads.magisk_pkg", "high", magisk, "");

            String maps = Probes.readViaOs("/proc/self/maps");
            flagged += add(checks, "ads.hook_maps", "high",
                    maps.contains("lspd") || maps.contains("zygisk"),
                    Probes.firstMatchAny(maps, "lspd", "zygisk"));

            String ua = "";
            try {
                ua = WebSettings.getDefaultUserAgent(activity);
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "ads.webview_ua", "medium",
                    !ua.contains("Android") || ua.contains("goldfish")
                            || ua.contains("sdk_gphone") || ua.contains("ranchu"),
                    ua);

            String locale = Locale.getDefault().toString() + " / " + TimeZone.getDefault().getID();
            flagged += add(checks, "ads.locale_timezone", "low", false, locale);

            String screen = activity.getResources().getDisplayMetrics().widthPixels + "x"
                    + activity.getResources().getDisplayMetrics().heightPixels + " @"
                    + activity.getResources().getDisplayMetrics().densityDpi;
            flagged += add(checks, "ads.screen", "low", false, screen);

            int sensors = 0;
            try {
                android.hardware.SensorManager sm =
                        (android.hardware.SensorManager) activity.getSystemService(Activity.SENSOR_SERVICE);
                sensors = sm == null ? 0 : sm.getSensorList(android.hardware.Sensor.TYPE_ALL).size();
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "ads.sensors", "medium", sensors == 0, "count=" + sensors);

            flagged += add(checks, "ads.vpn", "medium", Probes.vpnActive(activity), "");
        } catch (Throwable error) {
            // keep the partial report
        }
        return Suites.summary(checks, flagged, true);
    }

    private static int add(JSONArray checks, String id, String severity, boolean flagged, String detail) {
        try {
            JSONObject check = new JSONObject();
            check.put("id", id);
            check.put("severity", severity);
            check.put("flagged", flagged);
            check.put("detail", detail == null ? "" : detail);
            check.put("verdict", flagged ? Disposition.of(id) : "ok");
            checks.put(check);
        } catch (Throwable ignored) {
        }
        return flagged ? 1 : 0;
    }

    private static String qemuProps() {
        StringBuilder out = new StringBuilder();
        for (String key : QEMU_PROPS) {
            String value = Probes.prop(key);
            if (value.isEmpty() || "0".equals(value) || "false".equals(value) || "no".equals(value)) {
                continue;
            }
            out.append(out.length() == 0 ? "" : ", ").append(key).append('=').append(value);
        }
        return out.toString();
    }
}
