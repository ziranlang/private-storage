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
