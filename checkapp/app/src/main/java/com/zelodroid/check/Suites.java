package com.zelodroid.check;

import org.json.JSONArray;
import org.json.JSONObject;

/** Builds the suite summary object shared by the three detector suites. */
final class Suites {
    private Suites() {
    }

    static JSONObject summary(JSONArray checks, int flagged, boolean severity) {
        JSONObject out = new JSONObject();
        try {
            int high = 0;
            int medium = 0;
            int low = 0;
            if (severity) {
                for (int i = 0; i < checks.length(); i++) {
                    JSONObject check = checks.getJSONObject(i);
                    if (!check.optBoolean("flagged", false)) {
                        continue;
                    }
                    String level = check.optString("severity");
                    if ("high".equals(level)) {
                        high++;
                    } else if ("medium".equals(level)) {
                        medium++;
                    } else {
                        low++;
                    }
                }
            }
            out.put("total", checks.length());
            out.put("flagged", flagged);
            if (severity) {
                out.put("high", high);
                out.put("medium", medium);
                out.put("low", low);
            }
            out.put("checks", checks);
        } catch (Throwable ignored) {
        }
        return out;
    }
}
