package com.ziran.modules;

import android.app.Activity;
import android.app.Instrumentation;
import android.content.Context;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.system.Os;
import java.io.File;
import java.io.RandomAccessFile;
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

    private static void recording(RecordingFiles provider, String op, String path,
        Object expected, Object... fields) throws Exception {
        JSONObject request = new JSONObject().put("op", op).put("path", path);
        for (int i = 0; i < fields.length; i += 2)
            request.put((String) fields[i], fields[i + 1]);
        JSONObject result = new JSONObject(
            provider.call(new JSONObject().put("recording", request).toString()));
        if (expected == null) {
            require(!result.getBoolean("ok") && !result.getString("error").isEmpty(),
                "expected rejection " + request);
            return;
        }
        require(result.getBoolean("ok") && expected.equals(result.get("value")),
            request + " returned " + result);
    }

    private static void binary(RecordingFiles files, File root) throws Exception {
        String path = "probe/night/bytes";
        byte[] expected = new byte[4098];
        StringBuilder chunk = new StringBuilder(8192);
        for (int i = 0; i < 4096; i++) {
            expected[i] = (byte) i;
            chunk.append(Character.forDigit((i >> 4) & 15, 16));
            chunk.append(Character.forDigit(i & 15, 16));
        }
        expected[4096] = (byte) 0x80;
        expected[4097] = (byte) 0xff;
        recording(files, "writeBytes", path, true, "hex", chunk.toString());
        recording(files, "appendBytes", path, true, "hex", "80ff");
        recording(files, "appendBytes", path, true, "hex", "");
        for (String op : new String[] {"writeBytes", "appendBytes"}) {
            for (Object bad :
                new Object[] {"0", "00g0", "FF", "００", 42, chunk + "00"}) {
                recording(files, op, path, null, "hex", bad);
            }
            recording(files, op, "", null, "hex", "00");
            recording(files, op, "../outside", null, "hex", "00");
        }
        try (RandomAccessFile input = new RandomAccessFile(new File(root, path), "r")) {
            byte[] actual = new byte[expected.length];
            input.readFully(actual);
            require(Arrays.equals(expected, actual) && input.read() == -1,
                "binary bytes changed");
        }
        recording(files, "writeBytes", path, true, "hex", "");
        recording(files, "length", path, 0);
        recording(files, "delete", path, true);
    }

    private static void recordings(Context context) throws Exception {
        RecordingFiles files = new RecordingFiles(context);
        File root = context.getNoBackupFilesDir();
        String path = "probe/night/log";
        recording(files, "root", "", root.getAbsolutePath());
        recording(files, "isDirectory", "", true);
        recording(files, "mkdirs", "probe/night", true);
        recording(files, "mkdirs", "probe/night", false);
        binary(files, root);
        recording(files, "open", path, null, "mode", "r");
        recording(files, "open", path, null, "mode", "rws");
        recording(files, "exists", path, false);
        recording(files, "open", path, true, "mode", "rw");
        recording(files, "exists", path, true);
        recording(files, "write", path, true, "text", "old");
        recording(files, "write", path, true, "text", "é");
        recording(files, "append", path, true, "text", "🌙\n");
        recording(files, "open", path, true, "mode", "r");
        recording(files, "read", path, "é🌙\n");
        recording(files, "length", path, 7);
        recording(files, "readBytes", path, "c3a9", "offset", 0, "length", 2);
        recording(files, "readBytes", path, "f09f8c990a", "offset", 2, "length", 8192);
        recording(files, "readBytes", path, "", "offset", 7, "length", 1);
        recording(files, "readBytes", path, "", "offset", 0, "length", 0);
        recording(files, "readBytes", path, null, "offset", -1, "length", 1);
        recording(files, "readBytes", path, null, "offset", 0, "length", -1);
        recording(files, "readBytes", path, null, "offset", 0, "length", 8193);
        recording(files, "readByte", path, 195, "offset", 0);
        recording(files, "readByte", path, -1, "offset", 7);
        recording(files, "readByte", path, null, "offset", -1);
        recording(files, "setLength", path, null, "length", 1.5);
        recording(files, "setLength", path, true, "length", 2);
        recording(files, "read", path, "é");
        recording(files, "list", path, JSONObject.NULL);
        JSONObject listing = new JSONObject(
            files.call("{\"recording\":{\"op\":\"list\",\"path\":\"probe/night\"}}"));
        require(
            listing.getJSONArray("value").toString().equals("[\"log\"]"), "list names");
        for (String bad : new String[] {"/abs", "../outside", "probe/./night",
                 "probe//night", "probe/", "a\\b", "a\0b"}) {
            recording(files, "exists", bad, null);
            recording(files, "rename", path, null, "to", bad);
        }
        recording(files, "delete", "", null);
        recording(files, "rename", path, null, "to", "");
        File link = new File(root, "probe/link");
        Os.symlink(new File(root, "probe/night").getPath(), link.getPath());
        recording(files, "writeBytes", "probe/link/log", null, "hex", "00");
        recording(files, "appendBytes", "probe/link/log", null, "hex", "00");
        recording(files, "write", "probe/link/log", null, "text", "bad");
        recording(files, "rename", path, null, "to", "probe/link/moved");
        require(link.delete(), "unlink");
        Os.symlink(new File(root, "missing").getPath(), link.getPath());
        recording(files, "open", "probe/link", null, "mode", "rw");
        require(link.delete(), "unlink dangling");
        recording(files, "rename", path, true, "to", "probe/saved");
        recording(files, "read", "probe/saved", "é");
        recording(files, "delete", "probe/saved", true);
        recording(files, "delete", "probe/night", true);
        recording(files, "delete", "probe", true);
        files.close();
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
            recordings(context);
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
            JSONObject identity = new JSONObject().put("op", "packageName");
            require(context.getPackageName().equals(
                        call(provider, identity, true).getString("packageName")),
                "installed application package");
            call(provider, identity.put("packageName", "another.app"), false);
            call(provider, request("packageName"), false);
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
            result.putString("stream", "PASS PrivatePreferences RecordingFiles\n");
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
