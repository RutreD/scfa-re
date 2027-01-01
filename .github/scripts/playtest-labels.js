// Labels a report made with the form .github/ISSUE_TEMPLATE/faf-develop.yml by its answers: GitHub gives each issue of a
// form the same labels, whatever was chosen in it.
// Run by .github/workflows/playtest-labels.yml through actions/github-script, and by
// `node .github/scripts/playtest-labels.js`, which compares the answers below with the form and tries some reports.
//
// A label that a person set or removed is left alone, as on a pull request (pr-labels.js).

const { KNOWN, syncLabels } = require('./pr-labels.js');

// The question, then the label of each answer; null: none.
/**
 * @type {Record<string, Record<string, string | null>>}
 */
const ANSWERS = {
  'What kind of problem is it?': {
    Desync: 'parity: desync',
    'Crash or freeze': 'crash',
    Performance: 'performance',
    Visual: 'area: render',
    'Something else': null,
  },
  'Which build is it?': { '64-bit (x64)': 'arch: x64', '32-bit (x86)': 'arch: x86', "I can't tell": null },
};
const DECIDED = new Set(Object.values(ANSWERS).flatMap((labels) => Object.values(labels)).filter((label) => label !== null));

/**
 * The labels for the text of a report, or null when it wasn't made with the form.
 * @param {string | null | undefined} body
 */
function wantedLabels(body) {
  // GitHub writes each question as a heading, with the answer below it.
  const lines = (body ?? '').split(/\r?\n/).map((line) => line.trim());
  const want = new Set();
  for (const [question, labels] of Object.entries(ANSWERS)) {
    const at = lines.indexOf(`### ${question}`);
    if (at < 0) return null;
    const answer = lines.slice(at + 1).find((line) => line !== '');
    const label = answer !== undefined && Object.hasOwn(labels, answer) ? labels[answer] : null;
    if (label) want.add(label);
  }
  return want;
}

/**
 * @param {Run<IssueContext>} run
 */
async function run({ github, context, core }) {
  const { repo } = context;
  const number = context.payload.issue.number;
  // Read again: the event can be older than the latest edit.
  const { data: issue } = await github.rest.issues.get({ ...repo, issue_number: number });
  const want = wantedLabels(issue.body);
  if (want === null) {
    core.info(`#${number}: not made with the form`);
    return;
  }
  await syncLabels({ github, core, repo, number, want, decide: DECIDED });
}
module.exports = run;

async function test() {
  const fs = require('fs');
  const path = require('path');
  const assert = require('assert');

  // Each question of the form with its answers, as the form has them.
  const form = fs.readFileSync(path.join(__dirname, '..', 'ISSUE_TEMPLATE', 'faf-develop.yml'), 'utf8').replaceAll('\r\n', '\n');
  for (const [question, labels] of Object.entries(ANSWERS)) {
    const field = form.split(/^  - type: /m).find((text) => text.includes(`      label: ${question}\n`));
    assert(field, `the form doesn't ask "${question}"`);
    assert.deepStrictEqual([...field.matchAll(/^        - (.+)$/gm)].map((m) => m[1]), Object.keys(labels), question);
  }
  for (const name of [...DECIDED, 'bug']) assert(KNOWN.has(name), `"${name}" is not in .github/labels.json`);

  /**
   * @param {string} kind
   * @param {string} build
   */
  const report = (kind, build) => `### What kind of problem is it?\n\n${kind}\n\n### What happened?\n\nVisual\n\n### Which build is it?\n\n${build}\n\n### Other files\n\n_No response_`;
  /**
   * @param {string | null} body
   */
  const labels = (body) => { const want = wantedLabels(body); return want && [...want]; };
  assert.deepStrictEqual(labels(report('Desync', '64-bit (x64)')), ['parity: desync', 'arch: x64']);
  assert.deepStrictEqual(labels(report('Crash or freeze', '32-bit (x86)').replaceAll('\n', '\r\n')), ['crash', 'arch: x86']);
  assert.deepStrictEqual(labels(report('Something else', "I can't tell")), []);
  assert.deepStrictEqual(labels(report('constructor', '')), []);
  assert.strictEqual(labels('The game crashes. What kind of problem is it?'), null);
  assert.strictEqual(labels(null), null);

  // A whole run: the kind was changed from a crash to a desync, and a maintainer had removed the build's label.
  /**
   * @param {string} body
   */
  const changesOf = async (body) => {
    /**
     * @type {string[]}
     */
    const changes = [];
    const issues = {
      get: async () => ({ data: { body } }),
      listLabelsOnIssue: [{ name: 'bug' }, { name: 'crash' }],
      listEvents: [
        { event: 'labeled', label: { name: 'crash' }, actor: { type: 'Bot' } },
        { event: 'unlabeled', label: { name: 'arch: x64' }, actor: { type: 'User', login: 'someone' } },
      ],
      /**
       * @param {{ issue_number: number, labels: string[] }} ask
       */
      addLabels: async ({ issue_number: number, labels: names }) => changes.push(`${number} + ${names}`),
      /**
       * @param {{ issue_number: number, name: string }} ask
       */
      removeLabel: async ({ issue_number: number, name }) => changes.push(`${number} - ${name}`),
    };
    const context = { repo: { owner: 'o', repo: 'r' }, payload: { issue: { number: 7, body: 'old' } } };
    const standIn = { github: { rest: { issues }, paginate: async (/** @type {unknown[]} */ list) => list }, context, core: { info() {} } };
    await run(/** @type {any} */ (standIn));
    return changes;
  };
  assert.deepStrictEqual(await changesOf(report('Desync', '64-bit (x64)')), ['7 + parity: desync', '7 - crash']);
  assert.deepStrictEqual(await changesOf('Written without the form'), []);
  console.log('playtest-labels.js: the form and the labels fit');
}

if (require.main === module) test().catch((error) => { console.error(error); process.exitCode = 1; });
