package com.zelodroid.check;

import android.app.Activity;
import android.app.ActivityManager;
import android.bluetooth.BluetoothAdapter;
import android.content.Context;
import android.content.pm.PackageInfo;
import android.content.pm.PackageManager;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.wifi.WifiManager;
import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Build;
import android.provider.Settings;
import android.telephony.TelephonyManager;
import android.util.DisplayMetrics;

import org.json.JSONObject;

import java.lang.reflect.Method;
import java.net.NetworkInterface;
import java.util.Locale;
import java.util.TimeZone;

/**
 * "My phone" view read the way any app reads it: build fields, IDs, MACs,
 * number, screen, RAM, GPU, network and GMS. Nothing here needs root.
 */
final class IdentityInfo {
    private IdentityInfo() {
    }

    static JSONObject device(Activity activity) {
        JSONObject out = new JSONObject();
        try {
            out.put("brand", safe(Build.BRAND));
            out.put("manufacturer", safe(Build.MANUFACTURER));
            out.put("model", safe(Build.MODEL));
            out.put("device", safe(Build.DEVICE));
            out.put("product", safe(Build.PRODUCT));
            out.put("board", safe(Build.BOARD));
            out.put("hardware", safe(Build.HARDWARE));
            out.put("fingerprint", safe(Build.FINGERPRINT));
            out.put("build_id", safe(Build.ID));
            out.put("display", safe(Build.DISPLAY));
            out.put("incremental", safe(Build.VERSION.INCREMENTAL));
            out.put("release", safe(Build.VERSION.RELEASE));
            out.put("sdk", Build.VERSION.SDK_INT);
            out.put("security_patch", safe(Build.VERSION.SECURITY_PATCH));

            String serial = "";
            String serialSource = "";
            try {
                serial = Build.getSerial();
                serialSource = "Build.getSerial";
            } catch (Throwable error) {
                serial = Probes.prop("ro.serialno");
                serialSource = "ro.serialno";
            }
            out.put("serial", safe(serial));
            out.put("serial_source", serialSource);

            String androidId = Settings.Secure.getString(
                    activity.getContentResolver(), Settings.Secure.ANDROID_ID);
            if (androidId == null || androidId.isEmpty()) {
                androidId = Probes.prop("persist.vendor.android_id");
            }
            out.put("android_id", safe(androidId));

            TelephonyManager tm = (TelephonyManager) activity.getSystemService(Activity.TELEPHONY_SERVICE);
            String imei = "";
            String imeiSource = "";
            if (tm != null) {
                try {
                    imei = tm.getImei();
                    imeiSource = "TelephonyManager.getImei";
                } catch (Throwable error) {
                    imeiSource = "ro.telephony.imei";
                }
                if (imei == null || imei.isEmpty()) {
                    imei = Probes.prop("ro.telephony.imei");
                    imeiSource = "ro.telephony.imei";
                }
                String meid = "";
                try {
                    meid = tm.getMeid();
                } catch (Throwable ignored) {
                }
                if (meid == null || meid.isEmpty()) {
                    meid = Probes.prop("ro.telephony.meid");
                }
                out.put("meid", safe(meid));
                String number = "";
                try {
                    number = tm.getLine1Number();
                } catch (Throwable ignored) {
                }
                if (number == null || number.isEmpty()) {
                    number = Probes.prop("persist.vendor.radio.msisdn");
                }
                out.put("phone_number", safe(number));
            }
            out.put("imei", safe(imei));
            out.put("imei_source", imeiSource);

            out.put("wifi_mac", hardwareAddress("wlan0"));
            out.put("eth0_mac", hardwareAddress("eth0"));
            String btMac = "";
            try {
                BluetoothAdapter adapter = BluetoothAdapter.getDefaultAdapter();
                if (adapter != null) {
                    btMac = adapter.getAddress();
                }
            } catch (Throwable ignored) {
            }
            out.put("bt_mac", safe(btMac));
            out.put("bt_mac_prop", Probes.prop("persist.bluetooth.bdaddr"));

            DisplayMetrics metrics = activity.getResources().getDisplayMetrics();
            out.put("screen", metrics.widthPixels + "x" + metrics.heightPixels + " @" + metrics.densityDpi);
            try {
                ActivityManager am = (ActivityManager) activity.getSystemService(Activity.ACTIVITY_SERVICE);
                ActivityManager.MemoryInfo info = new ActivityManager.MemoryInfo();
                if (am != null) {
                    am.getMemoryInfo(info);
                    out.put("ram_gb", String.format(Locale.US, "%.1f", info.totalMem / 1073741824.0));
                }
            } catch (Throwable ignored) {
            }
            out.put("locale", Locale.getDefault().toLanguageTag());
            out.put("timezone", TimeZone.getDefault().getID());
            try {
                String deviceName = Settings.Global.getString(activity.getContentResolver(), "device_name");
                out.put("device_name", deviceName == null ? "" : deviceName);
            } catch (Throwable ignored) {
            }
        } catch (Throwable error) {
            try {
                out.put("error", String.valueOf(error));
            } catch (Throwable ignored) {
            }
        }
        return out;
    }

