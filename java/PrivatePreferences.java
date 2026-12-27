package com.ziran.modules;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import java.io.File;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.HashSet;
import java.util.Iterator;
import java.util.Map;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Android's own application-private preferences, separate from predecessor imports. */
public final class PrivatePreferences {
    private static final int LIMIT = 1024 * 1024;
    private static final String FAILURE = "{\"ok\":false}";
    private final Context application;

    public PrivatePreferences(Context application) {
        this.application = application;
    }

    private static String name(Object value) {
        if (!(value instanceof String)
            || !((String) value).matches("[A-Za-z0-9_.-]{1,128}") || value.equals(".")
            || value.equals("..")) {
            throw new IllegalArgumentException();
        }
        return (String) value;
    }

    private static String text(Object value) {
        if (!(value instanceof String))
            throw new IllegalArgumentException();
        String string = (String) value;
        if (string.length() > LIMIT
            || !StandardCharsets.UTF_8.newEncoder().canEncode(string)) {
            throw new IllegalArgumentException();
        }
        return string;
    }

    private static boolean bounded(String wire) {
        return wire.length() <= LIMIT
            && wire.getBytes(StandardCharsets.UTF_8).length <= LIMIT;
    }

    private static JSONObject all(SharedPreferences preferences) throws JSONException {
        JSONObject values = new JSONObject();
        for (Map.Entry<String, ?> entry : preferences.getAll().entrySet()) {
            Object value = entry.getValue();
            if (value instanceof Set<?>) {
                JSONArray strings = new JSONArray();
                for (Object item : (Set<?>) value)
                    strings.put(text(item));
                value = strings;
            } else if (value instanceof Integer || value instanceof Long
                || value instanceof Float) {
                String type = value instanceof Integer ? "int"
                    : value instanceof Long            ? "long"
                                                       : "float";
                value =
                    new JSONObject().put("type", type).put("value", value.toString());
            } else if (!(value instanceof Boolean)) {
                value = text(value);
            }
            values.put(name(entry.getKey()), value);
        }
        return values;
    }

    private static void number(SharedPreferences.Editor editor, String key,
        JSONObject number) throws JSONException {
        if (number.length() != 2)
            throw new IllegalArgumentException();
        String value = text(number.get("value"));
        switch (text(number.get("type"))) {
            case "int":
                editor.putInt(key, Integer.parseInt(value));
                break;
            case "long":
                editor.putLong(key, Long.parseLong(value));
                break;
            case "float":
                editor.putFloat(key, Float.parseFloat(value));
                break;
            default:
                throw new IllegalArgumentException();
        }
    }

    private static SharedPreferences.Editor edit(
        SharedPreferences preferences, JSONObject request) throws JSONException {
        Object clear = request.get("clear");
        if (!(clear instanceof Boolean))
            throw new IllegalArgumentException();
        JSONObject values = request.getJSONObject("values");
        SharedPreferences.Editor editor = preferences.edit();
        if ((Boolean) clear)
            editor.clear();
        Iterator<String> keys = values.keys();
        while (keys.hasNext()) {
            String key = name(keys.next());
            Object value = values.get(key);
            if (value == JSONObject.NULL) {
                editor.remove(key);
            } else if (value instanceof Boolean) {
                editor.putBoolean(key, (Boolean) value);
            } else if (value instanceof JSONObject) {
                number(editor, key, (JSONObject) value);
            } else if (value instanceof JSONArray) {
                JSONArray array = (JSONArray) value;
                Set<String> strings = new HashSet<>();
                for (int i = 0; i < array.length(); i++)
                    strings.add(text(array.get(i)));
                editor.putStringSet(key, strings);
            } else {
                editor.putString(key, text(value));
            }
        }
        // Nothing has been published if a later entry fails validation.
        return editor;
    }

    private String databasePath(String file)
        throws IOException, ErrnoException, JSONException {
        File path = application.getDatabasePath(file);
        File parent = path.getParentFile();
        File expected =
            new File(application.getDataDir().getCanonicalFile(), "databases");
        if (parent == null || !expected.equals(parent.getCanonicalFile())
            || !path.getName().equals(file)) {
            return FAILURE;
        }
        StructStat directory = Os.lstat(parent.getPath());
        if (!OsConstants.S_ISDIR(directory.st_mode)
            || directory.st_uid != Process.myUid())
            return FAILURE;
        try {
            StructStat existing = Os.lstat(path.getPath());
            if (!OsConstants.S_ISREG(existing.st_mode)
                || existing.st_uid != Process.myUid() || existing.st_nlink != 1
                || (existing.st_mode & 0007) != 0)
                return FAILURE;
        } catch (ErrnoException missing) {
            if (missing.errno != OsConstants.ENOENT)
                throw missing;
        }
        return new JSONObject()
            .put("ok", true)
            .put("parent", parent.getPath())
            .put("name", file)
            .toString();
    }

    public String call(String wire) {
        try {
            if (!bounded(wire))
                return FAILURE;
            JSONObject envelope = new JSONObject(wire);
            if (envelope.length() != 1)
                return FAILURE;
            JSONObject request = envelope.getJSONObject("preferences");
            Object op = request.get("op");
            if ("packageName".equals(op)) {
                if (request.length() != 1)
                    return FAILURE;
                return new JSONObject()
                    .put("ok", true)
                    .put("packageName", application.getPackageName())
                    .toString();
            }
            if (!Integer.valueOf(Context.MODE_PRIVATE).equals(request.get("mode")))
                return FAILURE;
            String file = name(request.get("file"));
            if ("databasePath".equals(op) && request.length() == 3)
                return databasePath(file);
            SharedPreferences preferences =
                application.getSharedPreferences(file, Context.MODE_PRIVATE);
            if ("all".equals(op) && request.length() == 3) {
                String reply = new JSONObject()
                                   .put("ok", true)
                                   .put("values", all(preferences))
                                   .toString();
                return bounded(reply) ? reply : FAILURE;
            }
            if ("apply".equals(op) && request.length() == 5) {
                edit(preferences, request).apply();
                return "{\"ok\":true}";
            }
            if ("commit".equals(op) && request.length() == 5) {
                boolean committed = edit(preferences, request).commit();
                return new JSONObject()
                    .put("ok", true)
                    .put("committed", committed)
                    .toString();
            }
        } catch (
            JSONException | IOException | ErrnoException | RuntimeException invalid) {
            return FAILURE;
        }
        return FAILURE;
    }

    public void close() {
    }
}
