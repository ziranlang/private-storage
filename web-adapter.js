// IndexedDB operations for the original Emscripten IDBFS layout.
addToLibrary({
  $zxPrivateStorage__deps: ["zx_private_storage_web_row_bytes"],
  $zxPrivateStorage: {
    storeName: "FILE_DATA",
    mounts: undefined,
    databases: undefined,
    writes: undefined,
    closed: false,
    channel: undefined,

    row(value, maxBytes) {
      const record = value && typeof value === "object" && !Array.isArray(value);
      const mode = record && typeof value.mode === "number" ? value.mode | 0 : -1;
      const contents = record ? value.contents : undefined;
      if (!(contents instanceof Uint8Array) || contents.byteLength > maxBytes) {
        return [mode, 0, -1];
      }
      const length = contents.byteLength;
      const pointer = _zx_private_storage_web_row_bytes(length);
      HEAPU8.set(contents, pointer);
      return [mode, pointer, length];
    }
  },

  zx_private_storage_adapter_init__deps: [
    "$zxPrivateStorage",
    "zx_private_storage_web_invalidate"
  ],
  zx_private_storage_adapter_init: function () {
    zxPrivateStorage.mounts = new Map();
    zxPrivateStorage.databases = new Map();
    zxPrivateStorage.writes = new Map();
    if (typeof BroadcastChannel === "undefined") {
      return;
    }
    const channel = new BroadcastChannel("ziran-private-storage");
    zxPrivateStorage.channel = channel;
    channel.onmessage = ({ data }) => {
      if (!data || typeof data !== "object" || Array.isArray(data)) {
        return;
      }
      const mount = zxPrivateStorage.mounts.get(data.mount);
      if (mount && typeof data.directory === "string") {
        _zx_private_storage_web_invalidate(mount, Module.zxTextNew(data.directory));
      }
    };
  },

  zx_private_storage_adapter_mount__deps: [
    "$zxPrivateStorage",
    "$UTF8ToString",
    "zx_private_storage_web_mounted"
  ],
  zx_private_storage_adapter_mount: function (mount, pointer, version) {
    const name = UTF8ToString(pointer);
    const { storeName } = zxPrivateStorage;
    let request;
    try {
      request = indexedDB.open(name, version);
    } catch {
      return 0;
    }
    request.onupgradeneeded = () => {
      const db = request.result;
      const store = db.objectStoreNames.contains(storeName)
        ? request.transaction.objectStore(storeName)
        : db.createObjectStore(storeName);
      if (!store.indexNames.contains("timestamp")) {
        store.createIndex("timestamp", "timestamp", { unique: false });
      }
    };
    request.onerror = () => {
      if (!zxPrivateStorage.closed) {
        _zx_private_storage_web_mounted(mount, 0);
      }
    };
    request.onsuccess = () => {
      const db = request.result;
      if (zxPrivateStorage.closed) {
        db.close();
        return;
      }
      zxPrivateStorage.databases.set(mount, db);
      zxPrivateStorage.mounts.set(name, mount);
      db.onversionchange = () => {
        db.close();
        zxPrivateStorage.databases.delete(mount);
        zxPrivateStorage.mounts.delete(name);
        if (!zxPrivateStorage.closed) {
          _zx_private_storage_web_mounted(mount, 0);
        }
      };
      _zx_private_storage_web_mounted(mount, 1);
    };
    return 1;
  },

  zx_private_storage_adapter_close__deps: ["$zxPrivateStorage"],
  zx_private_storage_adapter_close: function () {
    zxPrivateStorage.closed = true;
    zxPrivateStorage.channel?.close();
    for (const db of zxPrivateStorage.databases.values()) {
      db.close();
    }
    zxPrivateStorage.databases.clear();
    zxPrivateStorage.mounts.clear();
  },

  zx_private_storage_adapter_scan__deps: [
    "$zxPrivateStorage",
    "$UTF8ToString",
    "zx_private_storage_web_scan_key",
    "zx_private_storage_web_scan_row",
    "zx_private_storage_web_scanned"
  ],
  zx_private_storage_adapter_scan: function (mount, scan, directory, maxBytes) {
    const { databases, storeName } = zxPrivateStorage;
    const prefix = UTF8ToString(directory) + "/";
    let transaction, cursor;
    try {
      transaction = databases.get(mount).transaction(storeName, "readonly");
      cursor = transaction
        .objectStore(storeName)
        .openCursor(IDBKeyRange.bound(prefix, prefix + "\uffff"));
    } catch {
      return 0;
    }
    cursor.onsuccess = () => {
      const item = cursor.result;
      if (item === null) {
        return;
      }
      const suffix = item.key.slice(prefix.length);
      const action = _zx_private_storage_web_scan_key(scan, Module.zxTextNew(suffix));
      if (action > 0) {
        item.continue(prefix + suffix.slice(0, action - 1) + "0");
        return;
      }
      if (action < 0 && item.value !== undefined) {
        _zx_private_storage_web_scan_row(
          scan,
          ...zxPrivateStorage.row(item.value, maxBytes)
        );
      }
      item.continue();
    };
    transaction.onabort = () => _zx_private_storage_web_scanned(scan, 0);
    transaction.oncomplete = () => _zx_private_storage_web_scanned(scan, 1);
    return 1;
  },

  zx_private_storage_adapter_write__deps: [
    "$zxPrivateStorage",
    "$UTF8ToString",
    "zx_private_storage_web_compare",
    "zx_private_storage_web_settled"
  ],
  zx_private_storage_adapter_write: function (mount, write, path, maxBytes) {
    const { databases, storeName, writes } = zxPrivateStorage;
    let transaction, current, store;
    try {
      transaction = databases.get(mount).transaction(storeName, "readwrite", {
        durability: "strict"
      });
      store = transaction.objectStore(storeName);
      current = store.get(UTF8ToString(path));
    } catch {
      return 0;
    }
    writes.set(write, store);
    current.onsuccess = () => {
      const value = current.result;
      _zx_private_storage_web_compare(
        write,
        value !== undefined,
        ...zxPrivateStorage.row(value, maxBytes)
      );
    };
    function settled(ok) {
      writes.delete(write);
      _zx_private_storage_web_settled(write, ok);
    }
    transaction.onabort = () => settled(0);
    transaction.oncomplete = () => settled(1);
    return 1;
  },

  zx_private_storage_adapter_directory__deps: [
    "$zxPrivateStorage",
    "$UTF8ToString",
    "zx_private_storage_web_directory"
  ],
  zx_private_storage_adapter_directory: function (write, path, end) {
    const store = zxPrivateStorage.writes.get(write);
    const request = store.get(UTF8ToString(path, end));
    request.onsuccess = () => {
      const value = request.result;
      const record = value && typeof value === "object" && !Array.isArray(value);
      const mode = record && typeof value.mode === "number" ? value.mode : NaN;
      _zx_private_storage_web_directory(write, value !== undefined, mode);
    };
  },

  zx_private_storage_adapter_put__deps: ["$zxPrivateStorage", "$UTF8ToString"],
  zx_private_storage_adapter_put: function (write, path, end, mode, bytes, length) {
    const store = zxPrivateStorage.writes.get(write);
    const row = { mode, timestamp: new Date() };
    if (bytes) {
      row.contents = HEAPU8.slice(bytes, bytes + length);
    }
    store.put(row, UTF8ToString(path, end));
  },

  zx_private_storage_adapter_remove__deps: ["$zxPrivateStorage", "$UTF8ToString"],
  zx_private_storage_adapter_remove: function (write, path) {
    zxPrivateStorage.writes.get(write).delete(UTF8ToString(path));
  },

  zx_private_storage_adapter_abort__deps: ["$zxPrivateStorage"],
  zx_private_storage_adapter_abort: function (write) {
    zxPrivateStorage.writes.get(write).transaction.abort();
  },

  zx_private_storage_adapter_post__deps: ["$zxPrivateStorage", "$UTF8ToString"],
  zx_private_storage_adapter_post: function (mount, directory) {
    zxPrivateStorage.channel?.postMessage({
      mount: UTF8ToString(mount),
      directory: UTF8ToString(directory)
    });
  }
});
