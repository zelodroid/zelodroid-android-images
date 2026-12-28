package com.zelodroid.check;

import android.content.Context;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.system.Os;
import android.system.OsConstants;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.InputStreamReader;
import java.net.NetworkInterface;
import java.nio.charset.StandardCharsets;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Enumeration;
import java.util.HashMap;
import java.util.Locale;
import java.util.Map;
import java.util.TimeZone;

/** Shared read-only probes: everything here is what a normal app can read without root. */
final class Probes {
    static final String[] SU_PATHS = {
            "/system/bin/su", "/system/xbin/su", "/sbin/su", "/system/sbin/su",
            "/su/bin/su", "/magisk/.core/bin/su",
    };

    static final String[] QEMU_FILES = {
            "/dev/qemu_pipe", "/dev/goldfish_pipe", "/dev/socket/qemud",
            "/system/bin/qemud", "/system/lib64/libc_malloc_debug_qemu.so",
            "/sys/qemu_trace",
    };

    static final String[] QEMU_PROPS = {
            "ro.kernel.qemu", "ro.boot.qemu", "ro.boot.qemu.avd_name",
            "init.svc.qemud", "qemu.hw.mainkeys", "ro.enable.native.bridge.exec",
            "ro.dalvik.vm.native.bridge",
    };

    private Probes() {
    }

    static String prop(String key) {
        try {
            Class<?> properties = Class.forName("android.os.SystemProperties");
            Object value = properties.getMethod("get", String.class).invoke(null, key);
            return value == null ? "" : value.toString();
        } catch (Throwable error) {
            return "";
        }
    }

    static Map<String, String> readAllProps() {
        Map<String, String> props = new HashMap<>();
        try {
            Process process = Runtime.getRuntime().exec("getprop");
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = reader.readLine()) != null) {
                    int sep = line.indexOf("]: [");
                    if (!line.startsWith("[") || sep < 1 || !line.endsWith("]")) {
                        continue;
                    }
                    props.put(line.substring(1, sep), line.substring(sep + 4, line.length() - 1));
                }
            }
            process.waitFor();
        } catch (Throwable ignored) {
        }
        return props;
    }

    static String prop(Map<String, String> props, String key) {
        String value = props.get(key);
        return value == null ? "" : value;
    }

    static String readTextFile(String path) {
        try (BufferedReader reader = new BufferedReader(
                new InputStreamReader(new FileInputStream(path), StandardCharsets.UTF_8))) {
            StringBuilder out = new StringBuilder();
            String line;
            while ((line = reader.readLine()) != null) {
                if (out.length() > 0) {
                    out.append('\n');
                }
                out.append(line);
            }
            return out.toString();
        } catch (Throwable ignored) {
            return "";
        }
    }

    /** Os.* goes straight to the syscall; an IoBridge hook never sees it. */
    static String readViaOs(String path) {
        try {
            FileDescriptor fd = Os.open(path, OsConstants.O_RDONLY, 0);
            try {
                ByteArrayOutputStream out = new ByteArrayOutputStream();
                byte[] buffer = new byte[8192];
                int read;
                while ((read = Os.read(fd, buffer, 0, buffer.length)) > 0) {
                    out.write(buffer, 0, read);
                }
                return out.toString("UTF-8");
            } finally {
                Os.close(fd);
            }
        } catch (Throwable error) {
            return "";
        }
    }

    static String readViaCat(String path) {
        try {
            Process process = Runtime.getRuntime().exec(new String[]{"cat", path});
            StringBuilder out = new StringBuilder();
            try (BufferedReader reader = new BufferedReader(
                    new InputStreamReader(process.getInputStream(), StandardCharsets.UTF_8))) {
                String line;
                while ((line = reader.readLine()) != null) {
                    out.append(line).append('\n');
                }
            }
            process.waitFor();
            return out.toString();
        } catch (Throwable error) {
            return "";
        }
    }

    static boolean anyExists(String[] paths) {
        for (String path : paths) {
            if (new File(path).exists()) {
                return true;
            }
        }
        return false;
    }

    static String existing(String[] paths) {
        StringBuilder out = new StringBuilder();
        for (String path : paths) {
            if (new File(path).exists()) {
                out.append(out.length() == 0 ? "" : ", ").append(path);
            }
        }
        return out.toString();
    }

    static String tokenHit(String text, String[] tokens) {
        StringBuilder out = new StringBuilder();
        for (String token : tokens) {
            if (text.contains(token)) {
                out.append(out.length() == 0 ? "" : ", ").append(token);
            }
        }
        return out.toString();
    }

    static String firstMatch(String text, String needle) {
        int index = text.indexOf(needle);
        if (index < 0) {
            return "";
        }
        int end = text.indexOf('\n', index);
        return end < 0 ? text.substring(index) : text.substring(index, end);
    }

    static String firstMatchAny(String text, String... needles) {
        for (String needle : needles) {
            String match = firstMatch(text, needle);
            if (!match.isEmpty()) {
                return match;
            }
        }
        return "";
    }

    static boolean classPresent(String name) {
        try {
            Class.forName(name);
            return true;
        } catch (Throwable error) {
            return false;
        }
    }

    static String interfaceList() {
        StringBuilder out = new StringBuilder();
        try {
            Enumeration<NetworkInterface> list = NetworkInterface.getNetworkInterfaces();
            while (list != null && list.hasMoreElements()) {
                out.append(out.length() == 0 ? "" : ",").append(list.nextElement().getName());
            }
        } catch (Throwable ignored) {
        }
        return out.toString();
    }

    static String qemuProps() {
        StringBuilder out = new StringBuilder();
        for (String key : QEMU_PROPS) {
            String value = prop(key);
            // "0", "false" and "no" are the safe values the identity scrub writes.
            if (value.isEmpty() || "0".equals(value) || "false".equals(value) || "no".equals(value)) {
                continue;
            }
            out.append(out.length() == 0 ? "" : ", ").append(key).append('=').append(value);
        }
        return out.toString();
    }

    static boolean installed(Context ctx, String pkg) {
        try {
            ctx.getPackageManager().getPackageInfo(pkg, 0);
            return true;
        } catch (Throwable error) {
            return false;
        }
    }

    static boolean vpnActive(Context ctx) {
        try {
            ConnectivityManager manager =
                    (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
            Network network = manager == null ? null : manager.getActiveNetwork();
            NetworkCapabilities caps = network == null ? null : manager.getNetworkCapabilities(network);
            return caps != null && caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN);
        } catch (Throwable ignored) {
            return false;
        }
    }

    static String nullToEmpty(String value) {
        return value == null ? "" : value;
    }

    static String utcNow() {
        SimpleDateFormat format = new SimpleDateFormat("yyyy-MM-dd'T'HH:mm:ss'Z'", Locale.US);
        format.setTimeZone(TimeZone.getTimeZone("UTC"));
        return format.format(new Date());
    }
}
