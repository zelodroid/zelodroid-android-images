package com.zelodroid.check;

import android.Manifest;
import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.util.TypedValue;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Iterator;
import java.util.List;
import java.util.Locale;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * ZeloDroid Check (testing only): reads the phone identity the way an app sees
 * it, checks the app set and GMS, and runs the three lab detector suites
 * (detect 27 + strongdetect 36 + adsprobe 18). Every flagged check carries a
 * verdict: identity / harness-limit / fix-needed.
 */
public final class MainActivity extends Activity {
    static final String VERSION = "0.6.0";
    private static final String TAG = "ZeloCheck";
    private static final String OUT_DIR = "/data/local/tmp/zelodroid-check";
    private static final int REQUEST_RUNTIME = 7;
    private static final String[] RUNTIME_PERMISSIONS = {
            Manifest.permission.READ_PHONE_STATE,
            Manifest.permission.READ_PHONE_NUMBERS,
            Manifest.permission.BLUETOOTH_CONNECT,
    };

    private final AtomicBoolean started = new AtomicBoolean(false);
    private TextView statusView;
    private TextView reportView;
    private String lastReport = "";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        buildUi();
        List<String> missing = new ArrayList<>();
        for (String permission : RUNTIME_PERMISSIONS) {
            if (Build.VERSION.SDK_INT < 31 && Manifest.permission.BLUETOOTH_CONNECT.equals(permission)) {
                continue;
            }
            if (checkSelfPermission(permission) != PackageManager.PERMISSION_GRANTED) {
                missing.add(permission);
            }
        }
        if (missing.isEmpty()) {
            start();
        } else {
            requestPermissions(missing.toArray(new String[0]), REQUEST_RUNTIME);
        }
    }

    @Override
    public void onRequestPermissionsResult(int requestCode, String[] permissions, int[] grantResults) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults);
        if (requestCode == REQUEST_RUNTIME) {
            start();
        }
    }

    private void buildUi() {
        int pad = Math.round(TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_DIP, 12,
                getResources().getDisplayMetrics()));
        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(pad, pad, pad, pad);

        statusView = new TextView(this);
        statusView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 15);
        statusView.setText("ZeloDroid Check " + VERSION + " — checking...");

        Button share = new Button(this);
        share.setText("Share report");
        share.setOnClickListener(v -> shareReport());

        reportView = new TextView(this);
        reportView.setTextSize(TypedValue.COMPLEX_UNIT_SP, 11);
        reportView.setTypeface(Typeface.MONOSPACE);
        reportView.setTextIsSelectable(true);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(reportView);

        root.addView(statusView);
        root.addView(share);
        root.addView(scroll, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));
        setContentView(root);
    }

    private void start() {
        if (!started.compareAndSet(false, true)) {
            return;
        }
        new Thread(this::runAll, "zelocheck").start();
    }

    private void runAll() {
        try {
            JSONObject report = buildReport();
            String json = report.toString(2);
            lastReport = json;
            writeReport(json);
            String text = render(report);
            String status = statusLine(report);
            runOnUiThread(() -> {
                statusView.setText(status);
                reportView.setText(text);
            });
        } catch (Throwable error) {
            Log.e(TAG, "check failed", error);
            String message = "check failed: " + error;
            runOnUiThread(() -> statusView.setText(message));
        }
    }

    private JSONObject buildReport() throws Exception {
        JSONObject report = new JSONObject();
        report.put("app", getPackageName());
        report.put("version", VERSION);
        report.put("checked_at", Probes.utcNow());
        report.put("device", IdentityInfo.device(this));
        report.put("network", IdentityInfo.network(this));
        report.put("gpu", IdentityInfo.gpu());
        report.put("apps", AppsInfo.collect(this));
        report.put("gms", IdentityInfo.gms(this));
        JSONObject detect = DetectSuite.collect(this);
        JSONObject strong = StrongSuite.collect(this);
        JSONObject ads = AdsSuite.collect(this);
        report.put("detect", detect);
        report.put("strongdetect", strong);
        report.put("adsprobe", ads);
        report.put("summary", summarize(detect, strong, ads));
        return report;
    }

    private static JSONObject summarize(JSONObject... suites) throws Exception {
        int total = 0;
        int flagged = 0;
        int identity = 0;
        int harness = 0;
        int fix = 0;
        for (JSONObject suite : suites) {
            total += suite.optInt("total", 0);
            JSONArray checks = suite.optJSONArray("checks");
            if (checks == null) {
                continue;
            }
            for (int i = 0; i < checks.length(); i++) {
                JSONObject check = checks.getJSONObject(i);
                if (!check.optBoolean("flagged", false)) {
                    continue;
                }
                flagged++;
                String verdict = check.optString("verdict");
                if ("harness-limit".equals(verdict)) {
                    harness++;
                } else if ("fix-needed".equals(verdict)) {
                    fix++;
                } else {
                    identity++;
                }
            }
        }
        JSONObject summary = new JSONObject();
        summary.put("total", total);
        summary.put("flagged", flagged);
        summary.put("identity", identity);
        summary.put("harness_limit", harness);
        summary.put("fix_needed", fix);
        return summary;
    }

    private static String statusLine(JSONObject report) {
        try {
            JSONObject summary = report.getJSONObject("summary");
            return "ZeloDroid Check " + VERSION
                    + " — flagged " + summary.optInt("flagged") + "/" + summary.optInt("total")
                    + " · identity " + summary.optInt("identity")
                    + " · harness-limit " + summary.optInt("harness_limit")
                    + " · fix-needed " + summary.optInt("fix_needed");
        } catch (Throwable error) {
            return "ZeloDroid Check " + VERSION + " — done";
        }
    }

    private static String render(JSONObject report) {
        StringBuilder b = new StringBuilder();
        try {
            JSONObject device = report.optJSONObject("device");
            JSONObject summary = report.optJSONObject("summary");
            b.append("ZeloDroid Check ").append(VERSION).append(" · ")
                    .append(report.optString("checked_at")).append('\n');
            if (device != null) {
                b.append(device.optString("brand")).append(' ').append(device.optString("model"))
                        .append(" · ").append(device.optString("device"))
                        .append(" · Android ").append(device.optString("release"))
                        .append(" (SDK ").append(device.optInt("sdk")).append(")\n");
                b.append("FP: ").append(device.optString("fingerprint")).append('\n');
            }
            b.append('\n');
            appendSuiteLine(b, "detect", report.optJSONObject("detect"));
            appendSuiteLine(b, "strongdetect", report.optJSONObject("strongdetect"));
            appendSuiteLine(b, "adsprobe", report.optJSONObject("adsprobe"));
            if (summary != null) {
                b.append("flagged by verdict: identity ").append(summary.optInt("identity"))
                        .append(" · harness-limit ").append(summary.optInt("harness_limit"))
                        .append(" · fix-needed ").append(summary.optInt("fix_needed")).append('\n');
            }
            b.append("\n== MY PHONE ==\n");
            appendMap(b, device);
            b.append("\n== NETWORK ==\n");
            appendMap(b, report.optJSONObject("network"));
            b.append("\n== GPU ==\n");
            appendMap(b, report.optJSONObject("gpu"));
            b.append("\n== GMS ==\n");
            appendMap(b, report.optJSONObject("gms"));
            b.append("\n== APPS ==\n");
            appendApps(b, report.optJSONObject("apps"));
            appendSuite(b, "DETECT", report.optJSONObject("detect"));
            appendSuite(b, "STRONGDETECT", report.optJSONObject("strongdetect"));
            appendSuite(b, "ADSPROBE", report.optJSONObject("adsprobe"));
        } catch (Throwable error) {
            b.append("render error: ").append(error);
        }
        return b.toString();
    }

    private static void appendSuiteLine(StringBuilder b, String name, JSONObject suite) {
        if (suite == null) {
            return;
        }
        b.append(String.format(Locale.US, "%-13s %d/%d flagged", name,
                suite.optInt("flagged"), suite.optInt("total")));
        if (suite.has("high")) {
            b.append(String.format(Locale.US, " (high %d, medium %d, low %d)",
                    suite.optInt("high"), suite.optInt("medium"), suite.optInt("low")));
        }
        b.append('\n');
    }

    private static void appendMap(StringBuilder b, JSONObject obj) {
        if (obj == null) {
            return;
        }
        Iterator<String> keys = obj.keys();
        while (keys.hasNext()) {
            String key = keys.next();
            b.append(key).append(": ").append(String.valueOf(obj.opt(key))).append('\n');
        }
    }

    private static void appendApps(StringBuilder b, JSONObject apps) {
        if (apps == null) {
            return;
        }
        b.append("packages installed: ").append(apps.optInt("packages_installed")).append('\n');
        appendAppGroup(b, "System", apps.optJSONObject("system"));
        appendAppGroup(b, "Google", apps.optJSONObject("google"));
    }

    private static void appendAppGroup(StringBuilder b, String label, JSONObject group) {
        if (group == null) {
            return;
        }
        b.append(label).append(' ').append(group.optInt("installed")).append('/')
                .append(group.optInt("total")).append('\n');
        JSONArray list = group.optJSONArray("apps");
        if (list == null) {
            return;
        }
        for (int i = 0; i < list.length(); i++) {
            JSONObject item = list.optJSONObject(i);
            if (item == null) {
                continue;
            }
            b.append(item.optBoolean("installed") ? "  [x] " : "  [ ] ").append(item.optString("name"));
            String pkg = item.optString("package");
            if (!pkg.isEmpty()) {
                b.append(" (").append(pkg).append(')');
            }
            b.append('\n');
        }
    }

    private static void appendSuite(StringBuilder b, String title, JSONObject suite) {
        if (suite == null) {
            return;
        }
        b.append('\n').append("== ").append(title).append(" (").append(suite.optInt("total")).append(") ==\n");
        JSONArray checks = suite.optJSONArray("checks");
        if (checks == null) {
            return;
        }
        for (int i = 0; i < checks.length(); i++) {
            JSONObject check = checks.optJSONObject(i);
            if (check == null) {
                continue;
            }
            boolean flagged = check.optBoolean("flagged", false);
            b.append(flagged ? "FLAG " : "ok   ").append(check.optString("id"));
            if (flagged) {
                String severity = check.optString("severity");
                if (!severity.isEmpty()) {
                    b.append(" [").append(severity).append(']');
                }
                b.append(" (").append(check.optString("verdict")).append(')');
            }
            String detail = check.optString("detail");
            if (!detail.isEmpty()) {
                if (detail.length() > 160) {
                    detail = detail.substring(0, 160) + "...";
                }
                b.append(" — ").append(detail);
            }
            b.append('\n');
        }
    }

    private void writeReport(String json) {
        File external = getExternalFilesDir(null);
        List<String> paths = new ArrayList<>();
        paths.add(new File(getFilesDir(), "check-report.json").getAbsolutePath());
        if (external != null) {
            paths.add(new File(external, "check-report.json").getAbsolutePath());
        }
        paths.add(OUT_DIR + "/check-report.json");
        for (String path : paths) {
            try {
                File file = new File(path);
                File dir = file.getParentFile();
                if (dir != null && !dir.exists()) {
                    //noinspection ResultOfMethodCallIgnored
                    dir.mkdirs();
                }
                try (FileOutputStream out = new FileOutputStream(file)) {
                    out.write((json + "\n").getBytes(StandardCharsets.UTF_8));
                }
            } catch (Throwable error) {
                Log.w(TAG, "cannot write " + path);
            }
        }
    }

    private void shareReport() {
        Intent intent = new Intent(Intent.ACTION_SEND);
        intent.setType("text/plain");
        intent.putExtra(Intent.EXTRA_SUBJECT, "ZeloDroid Check " + VERSION);
        intent.putExtra(Intent.EXTRA_TEXT,
                lastReport.isEmpty() ? String.valueOf(reportView.getText()) : lastReport);
        startActivity(Intent.createChooser(intent, "Share report"));
    }
}
