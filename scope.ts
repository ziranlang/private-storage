import { native, service } from "ziran";
import { documentClient } from "../storage/client";
import type { ReadableDocuments, RemovableDocuments } from "../storage/client";

export interface FileTree {
  desktopDirectory: string;
  desktopOverride?: string;
  browserMount: string;
  androidPredecessor?: { file: string; prefix: string; suffix: string };
}

type Transport = (request: string) => string | undefined;

const storage = service("private-storage");
const scopedTransport = native("private-storage.transport") as (
  transport: Transport,
  tree: FileTree,
  folders: string[],
  predecessor: boolean
) => Transport;

export function privateDocuments(
  tree: FileTree,
  folders: string[]
): RemovableDocuments {
  return documentClient("", scopedTransport(storage, tree, folders, false));
}

// The predecessor's relative files can only be read and imported by the host.
export function predecessorDocuments(tree: FileTree): ReadableDocuments {
  return documentClient("", scopedTransport(storage, tree, [], true));
}
