package com.ziran.modules;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.system.Os;
import java.io.File;
import java.util.Arrays;
import java.util.HashSet;
import org.json.JSONArray;
import org.json.JSONObject;

/** Run only inside the standalone probe package. No Sleep files are used. */
public final class PreferencesProbe extends Instrumentation {
    private static final String FILE = "automation_probe";

    @Override
    public void onCreate(Bundle args) {
        start();
    }

    private static void require(boolean condition, String message) {
        if (!condition)
            throw new AssertionError(message);
    }

    private static JSONObject request(String operation) throws Exception {
        return new JSONObject().put("op", operation).put("file", FILE).put("mode", 0);
    }

    private static JSONObject call(
        PrivatePreferences provider, JSONObject request, boolean ok) throws Exception {
        JSONObject envelope = new JSONObject().put("preferences", request);
        JSONObject result = new JSONObject(provider.call(envelope.toString()));
        require(result.getBoolean("ok") == ok,
            "unexpected status for " + request.getString("op"));
        return result;
    }

    @Override
    public void onStart() {
        Context context = getTargetContext();
        Bundle result = new Bundle();
        int code = Activity.RESULT_CANCELED;
        try {
            require("org.ziranlang.privatepreferences.test".equals(
                        context.getPackageName()),
                "scope");
            PrivatePreferences provider = new PrivatePreferences(context);
            SharedPreferences direct =
                context.getSharedPreferences(FILE, Context.MODE_PRIVATE);
            direct.edit()
                .clear()
                .putString("old", "seed")
                .putInt("count", 7)
                .putLong("stamp", 12345678901L)
                .putFloat("gain", 0.5f)
                .apply();
            JSONObject snapshot =
                call(provider, request("all"), true).getJSONObject("values");
            require("seed".equals(snapshot.getString("old")), "read native value");
            require("int".equals(snapshot.getJSONObject("count").getString("type"))
                    && "long".equals(
                        snapshot.getJSONObject("stamp").getString("type"))
                    && "float".equals(
                        snapshot.getJSONObject("gain").getString("type")),
                "native numbers");
            require("7".equals(snapshot.getJSONObject("count").get("value"))
                    && "12345678901".equals(
                        snapshot.getJSONObject("stamp").get("value"))
                    && "0.5".equals(snapshot.getJSONObject("gain").get("value")),
                "numbers serialized as strings");
            snapshot.getJSONObject("stamp").put("value", "9223372036854775807");
            JSONObject commit =
                request("commit").put("clear", true).put("values", snapshot);
            require(call(provider, commit, true).getBoolean("committed"), "commit");
            require(direct.getInt("count", 0) == 7
                    && direct.getLong("stamp", 0) == Long.MAX_VALUE
                    && direct.getFloat("gain", 0) == 0.5f,
                "typed writes");
            JSONObject saved =
                call(new PrivatePreferences(context), request("all"), true)
                    .getJSONObject("values");
            require("9223372036854775807".equals(
                        saved.getJSONObject("stamp").get("value")),
                "long precision after commit");
            snapshot.getJSONObject("count").put("value", "2147483648");
            call(provider, commit, false);
            require(direct.getInt("count", 0) == 7, "overflow");
            File db = context.getDatabasePath("probe.db");
            JSONObject lookup = request("databasePath").put("file", db.getName());
            JSONObject path = call(provider, lookup, true);
            require(
                db.equals(new File(path.getString("parent"), path.getString("name"))),
                "database path");
            call(provider, request("databasePath").put("file", "/tmp/escape"), false);
            Os.symlink("missing", db.getPath());
            try {
                call(provider, lookup, false);
            } finally {
                require(db.delete(), "unlink probe");
            }
            JSONArray events = new JSONArray().put("START").put("STOP").put("START");
            JSONObject values = new JSONObject()
                                    .put("target", "ñ 🌙")
                                    .put("enabled", true)
                                    .put("events", events);
            JSONObject write =
                request("apply").put("clear", true).put("values", values);
            call(provider, write, true);
            require(!direct.contains("old") && direct.getBoolean("enabled", false),
                "clear and put");
            require("ñ 🌙".equals(direct.getString("target", null)), "UTF-8");
            require(new HashSet<>(Arrays.asList("START", "STOP"))
                        .equals(direct.getStringSet("events", null)),
                "native set");
            JSONObject read =
                call(new PrivatePreferences(context), request("all"), true)
                    .getJSONObject("values");
            require(
                read.getJSONArray("events").length() == 2 && read.getBoolean("enabled"),
                "all");
            require(call(provider, request("all").put("file", "other"), true)
                        .getJSONObject("values")
                        .length()
                    == 0,
                "file isolation");
            call(provider, request("all").put("file", "../escape"), false);
            call(provider, write.put("mode", 1), false);
            call(provider,
                write.put("mode", 0).put("values",
                    new JSONObject().put(
                        "events", new JSONArray().put("START").put(1))),
                false);
            require(direct.contains("enabled"), "invalid edit must not clear");
            JSONObject mixed = new JSONObject()
                                   .put("preferences", request("all"))
                                   .put("predecessor", true);
            require(!new JSONObject(provider.call(mixed.toString())).getBoolean("ok"),
                "mixed scope");
            call(provider,
                write.put("clear", false)
                    .put("values", new JSONObject().put("enabled", JSONObject.NULL)),
                true);
            require(!direct.contains("enabled") && direct.contains("target"), "remove");
            call(provider, write.put("clear", true).put("values", new JSONObject()),
                true);
            require(direct.getAll().isEmpty(), "clear only");
            provider.close();
            result.putString("stream", "PASS PrivatePreferences\n");
            code = Activity.RESULT_OK;
        } catch (Exception | AssertionError failure) {
            result.putString("stream", failure.toString());
        } finally {
            if ("org.ziranlang.privatepreferences.test".equals(
                    context.getPackageName())) {
                context.deleteSharedPreferences(FILE);
                context.deleteSharedPreferences("other");
            }
            finish(code, result);
        }
    }
}