    static JSONObject network(Activity activity) {
        JSONObject out = new JSONObject();
        try {
            out.put("active", activeTransports(activity));
        } catch (Throwable error) {
            put(out, "active", "error: " + error.getClass().getSimpleName());
        }
        put(out, "interfaces", Probes.interfaceList());
        try {
            WifiManager wifi = (WifiManager) activity.getApplicationContext()
                    .getSystemService(Context.WIFI_SERVICE);
            out.put("wifi_enabled", wifi != null && wifi.isWifiEnabled());
        } catch (Throwable error) {
            put(out, "wifi_enabled", "error: " + error.getClass().getSimpleName());
        }
        try {
            TelephonyManager tm = (TelephonyManager) activity.getSystemService(Activity.TELEPHONY_SERVICE);
            if (tm != null) {
                out.put("sim_state", simStateName(tm.getSimState()));
                out.put("sim_operator", safe(tm.getSimOperatorName()) + " / " + safe(tm.getSimOperator()));
                out.put("network_operator", safe(tm.getNetworkOperatorName()) + " / " + safe(tm.getNetworkOperator()));
                out.put("data_network_type", networkTypeName(tm.getDataNetworkType()));
            }
        } catch (Throwable error) {
            put(out, "telephony_error", String.valueOf(error));
        }
        put(out, "http_proxy_prop", String.valueOf(System.getProperty("http.proxyHost")));
        try {
            String proxy = Settings.Global.getString(activity.getContentResolver(), Settings.Global.HTTP_PROXY);
            out.put("http_proxy_setting", proxy == null ? "" : proxy);
        } catch (Throwable error) {
            put(out, "http_proxy_setting", "error: " + error.getClass().getSimpleName());
        }
        return out;
    }

    static JSONObject gpu() {
        JSONObject out = new JSONObject();
        EGLDisplay display = EGL14.EGL_NO_DISPLAY;
        EGLContext context = EGL14.EGL_NO_CONTEXT;
        EGLSurface surface = EGL14.EGL_NO_SURFACE;
        try {
            display = EGL14.eglGetDisplay(EGL14.EGL_DEFAULT_DISPLAY);
            if (display == EGL14.EGL_NO_DISPLAY) {
                return out;
            }
            int[] version = new int[2];
            if (!EGL14.eglInitialize(display, version, 0, version, 1)) {
                return out;
            }
            int[] configAttribs = {EGL14.EGL_RENDERABLE_TYPE, EGL14.EGL_OPENGL_ES2_BIT, EGL14.EGL_NONE};
            EGLConfig[] configs = new EGLConfig[1];
            int[] numConfigs = new int[1];
            if (!EGL14.eglChooseConfig(display, configAttribs, 0, configs, 0, 1, numConfigs, 0)
                    || numConfigs[0] < 1) {
                return out;
            }
            int[] contextAttribs = {EGL14.EGL_CONTEXT_CLIENT_VERSION, 2, EGL14.EGL_NONE};
            context = EGL14.eglCreateContext(display, configs[0], EGL14.EGL_NO_CONTEXT, contextAttribs, 0);
            int[] surfaceAttribs = {EGL14.EGL_WIDTH, 1, EGL14.EGL_HEIGHT, 1, EGL14.EGL_NONE};
            surface = EGL14.eglCreatePbufferSurface(display, configs[0], surfaceAttribs, 0);
            if (context == EGL14.EGL_NO_CONTEXT || surface == EGL14.EGL_NO_SURFACE) {
                return out;
            }
            if (!EGL14.eglMakeCurrent(display, surface, surface, context)) {
                return out;
            }
            out.put("vendor", safe(GLES20.glGetString(GLES20.GL_VENDOR)));
            out.put("renderer", safe(GLES20.glGetString(GLES20.GL_RENDERER)));
            out.put("version", safe(GLES20.glGetString(GLES20.GL_VERSION)));
        } catch (Throwable error) {
            put(out, "error", String.valueOf(error));
        } finally {
            try {
                if (display != EGL14.EGL_NO_DISPLAY) {
                    EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
                    if (context != EGL14.EGL_NO_CONTEXT) {
                        EGL14.eglDestroyContext(display, context);
                    }
                    if (surface != EGL14.EGL_NO_SURFACE) {
                        EGL14.eglDestroySurface(display, surface);
                    }
                    EGL14.eglTerminate(display);
                }
            } catch (Throwable ignored) {
            }
        }
        return out;
    }

