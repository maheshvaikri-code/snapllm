// Compares the models that SnapLLM suggests (src/model_advice.cpp) with Hugging Face: the files must still be
// there, with the same size and a free license. Needs internet, so it is not a part of CI.
//   node scripts/check_suggested_models.mjs

import { readFileSync } from 'node:fs';

const source = readFileSync(new URL('../src/model_advice.cpp', import.meta.url), 'utf8');
const models = [...source.matchAll(/"([\w.-]+\/[\w.-]+)", "([\w.-]+\.gguf)", (\d+)\}/g)].map(([, repository, file, size]) => ({ repository, file, size: Number(size) }));
if (models.length === 0) throw new Error('No models found in src/model_advice.cpp');

const problems = await Promise.all(models.map(async ({ repository, file, size }) => {
  const reply = await fetch(`https://huggingface.co/api/models/${repository}?blobs=true`);
  if (!reply.ok) return `${repository}: HTTP ${reply.status}`;
  const { siblings, tags, gated } = await reply.json();
  const found = siblings.find(({ rfilename }) => rfilename === file);
  if (!found) return `${repository}: ${file} is missing`;
  if (found.size !== size) return `${repository}: ${file} has ${found.size} bytes, not ${size}`;
  if (gated) return `${repository}: wants people to accept conditions`;
  return tags.includes('license:apache-2.0') ? '' : `${repository}: the license is not Apache 2.0`;
}));
const found = problems.filter(Boolean);
console.log(found.length ? found.join('\n') : `All ${models.length} suggested models are as expected`);
process.exitCode = found.length ? 1 : 0;
