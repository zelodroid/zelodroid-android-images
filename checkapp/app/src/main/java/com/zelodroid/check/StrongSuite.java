package com.zelodroid.check;

import android.app.Activity;
import android.content.pm.PackageManager;
import android.hardware.Sensor;
import android.hardware.SensorManager;
import android.hardware.camera2.CameraManager;
import android.media.MediaDrm;
import android.nfc.NfcAdapter;
import android.os.Build;
import android.provider.Settings;
import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;
import android.system.Os;
import android.telephony.TelephonyManager;

import org.json.JSONArray;
import org.json.JSONObject;

import java.net.InetSocketAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.security.KeyPairGenerator;
import java.security.KeyStore;
import java.security.cert.Certificate;
import java.security.cert.X509Certificate;
import java.util.Locale;
import java.util.UUID;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The 36 strongest in-process SDK checks, ported from the lab strongdetect app
 * (com.zelodroid.strongdetect): Java, JNI libc, raw syscall, keystore
 * attestation, Widevine, debugger and VPN probes with a severity per check.
 */
final class StrongSuite {
    private static final String WIDEVINE_UUID = "edef8ba9-79d6-4ace-a3c8-27dcd51d21ed";

    private static final String[] CPU_TOKENS = {
            "qemu", "goldfish", "ranchu", "kvm", "hypervisor",
    };

    private static final String[] KERNEL_TOKENS = {
            "azure", "ubuntu", "docker", "container", "redroid",
    };

    private StrongSuite() {
    }

