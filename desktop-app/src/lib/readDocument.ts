// Gets the text out of a file, in the browser. The server only ever receives text.

/** More than this is not one document. */
export const MAX_FILE_BYTES = 200 * 1024 * 1024;
/** What the server accepts for one document */
export const MAX_TEXT_BYTES = 8 * 1024 * 1024;

/** A problem that is explained to the user as it is */
export class UnreadableFile extends Error {}

const BLOCKS = 'address,article,aside,blockquote,dd,div,dl,dt,fieldset,figcaption,figure,footer,form,h1,h2,h3,h4,h5,h6,header,hr,li,main,nav,ol,p,pre,section,table,tr,ul';

/** Scripts in the page do not run: a parsed document is never shown. */
export function textOfHtml(html: string): string {
  const page = new DOMParser().parseFromString(html, 'text/html');
  page.querySelectorAll('script, style, noscript, template, svg').forEach((element) => element.remove());
  page.querySelectorAll('br').forEach((element) => element.replaceWith('\n'));
  page.querySelectorAll('td, th').forEach((element) => element.append(' '));
  page.querySelectorAll(BLOCKS).forEach((element) => element.append('\n'));
  return (page.body.textContent ?? '').replace(/[ \t]+/g, ' ').replace(/ ?\n ?/g, '\n').replace(/\n{3,}/g, '\n\n').trim();
}

/** Text files say nothing about their encoding, except with some first bytes. */
export function decodeText(bytes: Uint8Array): string {
  if (bytes[0] === 0xff && bytes[1] === 0xfe) return new TextDecoder('utf-16le').decode(bytes);
  if (bytes[0] === 0xfe && bytes[1] === 0xff) return new TextDecoder('utf-16be').decode(bytes);
  if (bytes.subarray(0, 100_000).includes(0)) {
    throw new UnreadableFile('This kind of file cannot be read. Use PDF, Word (.docx), web pages or text files.');
  }
  try {
    return new TextDecoder('utf-8', { fatal: true }).decode(bytes);
  } catch {
    return new TextDecoder('windows-1252').decode(bytes);
  }
}

export async function readDocument(file: File): Promise<string> {
  if (file.size > MAX_FILE_BYTES) throw new UnreadableFile('This file is larger than 200 MB.');
  const bytes = new Uint8Array(await file.arrayBuffer());
  const ending = file.name.toLowerCase().split('.').pop();
  let text: string;
  if (ending === 'pdf') text = await (await import('./pdfText')).textOfPdf(bytes);
  else if (ending === 'docx') text = await (await import('./docxText')).textOfDocx(bytes);
  else if (ending === 'html' || ending === 'htm') text = textOfHtml(decodeText(bytes));
  else text = decodeText(bytes);
  if (!text.trim()) throw new UnreadableFile('This file has no text.');
  if (new Blob([text]).size > MAX_TEXT_BYTES) throw new UnreadableFile('This file has more than 8 MB of text. Split it into several.');
  return text;
}
