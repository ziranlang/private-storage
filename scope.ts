import { service } from "ziran";
import { zx_private_transport, zx_private_document_path } from "./client.c";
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
const scopedTransport = zx_private_transport as (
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

/** A private file path for a native document library. Unavailable in browsers. */
export function privateDocumentPath(
  tree: FileTree,
  folders: string[],
  name: string
): string | undefined {
  return zx_private_document_path(storage, tree, folders, name) as string | undefined;
}

// The predecessor's relative files can only be read and imported by the host.
export function predecessorDocuments(tree: FileTree): ReadableDocuments {
  return documentClient("", scopedTransport(storage, tree, [], true));
}
