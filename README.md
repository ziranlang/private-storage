# Private storage

`privateDocuments(tree, folders)` gives an application a fixed directory with
atomic UTF-8 reads, writes, removals and compare-and-write. A host can mediate
that scope for an isolated guest. The provider accepts only ASCII names of up
to 128 bytes and UTF-8 documents of up to 1 MiB.

The ZX client assembles scoped requests and reads replies using the same
portable document client as Storage. Filesystem operations and IndexedDB
transactions belong to the `private-storage` service.

On Linux the root is the specified directory under the user's XDG data home.
A registered environment override can select an existing private root. On
Android the root is the app's existing files directory. Subdirectories are
0700 and files are 0600. The providers use directory-relative file descriptors,
reject symlinks and serialize mutations with a directory lock. The separate
read-only predecessor scope reads the startup working directory on Linux or
the app's files directory on Android.

`privateDocumentPath(tree, folders, name)` gives the host a path for a native
document library on Linux or Android. It creates the same private directories
on demand and checks any existing file. The library is responsible for saving
the file with mode 0600. An unavailable or invalid path returns `undefined`,
including in browsers.

The browser uses the mount's original IndexedDB database and the IDBFS v21
`FILE_DATA` format. It writes file and directory entries in one transaction,
validates UTF-8 and reports write success after transaction completion. The
format is documented in the [Emscripten IDBFS source](https://raw.githubusercontent.com/emscripten-core/emscripten/3.1.56/src/library_idbfs.js).

## Recording files

Android and Linux accept these requests. On Linux the root is
`$XDG_DATA_HOME/<package>/no_backup` for the application ID in
`ZIRAN_ANDROID_PACKAGE`, folders are created with mode 0700 and files with 0600.

Send `{"recording":{"op":"append","path":"night/log","text":"42\n"}}` to
`private-storage`. Replies are `{"ok":true,"value":...}` or
`{"ok":false,"error":"..."}`. Paths use slash-separated relative names under
`Context.getNoBackupFilesDir()`. Only the empty string denotes the root.
Traversal, empty components, symlinks and linked regular files are rejected.

- `root` returns the absolute directory for the empty path. `exists`,
  `isDirectory`, `mkdirs`, `delete` and `rename` (relative `to`) return Java
  File booleans. `list` returns names or null. `length` returns bytes.
- `write` and `append` take UTF-8 `text`. `read` returns the UTF-8 content.
- `writeBytes` and `appendBytes` take `hex` with two lowercase ASCII hex digits
  per byte, up to 4096 bytes per call. `writeBytes` creates or truncates even
  for an empty string. Send subsequent chunks with `appendBytes`. Invalid
  chunks fail before the file opens. Each successful call returns `value:true`.
- `open` checks `mode` (`r` or `rw`) and closes the file immediately.
  `readBytes` reads up to `length` bytes (0–8192) from a nonnegative `offset`.
  It returns lowercase hexadecimal, with an empty string at EOF or for zero length.
  `readByte` takes a byte `offset` and returns 0–255 or -1 at EOF.
  `setLength` takes a byte `length`. Successful writes, opens and resizes
  return true.

The existing C99 document store uses a different root and document semantics.
On Android they reuse its JSON and JNI transport with Android API 35 SDK
`Os.lstat`, `File` and `RandomAccessFile` for host I/O. The standalone probe
exercises these operations and path checks inside its own Android sandbox.

## Private settings and database paths

On Linux the launcher must set `ZIRAN_ANDROID_PACKAGE` to the application ID.
Without that identity the service refuses preference and database requests.
The service reuses the private document provider's directory checks, locking,
UTF-8 validation and atomic file replacement, and the `ziran/json` host codec.
It stores typed JSON in `$XDG_DATA_HOME/<package>/shared_prefs/<file>.json`
and resolves database names under `$XDG_DATA_HOME/<package>/databases`.
The usual XDG default applies. The database library must create files with
mode 0600. Both edit operations finish the write before returning on Linux.
Android continues to use `PrivatePreferences.java` and its SDK storage.

Run `python3 -B modules/private-storage/tests/linux.py` from the SDK root to
check the service contract, isolation, invalid batches and concurrent writers.
`python3 -B tests/compiler/kotlin_android_context/linux.py` verifies Kotlin
callers across separate Linux processes.

The application can call `private-storage` with a single `preferences` object.
`{"preferences":{"op":"packageName"}}` returns the application ID
in `packageName` and rejects any other fields.
File operations require `file` (one ASCII component), `mode` (0 for `MODE_PRIVATE`)
and `op`. No package name or directory is accepted. Scoped document clients
cannot send these operations through their `request` field. Predecessor imports
continue to use their separate read-only provider.

- `all` returns `{ok:true,values}` from `SharedPreferences.getAll()`.
- `apply` and `commit` take `clear` (boolean) and `values` (object). Strings,
  booleans and arrays of strings represent strings, booleans and string sets.
  Numbers use `{type:"int"|"long"|"float",value:string}` in both directions
  to preserve type and precision. A null edit removes a key. The editor publishes
  the batch once. `apply` returns `{ok:true}` after the in-memory update and
  `commit` also returns `committed`, Android's persistent write result.
- `databasePath` returns `{ok:true,parent,name}` for `Context.getDatabasePath`
  inside the application's database directory. It rejects linked database files.

Invalid requests return `{ok:false}`. File names and keys use 1–128 ASCII
letters, digits, dots, underscores or hyphens, excluding `.` and `..`. Messages
are bounded to 1 MiB. The Android provider uses the SDK directly. The reference
implementations reviewed were AOSP API 36.1 `ContextImpl` and
`SharedPreferencesImpl` (Apache 2.0). Existing private-storage C99 routing and
JNI transport handle the service boundary. No Android storage code is copied.

Run `tests/android/check.sh` to compile the provider and instrumentation against
Android API 35. The standalone test manifest targets only its own test package.

`tests/android/check.sh --apk` packages the provider and probe as
`build/PreferencesProbe.apk` using Android Build Tools 35.0.0. Set
`ANDROID_DEBUG_STORE_PASSWORD` for the local Android debug keystore. The build
checks alignment and the APK signature. It does not access a device. The test
component is `org.ziranlang.privatepreferences.test/com.ziran.modules.PreferencesProbe`.
