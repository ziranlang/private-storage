#include "scope.h"
#include <ziran_value.h>

static void set(zx_value object, const char *name, zx_value value) {
  zxv_set(object, zxv_string(name), value);
}

static zx_value get(zx_value object, const char *name) {
  return zxv_get(object, zxv_string(name));
}

static int record(zx_value value) {
  return !zxv_equal(value, zxv_null()) && !zxv_is_array(value) &&
         zxv_equal(zxv_typeof(value), zxv_string("object"));
}

/* Materialize the declared fields at send time. Lua tables use the same
 * field reads as ZX records, including the nested predecessor description. */
static zx_value tree_record(zx_value tree) {
  if (!record(tree)) {
    return tree;
  }
  zx_value result = zxv_object();
  set(result, "desktopDirectory", get(tree, "desktopDirectory"));
  set(result, "desktopOverride", get(tree, "desktopOverride"));
  set(result, "browserMount", get(tree, "browserMount"));
  zx_value previous = get(tree, "androidPredecessor");
  if (record(previous)) {
    zx_value source = zxv_object();
    set(source, "file", get(previous, "file"));
    set(source, "prefix", get(previous, "prefix"));
    set(source, "suffix", get(previous, "suffix"));
    previous = source;
  }
  set(result, "androidPredecessor", previous);
  return result;
}

static zx_value folder_list(zx_value folders) {
  if (!record(folders)) {
    return folders;
  }
  zx_value length = get(folders, "length");
  if (!zxv_is_number(length)) {
    return zxv_null();
  }
  double count = zxv_as_number(length);
  if (!(count >= 0 && count <= PRIVATE_STORAGE_DIRECTORY_LIMIT) ||
      count != (int)count) {
    return zxv_null();
  }
  zx_value result = zxv_array();
  for (int i = 0; i < count; i++) {
    zx_value key = zxv_number(i);
    zxv_set(result, key, zxv_get(folders, key));
  }
  return result;
}

static zx_value exchange(zx_value transport, zx_value tree, zx_value folders,
                         int predecessor, zx_value operation) {
  zx_value request = zxv_object();
  set(request, "tree", tree_record(tree));
  set(request, "folders", folder_list(folders));
  if (predecessor) {
    set(request, "predecessor", zxv_boolean(1));
  }
  set(request, "request", operation);
  return zxv_call1(transport, zxv_json_stringify(request));
}

static zx_value send(zx_value scope, zx_value args) {
  if (!zxv_length(args)) {
    return zxv_undefined();
  }
  zx_value parsed = zxv_json_parse_safe(zxv_get(args, zxv_number(0)));
  return exchange(get(scope, "transport"), get(scope, "tree"), get(scope, "folders"),
                  zxv_truth(get(scope, "predecessor")), get(parsed, "value"));
}

zx_value zx_private_document_path(zx_value transport, zx_value tree, zx_value folders,
                                  zx_value name) {
  zx_value request = zxv_object();
  set(request, "op", zxv_string("documentPath"));
  set(request, "name", name);
  zx_value response = exchange(transport, tree, folders, 0, request);
  if (zxv_is_string(response)) {
    zx_value result = get(zxv_json_parse_safe(response), "value");
    if (record(result) && zxv_truth(get(result, "ok"))) {
      zx_value path = get(result, "path");
      if (zxv_is_string(path)) {
        return path;
      }
    }
  }
  return zxv_undefined();
}

zx_value zx_private_transport(zx_value transport, zx_value tree, zx_value folders,
                              zx_value predecessor) {
  zx_value scope = zxv_object();
  set(scope, "transport", transport);
  set(scope, "tree", tree);
  set(scope, "folders", folders);
  set(scope, "predecessor", predecessor);
  return zxv_bind(send, scope);
}
