package com.ziran.modules;

import android.content.Context;
import android.content.SharedPreferences;
import org.json.JSONException;
import org.json.JSONObject;

/** Reads string settings from an earlier version of the same application. */
public final class PredecessorPreferences {
    private static final int FILE_LIMIT = 1024 * 1024;
    private final Context application;

    public PredecessorPreferences(Context application) {
        this.application = application;
    }

    public String call(String request) {
        try {
            JSONObject input = new JSONObject(request);
            String file = input.getString("file");
            String key = input.getString("key");
            if (!file.matches("[A-Za-z0-9_-]{1,128}")
                || !key.matches("[A-Za-z0-9_-]{1,128}")) {
                return "{\"ok\":false}";
            }
            SharedPreferences preferences =
                application.getSharedPreferences(file, Context.MODE_PRIVATE);
            String text = preferences.getString(key, null);
            if (text != null && !validText(text)) {
                return "{\"ok\":false}";
            }
            JSONObject reply = new JSONObject();
            reply.put("ok", true);
            reply.put("missing", text == null);
            reply.put("text", text == null ? "" : text);
            return reply.toString();
        } catch (JSONException | RuntimeException ignored) {
            return "{\"ok\":false}";
        }
    }

    private static boolean validText(String text) {
        if (text.length() > FILE_LIMIT) {
            return false;
        }
        int bytes = 0;
        for (int at = 0; at < text.length(); at++) {
            char unit = text.charAt(at);
            if (Character.isHighSurrogate(unit)) {
                if (++at == text.length()
                    || !Character.isLowSurrogate(text.charAt(at))) {
                    return false;
                }
                bytes += 4;
            } else if (Character.isLowSurrogate(unit)) {
                return false;
            } else {
                bytes += unit < 0x80 ? 1 : unit < 0x800 ? 2 : 3;
            }
        }
        return bytes <= FILE_LIMIT;
    }

    public void close() {
    }
}
