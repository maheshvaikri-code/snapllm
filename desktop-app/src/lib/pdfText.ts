// Text of PDF files, with Mozilla's PDF.js. Loaded only when somebody adds a PDF.

import { getDocument, GlobalWorkerOptions } from 'pdfjs-dist/legacy/build/pdf.mjs';
import PdfWorker from 'pdfjs-dist/legacy/build/pdf.worker.min.mjs?worker';
import { UnreadableFile } from './readDocument';

// Tables that some Chinese, Japanese and Korean files need
const TABLES = import.meta.glob<string>('/node_modules/pdfjs-dist/cmaps/*.bcmap', { query: '?url', import: 'default', eager: true });

class Tables {
  async fetch({ filename }: { kind: string; filename: string }): Promise<Uint8Array> {
    const url = TABLES[`/node_modules/pdfjs-dist/cmaps/${filename}`];
    if (!url) throw new Error(`${filename} is not available`);
    // Small ones are part of the program, where fetch() is not allowed to read them
    const [head, data] = url.split(',');
    if (head.startsWith('data:')) return Uint8Array.from(atob(data), (sign) => sign.charCodeAt(0));
    return new Uint8Array(await (await fetch(url)).arrayBuffer());
  }
}

/** Joins words that were split at the end of a line. */
export const joinLines = (text: string): string => text.replace(/(\p{Ll})-\n(\p{Ll})/gu, '$1$2');

/** Pages are separated by a form feed, so that the server knows their numbers. */
export async function textOfPdf(data: Uint8Array): Promise<string> {
  GlobalWorkerOptions.workerPort ??= new PdfWorker();
  const loading = getDocument({
    data, BinaryDataFactory: Tables, cMapUrl: '/', cMapPacked: true,
    // Nothing is drawn, so fonts and images are not needed
    useWorkerFetch: false, useWasm: false, disableFontFace: true, useSystemFonts: false, maxImageSize: 0,
  });
  try {
    const pdf = await loading.promise;
    const pages: string[] = [];
    for (let number = 1; number <= pdf.numPages; number += 1) {
      const page = await pdf.getPage(number);
      const { items } = await page.getTextContent();
      pages.push(joinLines(items.map((item) => ('str' in item ? item.str + (item.hasEOL ? '\n' : '') : '')).join('')).replace(/\f/g, ' '));
      page.cleanup();
    }
    if (!pages.some((page) => page.trim())) {
      throw new UnreadableFile('This PDF has only pictures of pages. Turn them into text first, with a program that has OCR.');
    }
    return pages.join('\f');
  } catch (error) {
    if (error instanceof UnreadableFile) throw error;
    if ((error as Error).name === 'PasswordException') throw new UnreadableFile('This PDF is protected with a password.');
    console.error('[Documents] PDF:', error);
    throw new UnreadableFile('This PDF is damaged and cannot be read.');
  } finally {
    await loading.destroy();
  }
}
