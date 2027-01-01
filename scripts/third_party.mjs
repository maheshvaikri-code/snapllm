// The list of everything that SnapLLM contains, and its licenses.
//
//   node scripts/third_party.mjs --write        Update THIRD_PARTY_LICENSES.txt
//   node scripts/third_party.mjs --check        Fail if it is out of date
//   node scripts/third_party.mjs --sbom FILE    Write the list as CycloneDX JSON
//
// Needs `npm --prefix desktop-app ci` first, except for --sbom. Libraries in `external`
// are listed in external/libraries.json; those of the web UI come from its lock file.

import crypto from 'node:crypto';
import fs from 'node:fs';
import path from 'node:path';

const root = path.resolve(import.meta.dirname, '..');
const ui = path.join(root, 'desktop-app');
const licensesFile = path.join(root, 'THIRD_PARTY_LICENSES.txt');
const read = (...parts) => fs.readFileSync(path.join(...parts), 'utf8').replaceAll('\r\n', '\n');

const problems = [];
const libraries = JSON.parse(read(root, 'external', 'libraries.json'));

// A library that is updated or added must also change in the list
for (const { name, check } of libraries) {
  if (check && !read(root, 'external', check[0]).includes(check[1])) {
    problems.push(`${name}: "${check[1]}" is not in external/${check[0]}. Update external/libraries.json.`);
  }
}
const listed = libraries.map((library) => library.path);
const notLibraries = /(^|\/)(CMakeLists\.txt|README\.md|LICENSE[^/]*|libraries\.json|hash\.(cpp|h)|zip\.h|hash)$/;
for (const folder of ['', 'llama.cpp/vendor', 'llama.cpp/vendor/hash', 'stable-diffusion.cpp/thirdparty']) {
  for (const entry of fs.readdirSync(path.join(root, 'external', folder))) {
    const file = path.posix.join(folder, entry);
    if (!entry.startsWith('.') && !notLibraries.test(file) && !listed.includes(file)) {
      problems.push(`external/${file} is not in external/libraries.json`);
    }
  }
}

const lock = JSON.parse(read(ui, 'package-lock.json'));
const packages = Object.entries(lock.packages)
  .filter(([folder, entry]) => folder && !entry.dev && !entry.devOptional && !entry.optional)
  .map(([folder, entry]) => ({
    folder,
    name: folder.slice(folder.lastIndexOf('node_modules/') + 'node_modules/'.length),
    version: entry.version,
    license: entry.license ?? (folder === 'node_modules/format' ? 'MIT' : undefined),
    integrity: entry.integrity,
  }))
  .sort((a, b) => (a.folder < b.folder ? -1 : 1));
for (const { name, license } of packages) {
  if (!license) problems.push(`${name}: its license is not known`);
}

if (problems.length) {
  console.error(problems.join('\n'));
  process.exit(1);
}

/// The text of a license, from its own file or from a comment in the source code.
const libraryLicense = ({ name, text, from, say }) => {
  if (say) return say;
  const content = read(root, 'external', text);
  if (!from) return content.trim();
  const begin = content.lastIndexOf('\n', content.indexOf(from)) + 1;
  const end = content.indexOf('*/', begin);
  if (!content.includes(from) || end < 0) throw new Error(`The license of ${name} was not found`);
  return content.slice(begin, end).replace(/^ \* ?/gm, '').trim();
};

const packageLicense = ({ folder, name, license }) => {
  const files = fs.readdirSync(path.join(ui, folder)).filter((file) => /^(licen[sc]e|copying|notice)/i.test(file)).sort();
  if (files.length) return files.map((file) => read(ui, folder, file).trim()).join('\n\n');
  const { author, homepage, repository } = JSON.parse(read(ui, folder, 'package.json'));
  const about = [typeof author === 'string' ? author : author?.name, homepage ?? repository?.url ?? repository];
  return `${name} does not include a license text. Its author declares: ${license}.\n${about.filter(Boolean).join('\n')}`;
};