    static JSONObject gms(Activity activity) {
        JSONObject out = new JSONObject();
        PackageManager pm = activity.getPackageManager();
        try {
            PackageInfo info = pm.getPackageInfo("com.google.android.gms", 0);
            out.put("gms_version", safe(info.versionName));
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
                out.put("gms_version_code", info.getLongVersionCode());
            } else {
                out.put("gms_version_code", info.versionCode);
            }
            out.put("gms_apk", info.applicationInfo == null ? "" : safe(info.applicationInfo.sourceDir));
        } catch (Throwable ignored) {
        }
        try {
            out.put("play_store_version", safe(pm.getPackageInfo("com.android.vending", 0).versionName));
        } catch (Throwable ignored) {
        }
        try {
            out.put("gsf_version", safe(pm.getPackageInfo("com.google.android.gsf", 0).versionName));
        } catch (Throwable ignored) {
        }
        try {
            Class<?> client = Class.forName("com.google.android.gms.ads.identifier.AdvertisingIdClient");
            Method getInfo = client.getMethod("getAdvertisingIdInfo", Context.class);
            Object info = getInfo.invoke(null, activity);
            out.put("gaid", String.valueOf(info.getClass().getMethod("getId").invoke(info)));
            out.put("limit_ad_tracking",
                    (Boolean) info.getClass().getMethod("isLimitAdTrackingEnabled").invoke(info));
        } catch (Throwable error) {
            put(out, "gaid_error", String.valueOf(error));
        }
        return out;
    }

    private static String activeTransports(Context ctx) {
        ConnectivityManager manager = (ConnectivityManager) ctx.getSystemService(Context.CONNECTIVITY_SERVICE);
        if (manager == null) {
            return "unknown";
        }
        Network network = manager.getActiveNetwork();
        if (network == null) {
            return "none";
        }
        NetworkCapabilities caps = manager.getNetworkCapabilities(network);
        if (caps == null) {
            return "none";
        }
        StringBuilder out = new StringBuilder();
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_WIFI)) {
            out.append(out.length() > 0 ? "+" : "").append("wifi");
        }
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_CELLULAR)) {
            out.append(out.length() > 0 ? "+" : "").append("cellular");
        }
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_ETHERNET)) {
            out.append(out.length() > 0 ? "+" : "").append("ethernet");
        }
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_VPN)) {
            out.append(out.length() > 0 ? "+" : "").append("vpn");
        }
        if (caps.hasTransport(NetworkCapabilities.TRANSPORT_BLUETOOTH)) {
            out.append(out.length() > 0 ? "+" : "").append("bluetooth");
        }
        return out.length() == 0 ? "other" : out.toString();
    }

    private static String hardwareAddress(String name) {
        try {
            NetworkInterface ni = NetworkInterface.getByName(name);
            if (ni != null) {
                byte[] mac = ni.getHardwareAddress();
                if (mac != null && mac.length > 0) {
                    StringBuilder out = new StringBuilder();
                    for (byte b : mac) {
                        if (out.length() > 0) {
                            out.append(':');
                        }
                        out.append(String.format(Locale.US, "%02x", b & 0xff));
                    }
                    return out.toString();
                }
            }
        } catch (Throwable ignored) {
        }
        // Android 11+ hides MAC addresses from apps; the interface address is
        // still readable through sysfs on this phone.
        String sysfs = Probes.readTextFile("/sys/class/net/" + name + "/address").trim();
        if (sysfs.matches("([0-9a-fA-F]{2}:){5}[0-9a-fA-F]{2}")) {
            return sysfs.toLowerCase(Locale.US);
        }
        return "";
    }

    private static String networkTypeName(int type) {
        switch (type) {
            case TelephonyManager.NETWORK_TYPE_GPRS:
                return "GPRS";
            case TelephonyManager.NETWORK_TYPE_EDGE:
                return "EDGE";
            case TelephonyManager.NETWORK_TYPE_UMTS:
                return "UMTS";
            case TelephonyManager.NETWORK_TYPE_CDMA:
                return "CDMA";
            case TelephonyManager.NETWORK_TYPE_EVDO_0:
                return "EVDO_0";
            case TelephonyManager.NETWORK_TYPE_EVDO_A:
                return "EVDO_A";
            case TelephonyManager.NETWORK_TYPE_1xRTT:
                return "1xRTT";
            case TelephonyManager.NETWORK_TYPE_HSDPA:
                return "HSDPA";
            case TelephonyManager.NETWORK_TYPE_HSUPA:
                return "HSUPA";
            case TelephonyManager.NETWORK_TYPE_HSPA:
                return "HSPA";
            case TelephonyManager.NETWORK_TYPE_IDEN:
                return "IDEN";
            case TelephonyManager.NETWORK_TYPE_EVDO_B:
                return "EVDO_B";
            case TelephonyManager.NETWORK_TYPE_LTE:
                return "LTE";
            case TelephonyManager.NETWORK_TYPE_EHRPD:
                return "EHRPD";
            case TelephonyManager.NETWORK_TYPE_HSPAP:
                return "HSPAP";
            case TelephonyManager.NETWORK_TYPE_GSM:
                return "GSM";
            case TelephonyManager.NETWORK_TYPE_TD_SCDMA:
                return "TD_SCDMA";
            case TelephonyManager.NETWORK_TYPE_IWLAN:
                return "IWLAN";
            case TelephonyManager.NETWORK_TYPE_NR:
                return "NR";
            default:
                return "UNKNOWN(" + type + ")";
        }
    }

    private static String simStateName(int state) {
        switch (state) {
            case TelephonyManager.SIM_STATE_ABSENT:
                return "ABSENT";
            case TelephonyManager.SIM_STATE_PIN_REQUIRED:
                return "PIN_REQUIRED";
            case TelephonyManager.SIM_STATE_PUK_REQUIRED:
                return "PUK_REQUIRED";
            case TelephonyManager.SIM_STATE_NETWORK_LOCKED:
                return "NETWORK_LOCKED";
            case TelephonyManager.SIM_STATE_READY:
                return "READY";
            case TelephonyManager.SIM_STATE_NOT_READY:
                return "NOT_READY";
            case TelephonyManager.SIM_STATE_PERM_DISABLED:
                return "PERM_DISABLED";
            case TelephonyManager.SIM_STATE_CARD_IO_ERROR:
                return "CARD_IO_ERROR";
            case TelephonyManager.SIM_STATE_CARD_RESTRICTED:
                return "CARD_RESTRICTED";
            case TelephonyManager.SIM_STATE_UNKNOWN:
            default:
                return "UNKNOWN(" + state + ")";
        }
    }

    private static String safe(String value) {
        return value == null ? "" : value;
    }

    private static void put(JSONObject out, String key, Object value) {
        try {
            out.put(key, value);
        } catch (Throwable ignored) {
        }
    }
}
