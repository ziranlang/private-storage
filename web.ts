// Reads and writes the original Emscripten IDBFS layout through IndexedDB.
const databaseVersion = 21;
const storeName = "FILE_DATA";
const maxBytes = 1024 * 1024;
const fileMode = 0o100600;
const directoryMode = 0o040700;
const kindMask = 0o170000;
const failed = JSON.stringify({ ok: false });
const pending = JSON.stringify({ ok: false, pending: true });
const ready = JSON.stringify({ ok: true, ready: true });
const opening = JSON.stringify({ ok: true, ready: false });

type RecordValue = Record<string, unknown>;
type Outcome = "pending" | "done" | "failed" | "conflict";

interface Entry {
  timestamp: Date;
  mode: number;
  contents?: Uint8Array;
}

interface Snapshot {
  state: "opening" | "ready" | "failed";
  files: Map<string, Entry>;
}

interface Mount {
  name: string;
  database?: IDBDatabase;
  failed: boolean;
  snapshots: Map<string, Snapshot>;
}

function object(value: unknown): RecordValue | undefined {
  return value && typeof value === "object" && !Array.isArray(value)
    ? (value as RecordValue)
    : undefined;
}

function component(value: unknown): value is string {
  return (
    typeof value === "string" &&
    /^[A-Za-z0-9_.-]{1,128}$/.test(value) &&
    value !== "." &&
    value !== ".."
  );
}

function regular(entry: Entry, predecessor: boolean): boolean {
  return (
    (entry.mode & kindMask) === (fileMode & kindMask) &&
    (predecessor || (entry.mode & 0o777) === (fileMode & 0o777)) &&
    entry.contents instanceof Uint8Array &&
    entry.contents.byteLength <= maxBytes
  );
}

function text(entry: Entry | undefined, predecessor: boolean): string | undefined {
  if (entry === undefined || !regular(entry, predecessor)) {
    return undefined;
  }
  try {
    return new TextDecoder("utf-8", { fatal: true, ignoreBOM: true }).decode(
      entry.contents
    );
  } catch {
    return undefined;
  }
}

function createMissingDirectories(
  store: IDBObjectStore,
  mount: Mount,
  folders: string[],
  callback: () => void
): void {
  let index = 0;
  let path = mount.name;
  function next() {
    if (index >= folders.length) {
      callback();
      return;
    }
    path += "/" + folders[index++];
    const directory = store.get(path);
    directory.onsuccess = () => {
      const existing = directory.result as Entry | undefined;
      if (existing === undefined) {
        store.put({ mode: directoryMode, timestamp: new Date() }, path);
      } else if (existing.mode !== directoryMode) {
        store.transaction.abort();
        return;
      }
      next();
    };
  }
  next();
}