const licenses = () => {
  const groups = new Map();       // Many packages have the same text
  const add = (title, text) => groups.set(text, [...(groups.get(text) ?? []), title]);
  for (const library of libraries) {
    add([library.name, library.version, `(${library.license})`].filter(Boolean).join(' '), libraryLicense(library));
  }
  for (const entry of packages) add(`${entry.name} ${entry.version} (${entry.license})`, packageLicense(entry));
  // Its tables for East Asian text are by Adobe, with an own license
  const tables = path.join(ui, 'node_modules', 'pdfjs-dist', 'cmaps', 'LICENSE');
  add('Adobe CMap resources, in pdfjs-dist (BSD-3-Clause)', read(tables).replace(/^%%Copyright: ?-*/gm, '').trim());
  const line = '='.repeat(80);
  return [
    'SnapLLM contains the following software of others. SnapLLM itself has the license in\nthe file LICENSE. This file is made by scripts/third_party.mjs.',
    ...[...groups].map(([text, titles]) => `${line}\n${[...new Set(titles)].join('\n')}\n${line}\n\n${text}`),
  ].join('\n\n') + '\n';
};

const sbom = () => {
  const version = JSON.parse(read(ui, 'package.json')).version;
  const license = (name) => (name === 'public domain' ? [{ license: { name: 'Public domain' } }]
    : / (OR|AND) /.test(name) ? [{ expression: name }] : [{ license: { id: name } }]);
  const self = `pkg:github/maheshvaikri-code/snapllm@v${version}`;
  const components = [
    ...libraries.map((library) => ({
      type: 'library',
      'bom-ref': `external/${library.path}`,
      name: library.name,
      ...(library.version && { version: library.version }),
      ...(library.note && { description: library.note }),
      licenses: license(library.license),
      ...(library.source && {
        purl: `pkg:${library.source.toLowerCase()}${library.version ? `@${library.tag ?? library.version}` : ''}`,
      }),
    })),
    ...packages.map((entry) => ({
      type: 'library',
      'bom-ref': entry.folder,
      name: entry.name,
      version: entry.version,
      ...(entry.integrity?.startsWith('sha512-') && {
        hashes: [{ alg: 'SHA-512', content: Buffer.from(entry.integrity.slice(7), 'base64').toString('hex') }],
      }),
      licenses: license(entry.license),
      purl: `pkg:npm/${entry.name.replaceAll('@', '%40')}@${entry.version}`,
    })),
  ];
  const list = {
    version: 1,
    metadata: {
      component: {
        type: 'application', 'bom-ref': self, name: 'SnapLLM', version, licenses: license('MIT'), purl: self,
      },
    },
    components,
    dependencies: [{ ref: self, dependsOn: components.map((component) => component['bom-ref']) }],
  };
  // GitHub signs only lists with a serial number. This one is made from the content: the same list has the same number
  const hash = crypto.createHash('sha256').update(JSON.stringify(list)).digest('hex');
  const serial = [hash.slice(0, 8), hash.slice(8, 12), `8${hash.slice(13, 16)}`, `8${hash.slice(17, 20)}`, hash.slice(20, 32)].join('-');
  return JSON.stringify({
    bomFormat: 'CycloneDX', specVersion: '1.6', serialNumber: `urn:uuid:${serial}`, ...list,
  }, null, 2) + '\n';
};

const [mode, file] = process.argv.slice(2);
if (mode === '--write') {
  fs.writeFileSync(licensesFile, licenses());
} else if (mode === '--check') {
  if (!fs.existsSync(licensesFile) || read(licensesFile) !== licenses()) {
    console.error('THIRD_PARTY_LICENSES.txt is out of date. Run: node scripts/third_party.mjs --write');
    process.exit(1);
  }
} else if (mode === '--sbom' && file) {
  fs.writeFileSync(file, sbom());
} else {
  console.error('Usage: node scripts/third_party.mjs --write | --check | --sbom FILE');
  process.exit(2);
}
console.log(`${libraries.length} bundled libraries, ${packages.length} packages of the web UI`);
