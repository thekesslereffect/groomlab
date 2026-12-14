// SPDX-License-Identifier: Apache-2.0
import fs from 'node:fs';
import path from 'node:path';

/**
 * Example images live in public/examples and are produced from Maya separately,
 * so any of them may be missing. These helpers run at build time (server
 * components only) so the site can fall back gracefully.
 */
const examplesDir = path.join(process.cwd(), 'public', 'examples');

export interface ExampleInfo {
  src: string;
  width: number;
  height: number;
}

/** The image's public URL and pixel size, or null when the file is missing. */
export function getExample(name: string): ExampleInfo | null {
  const file = path.join(examplesDir, name);
  let fd: number | undefined;
  try {
    fd = fs.openSync(file, 'r');
    const header = Buffer.alloc(65536);
    const read = fs.readSync(fd, header, 0, header.length, 0);
    const isPng = header.readUInt32BE(0) === 0x89504e47;
    const size = isPng
      ? { width: header.readUInt32BE(16), height: header.readUInt32BE(20) }
      : (jpegSize(header.subarray(0, read)) ?? { width: 1600, height: 900 });
    return { src: `/examples/${name}`, ...size };
  } catch {
    return null;
  } finally {
    if (fd !== undefined) fs.closeSync(fd);
  }
}

/** A JPEG's pixel size from its start-of-frame segment, or null when it isn't in `data`. */
function jpegSize(data: Buffer): { width: number; height: number } | null {
  if (data.length < 4 || data[0] !== 0xff || data[1] !== 0xd8) return null;
  let at = 2;
  while (at + 9 < data.length) {
    if (data[at] !== 0xff) return null;
    const marker = data[at + 1];
    if (marker === 0xff) {
      at += 1;  // fill byte
      continue;
    }
    // SOF0-SOF15, except DHT (C4), JPG (C8) and DAC (CC): height then width.
    if (marker >= 0xc0 && marker <= 0xcf && marker !== 0xc4 && marker !== 0xc8 && marker !== 0xcc) {
      return { height: data.readUInt16BE(at + 5), width: data.readUInt16BE(at + 7) };
    }
    at += 2 + data.readUInt16BE(at + 2);
  }
  return null;
}

export function hasExample(name: string): boolean {
  return getExample(name) !== null;
}
