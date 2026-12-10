#include "scope.h"
#include "zx/json.h"

static ZxValue table_record(ZxRuntime *r, ZxValue table, const char *const *fields,
                            size_t count) {
  ZxValue result = zx_object(r, NULL, NULL, 0);
  for (size_t i = 0; i < count; i++) {
    ZxValue key = zx_utf8(r, fields[i]);
    zx_set(r, result, key, zx_lua_text(r, zx_get(r, table, key)));
  }
  return result;
}

static ZxValue tree_record(ZxRuntime *r, ZxValue tree) {
  if (tree.type != ZX_TABLE && tree.type != ZX_OBJECT) {
    return tree;
  }
  ZxValue key = zx_utf8(r, "androidPredecessor");
  ZxValue predecessor = zx_get(r, tree, key);
  if (tree.type == ZX_TABLE || predecessor.type == ZX_TABLE) {
    const char *fields[] = {"desktopDirectory", "desktopOverride", "browserMount",
                            "androidPredecessor"};
    tree = table_record(r, tree, fields, sizeof fields / sizeof *fields);
    if (predecessor.type == ZX_TABLE) {
      const char *legacy[] = {"file", "prefix", "suffix"};
      zx_set(r, tree, key,
             table_record(r, predecessor, legacy, sizeof legacy / sizeof *legacy));
    }
  }
  return tree;
}

static ZxValue folder_list(ZxRuntime *r, ZxValue folders) {
  if (folders.type != ZX_TABLE) {
    return folders;
  }
  ZxValue length = zx_get(r, folders, zx_utf8(r, "length"));
  if (length.type != ZX_NUMBER || length.number < 0 ||
      length.number > PRIVATE_STORAGE_DIRECTORY_LIMIT) {
    return zx_null();
  }
  size_t count = (size_t)length.number;
  ZxValue entries[PRIVATE_STORAGE_DIRECTORY_LIMIT];
  for (size_t i = 0; i < count; i++) {
    entries[i] = zx_lua_text(r, zx_get(r, folders, zx_number((double)i)));
  }
  return zx_array(r, entries, count);
}

static ZxValue exchange(ZxRuntime *r, const ZxValue *scope, int predecessor,
                        ZxValue operation) {
  ZxValue keys[] = {zx_utf8(r, "tree"), zx_utf8(r, "folders"),
                    zx_utf8(r, "predecessor"), zx_utf8(r, "request")};
  ZxValue fields[] = {tree_record(r, scope[1]), folder_list(r, scope[2]),
                      predecessor ? zx_boolean(1) : zx_void(), operation};
  ZxValue request = zx_json_stringify(r, zx_object(r, keys, fields, 4));
  return zx_call(r, scope[0], &request, 1);
}

static ZxValue send(ZxRuntime *r, ZxValue self, const ZxValue *args, size_t count) {
  if (!count) {
    return zx_void();
  }
  const ZxValue *scope = self.heap->items;
  ZxValue parsed = zx_json_parse(r, args[0], 1);
  return exchange(r, scope, zx_truth(scope[3]), zx_get(r, parsed, zx_utf8(r, "value")));
}

static ZxValue document_path(ZxRuntime *r, ZxValue fn, const ZxValue *args,
                             size_t count) {
  (void)fn;
  if (count != 4) {
    zx_error("private document path expects a service, tree, folders and name");
  }
  ZxValue keys[] = {zx_utf8(r, "op"), zx_utf8(r, "name")};
  ZxValue fields[] = {zx_utf8(r, "documentPath"), zx_lua_text(r, args[3])};
  ZxValue response = exchange(r, args, 0, zx_object(r, keys, fields, 2));
  if (response.type != ZX_STRING) {
    return zx_void();
  }
  ZxValue parsed = zx_json_parse(r, response, 1);
  ZxValue result = zx_get(r, parsed, zx_utf8(r, "value"));
  if (result.type == ZX_OBJECT && zx_truth(zx_get(r, result, zx_utf8(r, "ok")))) {
    ZxValue path = zx_get(r, result, zx_utf8(r, "path"));
    if (path.type == ZX_STRING) {
      return path;
    }
  }
  return zx_void();
}

static ZxValue transport(ZxRuntime *r, ZxValue fn, const ZxValue *args, size_t count) {
  (void)fn;
  if (count != 4) {
    zx_error("private storage transport expects a service, tree, folders and "
             "predecessor flag");
  }
  return zx_native_closure(r, send, args, count);
}

void zx_private_storage_register(ZxRuntime *r, void *host) {
  (void)host;
  zx_register_native(r, "private-storage.transport", transport);
  zx_register_native(r, "private-storage.documentPath", document_path);
}