export function prepare() {
  const mounts = new Map<string, Mount>();
  const writes = new Map<string, Outcome>();
  const settled: string[] = [];
  const channel =
    typeof BroadcastChannel === "undefined"
      ? undefined
      : new BroadcastChannel("ziran-private-storage");
  let sequence = 0;
  let disposed = false;

  function updateSnapshot(mount: Mount, directory: string, snapshot: Snapshot): void {
    const database = mount.database;
    if (database === undefined || disposed) {
      return;
    }
    const transaction = database.transaction(storeName, "readonly");
    const store = transaction.objectStore(storeName);
    const prefix = directory + "/";
    const range = IDBKeyRange.bound(prefix, prefix + "\uffff");
    const cursor = store.openCursor(range);
    const files = new Map<string, Entry>();
    cursor.onsuccess = () => {
      const item = cursor.result;
      if (item === null) {
        return;
      }
      if (typeof item.key === "string") {
        const name = item.key.slice(prefix.length);
        const first = name.indexOf("/");
        if (first >= 0) {
          // Skip the current subdirectory rather than copying its contents.
          item.continue(prefix + name.slice(0, first) + "0");
          return;
        }
        if (component(name)) {
          files.set(item.key, item.value as Entry);
        }
      }
      item.continue();
    };
    transaction.onabort = () => {
      snapshot.state = "failed";
    };
    transaction.oncomplete = () => {
      snapshot.files = files;
      snapshot.state = "ready";
    };
  }

  function startMount(name: string): Mount {
    const mount: Mount = { name, failed: false, snapshots: new Map() };
    mounts.set(name, mount);
    try {
      const request = indexedDB.open(name, databaseVersion);
      request.onupgradeneeded = () => {
        const database = request.result;
        const store = database.objectStoreNames.contains(storeName)
          ? request.transaction!.objectStore(storeName)
          : database.createObjectStore(storeName);
        if (!store.indexNames.contains("timestamp")) {
          store.createIndex("timestamp", "timestamp", { unique: false });
        }
      };
      request.onerror = () => {
        mount.failed = true;
      };
      request.onsuccess = () => {
        const database = request.result;
        if (disposed) {
          database.close();
          return;
        }
        mount.database = database;
        database.onversionchange = () => {
          mount.failed = true;
          database.close();
        };
        for (const [directory, snapshot] of mount.snapshots) {
          updateSnapshot(mount, directory, snapshot);
        }
      };
    } catch {
      mount.failed = true;
    }
    return mount;
  }

  if (channel !== undefined) {
    channel.onmessage = ({ data }) => {
      const message = object(data);
      const mount =
        typeof message?.mount === "string" ? mounts.get(message.mount) : undefined;
      const directory = message?.directory;
      if (mount === undefined || mount.failed || typeof directory !== "string") {
        return;
      }
      const snapshot = mount.snapshots.get(directory);
      if (snapshot !== undefined) {
        updateSnapshot(mount, directory, snapshot);
      }
    };
  }

  function settle(id: string, outcome: Outcome): void {
    writes.set(id, outcome);
    settled.push(id);
    if (settled.length > 4096) {
      writes.delete(settled.shift()!);
    }
  }

  function change(
    mount: Mount,
    directory: string,
    snapshot: Snapshot,
    folders: string[],
    path: string,
    request: RecordValue
  ): string {
    const remove = request.op === "remove" || request.op === "casRemove";
    const compare = request.op === "casWrite" || request.op === "casRemove";
    const expected = object(request.expected);
    if (
      (!remove && typeof request.text !== "string") ||
      (compare &&
        !(expected?.missing === true && expected.text === undefined) &&
        !(expected?.missing === undefined && typeof expected?.text === "string"))
    ) {
      return failed;
    }
    const contents = remove
      ? undefined
      : new TextEncoder().encode(request.text as string);
    if (contents !== undefined && contents.byteLength > maxBytes) {
      return failed;
    }
    let transaction: IDBTransaction;
    try {
      transaction = mount.database!.transaction(storeName, "readwrite", {
        durability: "strict"
      });
    } catch {
      return failed;
    }
    const id = String(++sequence);
    writes.set(id, "pending");
    const store = transaction.objectStore(storeName);
    const current = store.get(path);
    let result: Entry | undefined;
    let outcome: Outcome = "done";
    current.onsuccess = () => {
      result = current.result as Entry | undefined;
      if (result !== undefined && !regular(result, false)) {
        transaction.abort();
        return;
      }
      if (compare) {
        const matches =
          expected!.missing === true
            ? result === undefined
            : text(result, false) === expected!.text;
        if (!matches) {
          outcome = "conflict";
          return;
        }
      }
      if (contents === undefined) {
        store.delete(path);
        result = undefined;
        return;
      }
      createMissingDirectories(store, mount, folders, () => {
        result = { mode: fileMode, timestamp: new Date(), contents };
        store.put(result, path);
      });
    };
    transaction.onabort = () => settle(id, "failed");
    transaction.oncomplete = () => {
      if (result === undefined) {
        snapshot.files.delete(path);
      } else {
        snapshot.files.set(path, result);
      }
      if (outcome === "done") {
        channel?.postMessage({ mount: mount.name, directory });
      }
      settle(id, outcome);
    };
    return JSON.stringify({ ok: true, id });
  }

  function call(input: string): string {
    let value: RecordValue | undefined;
    try {
      value = object(JSON.parse(input));
    } catch {
      return failed;
    }
    const request = object(value?.request);
    const root = object(value?.tree)?.browserMount;
    const folders = value?.folders;
    if (
      disposed ||
      request === undefined ||
      typeof root !== "string" ||
      !root.startsWith("/") ||
      !component(root.slice(1)) ||
      !Array.isArray(folders) ||
      folders.length > 16 ||
      !folders.every(component)
    ) {
      return failed;
    }
    if (request.op === "status") {
      const result =
        typeof request.id === "string" ? writes.get(request.id) : undefined;
      return result === undefined
        ? failed
        : JSON.stringify({ ok: true, state: result });
    }
    const predecessor = value?.predecessor === true;
    if (
      predecessor &&
      (folders.length !== 0 || (request.op !== "ready" && request.op !== "read"))
    ) {
      return failed;
    }
    const directory = [root, ...folders].join("/");
    const mount = mounts.get(root) ?? startMount(root);
    if (mount.failed) {
      return failed;
    }
    let snapshot = mount.snapshots.get(directory);
    if (snapshot === undefined) {
      snapshot = { state: "opening", files: new Map() };
      mount.snapshots.set(directory, snapshot);
      updateSnapshot(mount, directory, snapshot);
    }
    if (snapshot.state !== "ready") {
      return snapshot.state === "opening"
        ? request.op === "ready"
          ? opening
          : pending
        : failed;
    }
    if (request.op === "ready") {
      return ready;
    }
    if (!component(request.name)) {
      return failed;
    }
    const path = directory + "/" + request.name;
    if (request.op === "read") {
      const entry = snapshot.files.get(path);
      const contents = text(entry, predecessor);
      return entry === undefined || contents !== undefined
        ? JSON.stringify({
            ok: true,
            missing: entry === undefined,
            text: contents ?? ""
          })
        : failed;
    }
    if (
      request.op === "write" ||
      request.op === "casWrite" ||
      request.op === "remove" ||
      request.op === "casRemove"
    ) {
      return change(mount, directory, snapshot, folders, path, request);
    }
    return failed;
  }

  return {
    call,
    dispose() {
      disposed = true;
      channel?.close();
      for (const mount of mounts.values()) {
        mount.database?.close();
      }
      mounts.clear();
      writes.clear();
    }
  };
}
