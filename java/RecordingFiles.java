package com.ziran.modules;

import android.content.Context;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructStat;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

/** Stateless file operations in the application's no-backup directory. */
public final class RecordingFiles {
    private final Context context;

    public RecordingFiles(Context context) {
        this.context = context;
    }

    public void close() {
    }

    public String call(String wire) {
        return dispatch(context, wire);
    }

    private static String string(JSONObject request, String key) throws JSONException {
        Object value = request.get(key);
        if (!(value instanceof String)
            || !StandardCharsets.UTF_8.newEncoder().canEncode((String) value))
            throw new IllegalArgumentException("Invalid " + key);
        return (String) value;
    }

    // Validate the entire chunk before opening a potentially truncating stream.
    private static byte[] binary(JSONObject request) throws JSONException {
        Object value = request.get("hex");
        if (!(value instanceof String)) {
            throw new IllegalArgumentException("Expected hex string");
        }
        String hex = (String) value;
        if (hex.length() > 8192 || hex.length() % 2 != 0) {
            throw new IllegalArgumentException("Invalid binary chunk size");
        }
        byte[] bytes = new byte[hex.length() / 2];
        String digits = "0123456789abcdef";
        for (int i = 0; i < bytes.length; i++) {
            int high = digits.indexOf(hex.charAt(2 * i));
            int low = digits.indexOf(hex.charAt(2 * i + 1));
            if (high < 0 || low < 0) {
                throw new IllegalArgumentException("Expected lowercase hex");
            }
            bytes[i] = (byte) (high * 16 + low);
        }
        return bytes;
    }

    private static long position(JSONObject request, String key) throws JSONException {
        Object value = request.get(key);
        if (!(value instanceof Integer || value instanceof Long)
            || ((Number) value).longValue() < 0)
            throw new IllegalArgumentException("Invalid " + key);
        return ((Number) value).longValue();
    }

    private static File resolve(File root, String path)
        throws ErrnoException, IOException {
        File file = root;
        if (path.isEmpty())
            return root;
        for (String part : path.split("/", -1)) {
            if (part.isEmpty() || part.equals(".") || part.equals("..")
                || part.indexOf('\\') >= 0 || part.indexOf('\0') >= 0)
                throw new IOException("Invalid recording path");
            file = new File(file, part);
            try {
                StructStat stat = Os.lstat(file.getPath());
                if (!OsConstants.S_ISDIR(stat.st_mode)
                    && !(OsConstants.S_ISREG(stat.st_mode) && stat.st_nlink == 1))
                    throw new IOException("Unsafe recording path");
            } catch (ErrnoException missing) {
                if (missing.errno != OsConstants.ENOENT)
                    throw missing;
            }
        }
        return file;
    }

    private static Object execute(File root, JSONObject request)
        throws IOException, JSONException, ErrnoException {
        String op = string(request, "op");
        File file = resolve(root, string(request, "path"));
        switch (op) {
            case "root":
                if (!file.equals(root))
                    throw new IOException("Expected empty root path");
                return root.getAbsolutePath();
            case "exists":
                return file.exists();
            case "isDirectory":
                return file.isDirectory();
            case "mkdirs":
                return file.mkdirs();
            case "list":
                String[] names = file.list();
                return names == null ? JSONObject.NULL
                                     : new JSONArray(Arrays.asList(names));
            case "length":
                return file.length();
        }
        if (file.equals(root))
            throw new IOException("Protected recording root");
        switch (op) {
            case "delete":
                return file.delete();
            case "rename":
                File target = resolve(root, string(request, "to"));
                if (target.equals(root))
                    throw new IOException("Protected recording root");
                return file.renameTo(target);
            case "write":
            case "append":
            case "writeBytes":
            case "appendBytes":
                byte[] bytes = op.endsWith("Bytes")
                    ? binary(request)
                    : string(request, "text").getBytes(StandardCharsets.UTF_8);
                try (FileOutputStream output =
                         new FileOutputStream(file, op.startsWith("append"))) {
                    output.write(bytes);
                }
                return true;
            case "read":
                try (InputStreamReader input = new InputStreamReader(
                         new FileInputStream(file), StandardCharsets.UTF_8)) {
                    StringBuilder text = new StringBuilder();
                    char[] buffer = new char[8192];
                    int count;
                    while ((count = input.read(buffer)) != -1)
                        text.append(buffer, 0, count);
                    return text.toString();
                }
            case "open":
                String mode = string(request, "mode");
                if (!mode.equals("r") && !mode.equals("rw"))
                    throw new IOException("Invalid recording mode");
                try (RandomAccessFile handle = new RandomAccessFile(file, mode)) {
                    return true;
                }
            case "readBytes":
                long requested = position(request, "length");
                if (requested > 8192)
                    throw new IOException("Recording read exceeds 8192 bytes");
                try (RandomAccessFile input = new RandomAccessFile(file, "r")) {
                    input.seek(position(request, "offset"));
                    byte[] block = new byte[(int) requested];
                    int n = input.read(block);
                    if (n <= 0)
                        return "";
                    String digits = "0123456789abcdef";
                    char[] hex = new char[n * 2];
                    for (int i = 0; i < n; i++) {
                        hex[2 * i] = digits.charAt((block[i] & 255) >>> 4);
                        hex[2 * i + 1] = digits.charAt(block[i] & 15);
                    }
                    return new String(hex);
                }
            case "readByte":
                try (RandomAccessFile input = new RandomAccessFile(file, "r")) {
                    input.seek(position(request, "offset"));
                    return input.read();
                }
            case "setLength":
                long length = position(request, "length");
                try (RandomAccessFile output = new RandomAccessFile(file, "rw")) {
                    output.setLength(length);
                }
                return true;
            default:
                throw new IOException("Unknown recording operation");
        }
    }

    // Serialize path checks and mutations across all service instances in this process.
    private static synchronized String dispatch(Context context, String wire) {
        try {
            JSONObject envelope = new JSONObject(wire);
            File root = context.getNoBackupFilesDir();
            if (envelope.length() != 1 || root == null
                || !OsConstants.S_ISDIR(Os.lstat(root.getPath()).st_mode))
                throw new IOException("Invalid recording scope");
            Object value = execute(root, envelope.getJSONObject("recording"));
            return new JSONObject().put("ok", true).put("value", value).toString();
        } catch (
            IOException | ErrnoException | JSONException | RuntimeException failure) {
            return "{\"ok\":false,\"error\":" + JSONObject.quote(failure.toString())
                + "}";
        }
    }
}