    static JSONObject collect(Activity activity) {
        JSONArray checks = new JSONArray();
        int flagged = 0;
        try {
            String libcMount = Probes.nullToEmpty(Native.readLibc("/proc/self/mountinfo"));
            String syscallMount = Probes.nullToEmpty(Native.readSyscall("/proc/self/mountinfo"));
            String libcMaps = Probes.nullToEmpty(Native.readLibc("/proc/self/maps"));
            String syscallMaps = Probes.nullToEmpty(Native.readSyscall("/proc/self/maps"));
            String childMount = Probes.readViaCat("/proc/" + android.os.Process.myPid() + "/mountinfo");

            // ---- root / hooking ------------------------------------------------
            flagged += add(checks, "root.su_paths", "high", Probes.anyExists(Probes.SU_PATHS), Probes.existing(Probes.SU_PATHS));
            flagged += add(checks, "root.magisk_mount", "high",
                    libcMount.toLowerCase(Locale.US).contains("magisk"),
                    Probes.firstMatch(libcMount, "magisk"));
            flagged += add(checks, "root.magisk_pkg", "high", Probes.installed(activity, "com.topjohnwu.magisk"), "");
            flagged += add(checks, "root.lsposed_pkg", "high", Probes.installed(activity, "org.lsposed.manager"), "");
            flagged += add(checks, "root.hma_pkg", "medium", Probes.installed(activity, "com.tsng.hidemyapplist"), "");
            flagged += add(checks, "hook.lspd_maps_libc", "high",
                    libcMaps.contains("lspd") || libcMaps.contains("zygisk"),
                    Probes.firstMatchAny(libcMaps, "lspd", "zygisk"));
            flagged += add(checks, "hook.lspd_maps_syscall", "high",
                    syscallMaps.contains("lspd") || syscallMaps.contains("zygisk"),
                    Probes.firstMatchAny(syscallMaps, "lspd", "zygisk"));
            flagged += add(checks, "hook.xposed_class", "high",
                    Probes.classPresent("de.robv.android.xposed.XposedBridge"), "");
            flagged += add(checks, "hook.frida_port", "medium", fridaListening(), "");
            int tracer = tracerPid();
            flagged += add(checks, "hook.tracer_pid", "high", tracer > 0, "TracerPid=" + tracer);

            // ---- emulator / container -----------------------------------------
            String qemu = Probes.qemuProps();
            flagged += add(checks, "emu.qemu_props", "high", !qemu.isEmpty(), qemu);
            flagged += add(checks, "emu.qemu_files", "high", Probes.anyExists(Probes.QEMU_FILES), Probes.existing(Probes.QEMU_FILES));
            String cpuinfo = Probes.nullToEmpty(Native.readLibc("/proc/cpuinfo")).toLowerCase(Locale.US);
            String cpuHit = Probes.tokenHit(cpuinfo, CPU_TOKENS);
            flagged += add(checks, "emu.cpuinfo", "high", !cpuHit.isEmpty(), cpuHit);
            String kernel = Probes.nullToEmpty(Native.readLibc("/proc/version"));
            String kernelHit = Probes.tokenHit(kernel.toLowerCase(Locale.US), KERNEL_TOKENS);
            flagged += add(checks, "emu.kernel_tokens", "high", !kernelHit.isEmpty(), kernelHit);
            String release = "";
            try {
                release = Os.uname().release;
            } catch (Throwable ignored) {
            }
            boolean unameMismatch = !release.isEmpty() && !kernel.contains(release);
            flagged += add(checks, "emu.uname_mismatch", "medium", unameMismatch,
                    "uname=" + release + " proc=" + Probes.firstMatch(kernel, "Linux version"));
            flagged += add(checks, "emu.build_hardware", "high", "redroid".equals(Build.HARDWARE), Build.HARDWARE);
            String host = Probes.nullToEmpty(Build.HOST);
            flagged += add(checks, "emu.build_host", "high", host.contains("build1") || host.isEmpty(), host);
            String user = Probes.nullToEmpty(Build.USER);
            flagged += add(checks, "emu.build_user", "high", user.equals("frank") || user.isEmpty(), user);
            flagged += add(checks, "root.build_tags", "high",
                    Probes.nullToEmpty(Build.TAGS).contains("test-keys"), Build.TAGS);
            flagged += add(checks, "root.debuggable", "high",
                    "1".equals(Probes.prop("ro.debuggable")), Probes.prop("ro.debuggable"));
            flagged += add(checks, "root.secure", "high", "0".equals(Probes.prop("ro.secure")), Probes.prop("ro.secure"));
            String cgroup = Probes.nullToEmpty(Native.readLibc("/proc/self/cgroup"));
            flagged += add(checks, "container.cgroup", "high",
                    cgroup.contains("docker") || cgroup.contains("lxc") || cgroup.contains("kubepods"),
                    Probes.firstMatchAny(cgroup, "docker", "lxc", "kubepods"));
            flagged += add(checks, "container.overlay_libc", "high",
                    libcMount.contains("overlay2") || libcMount.contains("overlay "),
                    Probes.firstMatch(libcMount, "overlay"));
            flagged += add(checks, "container.overlay_syscall", "high",
                    syscallMount.contains("overlay2") || syscallMount.contains("overlay "),
                    Probes.firstMatch(syscallMount, "overlay"));
            flagged += add(checks, "container.overlay_child", "medium",
                    childMount.contains("overlay2") || childMount.contains("overlay "),
                    Probes.firstMatch(childMount, "overlay"));

            // ---- hardware / identity ------------------------------------------
            int sensors = 0;
            try {
                SensorManager sm = (SensorManager) activity.getSystemService(Activity.SENSOR_SERVICE);
                sensors = sm == null ? 0 : sm.getSensorList(Sensor.TYPE_ALL).size();
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "emu.sensors", "medium", sensors == 0, "count=" + sensors);

            int cameraIds = -1;
            try {
                CameraManager cm = (CameraManager) activity.getSystemService(Activity.CAMERA_SERVICE);
                cameraIds = cm == null ? -1 : cm.getCameraIdList().length;
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "emu.camera", "medium", cameraIds <= 0, "ids=" + cameraIds);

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
            flagged += add(checks, "emu.telephony", "medium", !telephonyFeature || simState == 1,
                    "feature=" + telephonyFeature + ", sim=" + simState);

            boolean nfc;
            try {
                nfc = NfcAdapter.getDefaultAdapter(activity) != null;
            } catch (Throwable error) {
                nfc = false;
            }
            flagged += add(checks, "emu.nfc", "medium", !nfc, "adapter=" + nfc);

            String installer = null;
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                try {
                    installer = activity.getPackageManager().getInstallSourceInfo(activity.getPackageName())
                            .getInstallingPackageName();
                } catch (Throwable ignored) {
                }
            } else {
                try {
                    installer = activity.getPackageManager().getInstallerPackageName(activity.getPackageName());
                } catch (Throwable ignored) {
                }
            }
            flagged += add(checks, "installer.sideload", "high", installer == null, String.valueOf(installer));

            String proxy = System.getProperty("http.proxyHost");
            flagged += add(checks, "net.proxy", "medium", proxy != null && !proxy.isEmpty(), String.valueOf(proxy));
            flagged += add(checks, "net.vpn", "medium", Probes.vpnActive(activity), "");

            int adb = -1;
            int dev = -1;
            try {
                adb = Settings.Global.getInt(activity.getContentResolver(), Settings.Global.ADB_ENABLED, -1);
                dev = Settings.Global.getInt(activity.getContentResolver(), Settings.Global.DEVELOPMENT_SETTINGS_ENABLED, -1);
            } catch (Throwable ignored) {
            }
            flagged += add(checks, "debug.adb", "high", adb == 1, "adb_enabled=" + adb);
            flagged += add(checks, "debug.developer", "medium", dev == 1, "dev_settings=" + dev);

            // ---- strong attestation -------------------------------------------
            String keyLevel = attestationLevel();
            boolean keyStrong = "TrustedEnvironment".equals(keyLevel) || "StrongBox".equals(keyLevel);
            flagged += add(checks, "attest.keystore_level", "high", !keyStrong, keyLevel);

            String widevine = widevineLevel();
            flagged += add(checks, "attest.widevine", "high", !"L1".equals(widevine), widevine);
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

    private static int tracerPid() {
        Matcher matcher = Pattern.compile("TracerPid:\\s*(\\d+)")
                .matcher(Probes.nullToEmpty(Native.readLibc("/proc/self/status")));
        return matcher.find() ? Integer.parseInt(matcher.group(1)) : 0;
    }

    private static boolean fridaListening() {
        try (Socket socket = new Socket()) {
            socket.connect(new InetSocketAddress("127.0.0.1", 27042), 150);
            return true;
        } catch (Throwable ignored) {
            return false;
        }
    }

    private static String attestationLevel() {
        try {
            KeyStore keyStore = KeyStore.getInstance("AndroidKeyStore");
            keyStore.load(null);
            KeyPairGenerator generator = KeyPairGenerator.getInstance(
                    KeyProperties.KEY_ALGORITHM_EC, "AndroidKeyStore");
            generator.initialize(new KeyGenParameterSpec.Builder(
                    "zelo_check_attest", KeyProperties.PURPOSE_SIGN)
                    .setDigests(KeyProperties.DIGEST_SHA256)
                    .setAttestationChallenge("zelodroid".getBytes(StandardCharsets.UTF_8))
                    .build());
            generator.generateKeyPair();
            Certificate[] chain = keyStore.getCertificateChain("zelo_check_attest");
            if (chain == null || chain.length == 0) {
                return "no certificate chain";
            }
            X509Certificate leaf = (X509Certificate) chain[0];
            byte[] extension = leaf.getExtensionValue("1.3.6.1.4.1.11129.2.1.17");
            if (extension == null) {
                return "no attestation extension";
            }
            int level = attestationSecurityLevel(extension);
            switch (level) {
                case 0:
                    return "Software";
                case 1:
                    return "TrustedEnvironment";
                case 2:
                    return "StrongBox";
                default:
                    return "unknown(" + level + ")";
            }
        } catch (Throwable error) {
            return "error: " + error.getClass().getSimpleName();
        }
    }

    /** KeyDescription ::= SEQUENCE { INTEGER version, ENUMERATED securityLevel, ... } */
    private static int attestationSecurityLevel(byte[] extension) {
        int[] position = {0};
        byte[] octets = derValue(extension, position);
        int[] inner = {0};
        byte[] keyDescription = derValue(octets, inner);
        if (keyDescription == null) {
            return -1;
        }
        int[] cursor = {0};
        derValue(keyDescription, cursor);            // attestationVersion
        byte[] level = derValue(keyDescription, cursor); // attestationSecurityLevel
        return level == null || level.length == 0 ? -1 : level[0] & 0xff;
    }

    private static byte[] derValue(byte[] data, int[] position) {
        try {
            int offset = position[0];
            offset++; // tag
            int length = data[offset++] & 0xff;
            if (length == 0x81) {
                length = data[offset++] & 0xff;
            } else if (length == 0x82) {
                length = ((data[offset] & 0xff) << 8) | (data[offset + 1] & 0xff);
                offset += 2;
            } else if (length > 0x80) {
                return null;
            }
            byte[] value = new byte[length];
            System.arraycopy(data, offset, value, 0, length);
            position[0] = offset + length;
            return value;
        } catch (Throwable error) {
            return null;
        }
    }

    private static String widevineLevel() {
        MediaDrm drm = null;
        try {
            drm = new MediaDrm(UUID.fromString(WIDEVINE_UUID));
            return Probes.nullToEmpty(drm.getPropertyString("securityLevel"));
        } catch (Throwable error) {
            return "error: " + error.getClass().getSimpleName();
        } finally {
            if (drm != null) {
                try {
                    drm.release();
                } catch (Throwable ignored) {
                }
            }
        }
    }
}
