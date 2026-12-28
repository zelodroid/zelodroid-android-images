package com.zelodroid.check;

import android.app.Activity;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorManager;
import android.hardware.camera2.CameraManager;
import android.nfc.NfcAdapter;
import android.os.Build;
import android.provider.Settings;
import android.telephony.TelephonyManager;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.Locale;
import java.util.Map;

/**
 * The 27 lighter "ad / anti-fraud SDK" checks, ported from the lab detect app
 * (com.zelodroid.detect). Every check is what a normal app can read without root.
 */
final class DetectSuite {
    private static final String[] CPU_TOKENS = {"qemu", "goldfish", "ranchu", "virtual cpu"};
    private static final String[] KERNEL_TOKENS = {"redroid", "goldfish", "qemu", "ranchu", "azure", "ubuntu"};

    private DetectSuite() {
    }

    static JSONObject collect(Activity activity) {
        JSONArray checks = new JSONArray();
        int flagged = 0;
        try {
            Map<String, String> props = Probes.readAllProps();

            // ---- root / Magisk -------------------------------------------------
            flagged += add(checks, "root.su_paths", Probes.anyExists(Probes.SU_PATHS), Probes.existing(Probes.SU_PATHS));

            String mountinfo = Probes.readTextFile("/proc/self/mountinfo");
            flagged += add(checks, "root.magisk_mount",
                    mountinfo.contains("magisk") || mountinfo.contains(".magisk"),
                    Probes.firstMatch(mountinfo, "magisk"));

            flagged += add(checks, "root.magisk_pkg", Probes.installed(activity, "com.topjohnwu.magisk"), "");
            flagged += add(checks, "root.lsposed_pkg", Probes.installed(activity, "org.lsposed.manager"), "");

            String maps = Probes.readTextFile("/proc/self/maps");
            flagged += add(checks, "hook.lspd_maps",
                    maps.contains("lspd") || maps.contains("zygisk"), Probes.firstMatch(maps, "lspd"));
            flagged += add(checks, "hook.xposed_class",
                    Probes.classPresent("de.robv.android.xposed.XposedBridge"), "");

            // ---- emulator / container -----------------------------------------
            String qemu = "";
            for (String key : Probes.QEMU_PROPS) {
                String value = Probes.prop(props, key);
                // "0", "false" and "no" are the safe values the identity scrub writes.
                if (value.isEmpty() || "0".equals(value) || "false".equals(value) || "no".equals(value)) {
                    continue;
                }
                qemu += (qemu.isEmpty() ? "" : ", ") + key + "=" + value;
            }
            flagged += add(checks, "emu.qemu_props", !qemu.isEmpty(), qemu);
            flagged += add(checks, "emu.qemu_files", Probes.anyExists(Probes.QEMU_FILES), Probes.existing(Probes.QEMU_FILES));

            String cpuinfo = Probes.readTextFile("/proc/cpuinfo").toLowerCase(Locale.US);
            String cpuHit = Probes.tokenHit(cpuinfo, CPU_TOKENS);
            flagged += add(checks, "emu.cpuinfo", !cpuHit.isEmpty(), cpuHit);

            String kernel = Probes.readTextFile("/proc/version");
            String kernelHit = Probes.tokenHit(kernel.toLowerCase(Locale.US), KERNEL_TOKENS);
            // The identity service binds the fake kernel after boot_completed;
            // retry briefly so an early launch samples the final state.
            for (int tries = 0; tries < 3 && !kernelHit.isEmpty(); tries++) {
                try {
                    Thread.sleep(5000);
                } catch (InterruptedException interrupted) {
                    Thread.currentThread().interrupt();
                    break;
                }
                kernel = Probes.readTextFile("/proc/version");
                kernelHit = Probes.tokenHit(kernel.toLowerCase(Locale.US), KERNEL_TOKENS);
            }
            flagged += add(checks, "emu.kernel", !kernelHit.isEmpty(), kernelHit);

            flagged += add(checks, "emu.build_hardware",
                    "redroid".equals(Build.HARDWARE), Build.HARDWARE);

            String host = Probes.nullToEmpty(Build.HOST);
            flagged += add(checks, "emu.build_host",
                    host.contains("build1") || host.isEmpty(), host);
            String user = Probes.nullToEmpty(Build.USER);
            flagged += add(checks, "emu.build_user",
                    user.equals("frank") || user.isEmpty(), user);

            flagged += add(checks, "root.build_tags",
                    Probes.nullToEmpty(Build.TAGS).contains("test-keys"), Build.TAGS);
            flagged += add(checks, "root.debuggable",
                    "1".equals(Probes.prop(props, "ro.debuggable")), Probes.prop(props, "ro.debuggable"));
            flagged += add(checks, "root.secure",
                    "0".equals(Probes.prop(props, "ro.secure")), Probes.prop(props, "ro.secure"));

            int sensors = 0;
            try {
                SensorManager sm = (SensorManager) activity.getSystemService(Activity.SENSOR_SERVICE);
                sensors = sm == null ? 0 : sm.getSensorList(Sensor.TYPE_ALL).size();
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "emu.sensors", sensors == 0, "count=" + sensors);

            int cameraIds = -1;
            try {
                CameraManager cm = (CameraManager) activity.getSystemService(Activity.CAMERA_SERVICE);
                cameraIds = cm == null ? -1 : cm.getCameraIdList().length;
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "emu.camera", cameraIds <= 0, "ids=" + cameraIds);

            int simState = -1;
            boolean telephonyFeature = false;
            try {
                PackageManager pm = activity.getPackageManager();
                telephonyFeature = pm.hasSystemFeature(PackageManager.FEATURE_TELEPHONY);
                TelephonyManager tm = (TelephonyManager) activity.getSystemService(Activity.TELEPHONY_SERVICE);
                if (tm != null) {
                    simState = tm.getSimState();
                }
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "emu.telephony",
                    !telephonyFeature || simState == 1,
                    "feature=" + telephonyFeature + ", sim=" + simState);

            boolean nfcAdapter;
            try {
                nfcAdapter = NfcAdapter.getDefaultAdapter(activity) != null;
            } catch (Throwable error) {
                nfcAdapter = false;
            }
            flagged += add(checks, "emu.nfc", !nfcAdapter, "adapter=" + nfcAdapter);

            String interfaces = Probes.interfaceList();
            flagged += add(checks, "net.interfaces",
                    interfaces.contains("eth0") && !interfaces.contains("wlan0"), interfaces);

            String cgroup = Probes.readTextFile("/proc/self/cgroup");
            flagged += add(checks, "container.cgroup",
                    cgroup.contains("docker") || cgroup.contains("lxc") || cgroup.contains("kubepods"),
                    Probes.firstMatch(cgroup, "docker"));

            flagged += add(checks, "container.overlay",
                    mountinfo.contains("overlay2") || mountinfo.contains("overlay "),
                    Probes.firstMatch(mountinfo, "overlay"));

            String installer = null;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                try {
                    installer = activity.getPackageManager()
                            .getInstallSourceInfo(activity.getPackageName())
                            .getInstallingPackageName();
                } catch (Throwable ignored) {
                }
            } else {
                try {
                    installer = activity.getPackageManager()
                            .getInstallerPackageName(activity.getPackageName());
                } catch (Throwable ignored) {
                }
            }
            flagged += add(checks, "installer.sideload", installer == null, String.valueOf(installer));

            String proxy = System.getProperty("http.proxyHost");
            flagged += add(checks, "net.proxy", proxy != null && !proxy.isEmpty(), String.valueOf(proxy));

            int adb = -1;
            int dev = -1;
            try {
                adb = Settings.Global.getInt(activity.getContentResolver(), Settings.Global.ADB_ENABLED, -1);
                dev = Settings.Global.getInt(activity.getContentResolver(),
                        Settings.Global.DEVELOPMENT_SETTINGS_ENABLED, -1);
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "debug.adb", adb == 1, "adb_enabled=" + adb);
            flagged += add(checks, "debug.developer", dev == 1, "dev_settings=" + dev);
        } catch (Throwable error) {
            // keep the partial report
        }
        return Suites.summary(checks, flagged, false);
    }

    private static int add(JSONArray checks, String id, boolean flagged, String detail) {
        try {
            JSONObject check = new JSONObject();
            check.put("id", id);
            check.put("flagged", flagged);
            check.put("detail", detail == null ? "" : detail);
            check.put("verdict", flagged ? Disposition.of(id) : "ok");
            checks.put(check);
        } catch (Throwable ignored) {
        }
        return flagged ? 1 : 0;
    }
}
