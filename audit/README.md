# Private storage source review

This review traces the guest document adapter, Linux and Android filesystem
provider, browser IndexedDB provider, service registration, and package
manifest. The report records the reviewed revisions and source fingerprints.

The host chooses each document tree and passes a scoped client into the
application. Both providers validate names and preserve the predecessor
scope as read-only. Linux opens the validated directories and file relative
to directory descriptors and checks ownership and mode. Native compare and
write holds the directory lock through comparison and mutation. Replacements
sync a new 0600 file, rename it, and sync the directory. An unsuccessful
final sync can leave the change visible with its crash durability uncertain.
On Android the application files directory is supplied by the platform.
[Android app-specific files](https://developer.android.com/training/data-storage/app-specific)

The browser provider reads the original IDBFS database schema. Compare and
write reads the current row and applies the mutation in one IndexedDB
transaction. The completion handler settles a successful mutation after
commit and refreshes the writing provider's local view. Other current
providers refresh on a notification when BroadcastChannel is available.
Browser policy still governs the life of the storage bucket.
[Indexed Database API](https://w3c.github.io/IndexedDB/),
[IDBFS v21 provider source](https://raw.githubusercontent.com/emscripten-core/emscripten/3.1.56/src/library_idbfs.js),
[Storage Standard](https://storage.spec.whatwg.org/)

The provider stores plaintext and relies on Linux user permissions, the
Android application sandbox, or the browser origin. The host's decision to
expose a document client grants its scope. Each provider's operation and size
checks protect document format. Trusted callers still control aggregate
storage and the number of active scopes.

A local native integration check exercised scoped storage, read-only predecessor
migration and layout state (`6141cfa03734571b85efb05fd78c0a0ac7ef`). The browser integration check exercised malformed row handling, durable compare
and write, and isolation using Chromium and the original IDBFS store
(`a54bded2e75a214c51c3563f7333a5a178c7`).

The Android predecessor provider opens a named shared preference file when
its corresponding document is absent from the app files directory. It strips
the configured prefix and suffix, validates both names, and bounds the result
by its UTF-8 size. The predecessor participant only reads. The private Android
emulator check seeded previous settings and a previous version of a document.
It confirmed that the document took precedence and that migrated preferences,
UTF-8, theme and output file modes matched the expected application state
(`f8de92c9aef8d9bbf0de296f6be83ccaba7e`).

The manifest follow-up reviewed `8acca46`. Its Storage pin incorporates the
reviewed crypto revision used for account document names. The subsequent
Storage commit `147959f` only records the review. The Private Storage
provider sources matched their review hashes.

The Android host dependency follow-up reviewed `685d60b`.
The shared host resolves app Java classes through the application class
loader on native-created threads. The provider source files matched
their review hashes and the manifest pins match the current cohort.

The package dependency follow-up reviewed `b2e0a46`. The
manifest aligns the exact dependency commits with the shared C bytes
revision. The previously reviewed provider source hashes matched.

The SDK follow-up reviewed `8c57f6d`. The package manifest pins match the
SDK cohort. The existing provider source hashes match the preceding review.

The declaration refresh advances the peer manifest pins for
ziran/host@3e9b517b8be8, ziran/storage@e626bcebd723.

Source follow-up at `e7bb206`. Compared scope.ts with its prior reviewed
fingerprint. The only source change is the import of fixed host or UI
bindings from the canonical core. The called binding, arguments, and
provider implementations are identical.

Verified exact SDK peer pins for ziran/storage@1cb610c4ab74. The storage C
port retains the typed document, account-scope and compare-and-write
contracts used by this module.
