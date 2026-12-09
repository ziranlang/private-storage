import { parseJson } from "ziran";
import { service } from "ziran/host";
import { documentClient } from "../storage/client";
import type { ReadableDocuments, RemovableDocuments } from "../storage/client";

export interface FileTree {
  desktopDirectory: string;
  desktopOverride?: string;
  browserMount: string;
  androidPredecessor?: { file: string; prefix: string; suffix: string };
}

const storage = service("private-storage");

export function privateDocuments(
  tree: FileTree,
  folders: string[]
): RemovableDocuments {
  return documentClient("", (request) => {
    const parsed = parseJson(request);
    return storage(JSON.stringify({ tree, folders, request: parsed.value }));
  });
}

// The predecessor's relative files can only be read and imported by the host.
export function predecessorDocuments(tree: FileTree): ReadableDocuments {
  return documentClient("", (request) => {
    const parsed = parseJson(request);
    return storage(
      JSON.stringify({ tree, folders: [], predecessor: true, request: parsed.value })
    );
  });
}
