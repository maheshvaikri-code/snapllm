// Text of Word files. A .docx file is a ZIP archive with the text as XML.

import { UnreadableFile } from './readDocument';

const MAX_XML_BYTES = 100 * 1024 * 1024;
const damaged = () => new UnreadableFile('This Word file is damaged and cannot be read.');

async function inflate(data: Uint8Array): Promise<Uint8Array> {
  const reader = new Blob([data as BlobPart]).stream().pipeThrough(new DecompressionStream('deflate-raw')).getReader();
  const parts: Uint8Array[] = [];
  let size = 0;
  for (;;) {
    const { done, value } = await reader.read();
    if (done) break;
    size += value.length;
    if (size > MAX_XML_BYTES) {  // A small file can unpack to an endless one
      void reader.cancel();
      throw new UnreadableFile('This Word file is too large.');
    }
    parts.push(value);
  }
  const all = new Uint8Array(size);
  let position = 0;
  for (const part of parts) {
    all.set(part, position);
    position += part.length;
  }
  return all;
}

/** One file of a ZIP archive */
async function unzip(archive: Uint8Array, wanted: string): Promise<Uint8Array | null> {
  const view = new DataView(archive.buffer, archive.byteOffset, archive.byteLength);
  let end = archive.length - 22;
  while (end >= 0 && end > archive.length - 66_000 && view.getUint32(end, true) !== 0x06054b50) end -= 1;
  if (end < 0 || view.getUint32(end, true) !== 0x06054b50) throw damaged();
  let entry = view.getUint32(end + 16, true);
  for (let left = view.getUint16(end + 10, true); left > 0; left -= 1) {
    if (view.getUint32(entry, true) !== 0x02014b50) throw damaged();
    const nameSize = view.getUint16(entry + 28, true);
    if (new TextDecoder().decode(archive.subarray(entry + 46, entry + 46 + nameSize)) === wanted) {
      const header = view.getUint32(entry + 42, true);
      const start = header + 30 + view.getUint16(header + 26, true) + view.getUint16(header + 28, true);
      const data = archive.subarray(start, start + view.getUint32(entry + 20, true));
      return view.getUint16(entry + 10, true) === 0 ? data : inflate(data);
    }
    entry += 46 + nameSize + view.getUint16(entry + 30, true) + view.getUint16(entry + 32, true);
  }
  return null;
}

function textOf(node: Element): string {
  let text = '';
  for (const child of Array.from(node.children)) {
    switch (child.localName) {
      case 't': text += child.textContent ?? ''; break;
      case 'tab': text += '\t'; break;
      case 'br': case 'cr': text += '\n'; break;
      case 'Fallback': break;  // The same text again, for older programs
      case 'p': text += `${textOf(child)}\n\n`; break;
      case 'tc': text += `${textOf(child).trim()} | `; break;
      case 'tr': text += `${textOf(child).trim()}\n`; break;
      case 'tbl': text += `${textOf(child)}\n`; break;
      default: text += textOf(child);
    }
  }
  return text;
}

export async function textOfDocx(archive: Uint8Array): Promise<string> {
  let xml: Uint8Array | null;
  try {
    xml = await unzip(archive, 'word/document.xml');
  } catch (error) {
    throw error instanceof UnreadableFile ? error : damaged();
  }
  if (!xml) throw damaged();
  const document = new DOMParser().parseFromString(new TextDecoder().decode(xml), 'application/xml');
  const body = Array.from(document.documentElement.children).find((element) => element.localName === 'body');
  if (!body) throw damaged();
  return textOf(body).replace(/\n{3,}/g, '\n\n').trim();
}
