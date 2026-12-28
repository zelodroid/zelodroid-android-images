package com.zelodroid.check;

import android.content.Context;
import android.content.pm.PackageInfo;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.List;

/**
 * The 0.6.0 apps set (plan §4.1, D12): System 8 + Google 10. Each entry lists
 * the accepted package candidates; installed=true as soon as one is present.
 */
final class AppsInfo {
    private static final String[][] SYSTEM = {
            {"Settings", "com.android.settings"},
            {"Phone (Dialer)", "com.android.dialer", "com.google.android.dialer"},
            {"Contacts", "com.android.contacts", "com.google.android.contacts"},
            {"Messages", "com.android.messaging", "com.google.android.apps.messaging"},
            {"Camera", "com.android.camera2"},
            {"Clock", "com.android.deskclock"},
            {"Calculator", "com.google.android.calculator", "com.android.calculator2"},
            {"Files", "com.android.documentsui"},
    };
    private static final String[][] GOOGLE = {
            {"Google Play Store", "com.android.vending"},
            {"Google", "com.google.android.googlequicksearchbox"},
            {"Google Chrome", "com.android.chrome"},
            {"Gmail", "com.google.android.gm"},
            {"YouTube", "com.google.android.youtube"},
            {"Google Maps", "com.google.android.apps.maps"},
            {"Google Drive", "com.google.android.apps.docs"},
            {"Google Photos", "com.google.android.apps.photos"},
            {"Google Calendar", "com.google.android.calendar"},
            {"Google Meet", "com.google.android.apps.tachyon"},
    };

    private AppsInfo() {
    }

    static JSONObject collect(Context ctx) {
        JSONObject out = new JSONObject();
        try {
            out.put("system", group(ctx, SYSTEM));
            out.put("google", group(ctx, GOOGLE));
            List<PackageInfo> packages = ctx.getPackageManager().getInstalledPackages(0);
            JSONArray names = new JSONArray();
            for (PackageInfo info : packages) {
                names.put(info.packageName);
            }
            out.put("packages_installed", packages.size());
            out.put("packages", names);
        } catch (Throwable error) {
            try {
                out.put("error", String.valueOf(error));
            } catch (Throwable ignored) {
            }
        }
        return out;
    }

    private static JSONObject group(Context ctx, String[][] entries) throws Exception {
        JSONArray list = new JSONArray();
        int installed = 0;
        for (String[] entry : entries) {
            JSONObject item = new JSONObject();
            item.put("name", entry[0]);
            JSONArray candidates = new JSONArray();
            String matched = "";
            for (int i = 1; i < entry.length; i++) {
                candidates.put(entry[i]);
                if (matched.isEmpty() && Probes.installed(ctx, entry[i])) {
                    matched = entry[i];
                }
            }
            item.put("candidates", candidates);
            item.put("installed", !matched.isEmpty());
            item.put("package", matched);
            if (!matched.isEmpty()) {
                installed++;
            }
            list.put(item);
        }
        JSONObject group = new JSONObject();
        group.put("installed", installed);
        group.put("total", entries.length);
        group.put("apps", list);
        return group;
    }
}
