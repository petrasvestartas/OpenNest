// Runs one job of docs/javascripts/opennest_live.js in Node: node tools/web/run.mjs < job.json > result.json
import { createRequire } from 'node:module';
import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import vm from 'node:vm';

const require = createRequire(import.meta.url);
const here = path.join(path.dirname(fileURLToPath(import.meta.url)), '../../docs/javascripts');
vm.runInThisContext(readFileSync(path.join(here, 'opennest_worker.js'), 'utf8'));
const engines = {};
export async function run(job, send = () => {}) {
  const name = OpenNestRun.engineOf(job);
  engines[name] ??= require(path.join(here, 'wasm', `opennest_${name}.js`))();
  return OpenNestRun.run(await engines[name], job, send);
}
if (process.argv[1] === fileURLToPath(import.meta.url)) {
  const job = JSON.parse(readFileSync(0, 'utf8')), steps = [];
  const one = async j => { const s = []; const r = await run(j, i => s.push(i)); if (j.trace) r.trace = s; return r; };
  const result = Array.isArray(job) ? [] : await one(job);
  if (Array.isArray(job)) for (const j of job) result.push(await one(j));
  process.stdout.write(JSON.stringify(result));
}
