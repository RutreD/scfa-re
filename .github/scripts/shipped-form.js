// The form of the game that people get, with the recorded profile and ThinLTO, takes 10 to 35 minutes to build. A pull
// request waits for it only when it reaches the simulation, or the compiler and its options, or what the libraries are
// made of: there the optimizer itself can break something. Every other one builds the plain form, and master builds the
// shipped one after the merge. When that fails, one issue says so.
// https://github.com/Draiget/scfa-re/issues/1076
//
// `reaches` runs in .github/workflows/linux-client.yml and android-client.yml, `tell` in shipped-form.yml and `release` in
// nightly-release.yml, all through actions/github-script. `node .github/scripts/shipped-form.js` tries the three.

const fs = require('fs');
const path = require('path');
const { SIM_PATHS } = require('./pr-sim-impact.js');

const ROOT = path.join(__dirname, '..', '..');

// What no shipped program is optimized from in another way. A file that is not here asks for the shipped form, so a new
// folder does too until somebody has looked at it.
const OUTSIDE = [
  /^(docs|tests|android|decomp|launch|mcp|docker)\//,
  /^tools\/(?!linux\/)/,
  /^\.github\/(?!actions\/|workflows\/(linux|android)-client\.yml$|scripts\/shipped-form\.js$)/,
  /^cmake\/launch\//,
  /^data\//, // scripts, effects and pictures. SIM_PATHS has those of the simulation
  /^src\/(editor|online|update|steampipe)\//,
  /^[^/]+\.(md|toml)$/,
  /^(LICENSE|scfa|scfa\.cmd|build\.ps1|\.gitignore|\.gitattributes|\.clang-format|\.clang-tidy|\.clangd|\.shellcheckrc)$/,
];
const NEVER_OUTSIDE = [...SIM_PATHS, /^src\/(.+\/)?CMakeLists\.txt$/];

// The workflows that build the shipped form on master, and their jobs that do. The others of a run say nothing about it.
/**
 * @type {Record<string, RegExp>}
 */
const WORKFLOWS = {
  'linux-client.yml': /^released-client$/,
  'android-client.yml': /^build$/,
  'android-sim.yml': /^(build \(.+\)|test-arm64)$/,
  'shipped-tests.yml': /^(linux|windows \(.+\)|macos)$/, // ALL_TESTS: every test, at night
};
const ALL_TESTS = 'shipped-tests.yml'; // what a release asks for
const OLDEST_DAYS = 7; // an older result says nothing about a release of today
const TITLE = 'Build: the form of the game that people get fails on master';
const LABELS = ['bug', 'area: build'];

/**
 * What decides about a file of src/: the two lists of src/sim_sources.cmake (the engine's sources that only the client has,
 * and the exceptions), and the files that the other sources include, from whatever folder.
 * @typedef {{ client: RegExp[], sim: RegExp[], included: Set<string> }} Sources
 */

/**
 * @param {RegExp[]} list @param {string} text
 */
const has = (list, text) => list.some((pattern) => pattern.test(text));

/**
 * The lists. @param {string} text
 */
function clientOnly(text) {
  /**
   * @param {string} name
   */
  const list = (name) => {
    const block = new RegExp(`^set\\(${name}\\n([\\s\\S]*?"\\))$`, 'm').exec(text.replaceAll('\r\n', '\n'));
    const patterns = [...(block?.[1] ?? '').matchAll(/^ {2}"(.+)"\)?$/gm)].map((m) => new RegExp(m[1].replaceAll('\\\\', '\\')));
    if (patterns.length === 0) throw new Error(`src/sim_sources.cmake has no list ${name}`);
    return patterns;
  };
  return { client: list('_scfa_client_only_patterns'), sim: list('_scfa_sim_patterns') };
}

/**
 * @param {string} file @param {{ client: RegExp[], sim: RegExp[] }} lists
 */
function ofTheClientAlone(file, lists) {
  const source = /^src\/(.+)$/.exec(file)?.[1];
  return Boolean(source && has(lists.client, source) && !has(lists.sim, source));
}

/**
 * Reads src/ of this checkout. @returns {Sources}
 */
function readSources() {
  const lists = clientOnly(fs.readFileSync(path.join(ROOT, 'src', 'sim_sources.cmake'), 'utf8'));
  const files = new Set(fs.readdirSync(path.join(ROOT, 'src'), { recursive: true })
    .map((name) => `src/${name.replaceAll('\\', '/')}`).filter((name) => /\.\w+$/.test(name))); // no folders
  const next = [...files].filter((file) => /\.(c|cc|cpp)$/.test(file) && !has(OUTSIDE, file) && !ofTheClientAlone(file, lists));
  /**
   * @type {Set<string>}
   */
  const included = new Set();
  for (let file = next.pop(); file !== undefined; file = next.pop()) {
    for (const [, name] of fs.readFileSync(path.join(ROOT, file), 'utf8').matchAll(/^[ \t]*#[ \t]*include[ \t]*["<]([^">\n]+)[">]/gm)) {
      const found = [path.posix.join(path.posix.dirname(file), name), `src/${name}`].find((one) => files.has(one));
      if (found && !included.has(found)) {
        included.add(found);
        next.push(found);
      }
    }
  }
  return { ...lists, included };
}

/**
 * The first changed file that asks for the shipped form, or null.
 * @param {string[]} files
 * @param {Sources} sources
 */
function reaching(files, sources) {
  return files.find((file) => has(NEVER_OUTSIDE, file) || sources.included.has(file)
    || !(has(OUTSIDE, file) || ofTheClientAlone(file, sources))) ?? null;
}

/**
 * Sets the output `shipped` to 'true' or 'false'.
 * @param {Run<PullRequestContext | PushContext>} run
 */
async function reaches({ github, context, core }) {
  /**
   * @param {boolean} shipped @param {string} why
   */
  const answer = (shipped, why) => {
    core.info(`${shipped ? 'The shipped form' : 'The plain form'}: ${why}`);
    core.setOutput('shipped', String(shipped));
  };
  if (context.eventName !== 'pull_request') return answer(true, 'no pull request waits for it');
  const { repo, payload } = context;
  const { number, changed_files: count } = /** @type {PullRequestContext['payload']} */ (payload).pull_request;
  const files = await github.paginate(github.rest.pulls.listFiles, { ...repo, pull_number: number, per_page: 100 });
  if (files.length === 0 || files.length < count) return answer(true, `GitHub names ${files.length} of ${count} changed files`);
  const names = files.flatMap((f) => (f.previous_filename ? [f.filename, f.previous_filename] : [f.filename]));
  const file = reaching(names, readSources());
  answer(file !== null, file ?? `none of the ${files.length} changed files reaches the simulation, the compiler or a library`);
}

/**
 * How the jobs of a run ended that build the shipped form, or null when they did not come to an end.
 * @param {GitHub} github
 * @param {Repo} repo
 * @param {WorkflowRun} run
 * @param {RegExp} which
 * @returns {Promise<{ good: boolean, jobs: string[] } | null>}
 */
async function verdict(github, repo, run, which) {
  if (run.conclusion === 'success') return { good: true, jobs: [] };
  if (run.conclusion === 'startup_failure') return { good: false, jobs: ['GitHub cannot start the workflow'] };
  const jobs = await github.paginate(github.rest.actions.listJobsForWorkflowRun, { ...repo, run_id: run.id, per_page: 100 });
  const builds = jobs.filter((job) => which.test(job.name));
  const bad = builds.filter((job) => job.conclusion === 'failure' || job.conclusion === 'timed_out');
  if (bad.length > 0) return { good: false, jobs: bad.map((job) => job.name) };
  return builds.length > 0 && builds.every((job) => job.conclusion === 'success') ? { good: true, jobs: [] } : null;
}

/**
 * How a workflow stands on master: its last good run, and before that the newest one that failed (with its failed jobs) and
 * the first one that did. A run that did not come to an end says nothing.
 * @param {GitHub} github
 * @param {Repo} repo
 * @param {string} workflow a key of WORKFLOWS
 */
async function standing(github, repo, workflow) {
  const { data } = await github.rest.actions.listWorkflowRuns({
    ...repo, workflow_id: workflow, branch: 'master', status: 'completed', per_page: 50,
  });
  let newest = null;
  let bad = null;
  for (const run of data.workflow_runs.filter((one) => one.event !== 'pull_request')) { // the newest first
    const ended = await verdict(github, repo, run, WORKFLOWS[workflow]);
    if (ended?.good) return { newest, bad, good: run };
    if (ended) {
      bad = run;
      newest ??= { run, jobs: ended.jobs };
    }
  }
  return { newest, bad, good: null };
}

/**
 * Whether a release may go out, by the newest result of all tests on the shipped form. Sets the outputs `hold` ('true' or
 * 'false'), `line`, which says why, and `tested`, the commit that they ran on, or nothing. Only a release that starts by itself is held: who starts one by hand reads the line.
 * @param {Run<WorkflowRunContext>} run
 */
async function release({ github, context, core }, now = Date.now()) {
  const { newest, good } = await standing(github, context.repo, ALL_TESTS);
  const last = newest?.run ?? good;
  const days = last ? (now - Date.parse(last.created_at)) / 86_400_000 : Infinity;
  let line = 'Shipped tests: no run on master came to an end, so nothing says that this release passes its tests';
  if (last) line = `Shipped tests: ${newest ? `failed (${newest.jobs.join(', ')})` : 'passed'} on ${last.head_sha.slice(0, 9)}, ${last.html_url}`;
  const old = last !== null && !(days <= OLDEST_DAYS);
  if (old) line += `. That is ${Math.floor(days)} days old, more than ${OLDEST_DAYS}`;
  const fine = good !== null && newest === null && !old;
  const byItself = context.eventName === 'workflow_run' || context.actor === 'github-actions[bot]';
  if (!fine) {
    line += byItself ? '. Nothing is published.' : '. Started by hand, so it goes on.';
    core.warning(line);
  }
  core.setOutput('hold', String(!fine && byItself));
  core.setOutput('line', line);
  core.setOutput('tested', last?.head_sha ?? '');
}

/**
 * Keeps the one issue about master's builds: opens, renews or closes it. It asks GitHub each time how the builds stand, so
 * a run of this that was lost is made good by the next one.
 * @param {Run<WorkflowRunContext>} run
 */
async function tell({ github, context, core }) {
  const { repo } = context;
  const failed = [];
  for (const workflow of Object.keys(WORKFLOWS)) {
    const { newest, bad, good } = await standing(github, repo, workflow);
    if (!newest || !bad) continue;
    failed.push({
      name: newest.run.name,
      url: newest.run.html_url,
      sha: newest.run.head_sha.slice(0, 9),
      jobs: newest.jobs,
      since: good
        ? `[${good.head_sha.slice(0, 9)}...${bad.head_sha.slice(0, 9)}](https://github.com/${repo.owner}/${repo.repo}/compare/${good.head_sha}...${bad.head_sha})`
        : 'longer than the last 50 runs',
    });
  }
  const open = await github.paginate(github.rest.issues.listForRepo, { ...repo, state: 'open', creator: 'github-actions[bot]', per_page: 100 });
  const issue = open.find((one) => one.title === TITLE);
  if (failed.length === 0) {
    core.info('Each of the builds passes');
    if (issue) {
      await github.rest.issues.createComment({ ...repo, issue_number: issue.number, body: 'Each of these passes again on `master`.' });
      await github.rest.issues.update({ ...repo, issue_number: issue.number, state: 'closed' });
    }
    return;
  }
  const body = [
    '> **Problem:** `master` fails in the form of the game that people get: its build, or a test on it.',
    '> **Impact:** the next release could not be made, or would have this fault.',
    '',
    '| Workflow | Failed jobs | Newest run | It began with |',
    '|---|---|---|---|',
    ...failed.map((f) => `| ${f.name} | ${f.jobs.join(', ')} | [${f.sha}](${f.url}) | ${f.since} |`),
    '',
    'A pull request builds this form only when it reaches the simulation, the compiler, its options or a library '
      + '([`shipped-form.js`](https://github.com/Draiget/scfa-re/blob/master/.github/scripts/shipped-form.js)). '
      + 'So look first at what the optimizer does with the commits of the last column.',
    '',
    'This text is renewed after each run, and the issue closes itself when all of them pass.',
  ].join('\n');
  if (issue) await github.rest.issues.update({ ...repo, issue_number: issue.number, body });
  else await github.rest.issues.create({ ...repo, title: TITLE, body, labels: LABELS });
  core.notice(`${failed.map((f) => f.name).join(', ')}: ${issue ? `issue #${issue.number} is renewed` : 'an issue is opened'}`);
}

module.exports = { reaches, release, tell };

async function test() {
  const assert = require('assert');
  /**
   * @param {string} name
   */
  const read = (name) => fs.readFileSync(path.join(ROOT, name), 'utf8');

  // The workflow listens to those that this script asks about, by their names, and each has the jobs.
  const listens = read('.github/workflows/shipped-form.yml');
  for (const [workflow, which] of Object.entries(WORKFLOWS)) {
    const text = read(`.github/workflows/${workflow}`).replaceAll('\r\n', '\n');
    const name = /^name: (.+)$/m.exec(text)?.[1];
    const jobs = [...text.slice(text.search(/^jobs:$/m)).matchAll(/^ {2}([a-z0-9-]+):$/gm)].map((m) => m[1]);
    assert(jobs.some((job) => which.test(job) || which.test(`${job} (arm64)`)), `${workflow} has no job ${which}`);
    assert(name && listens.includes(`"${name}"`), `shipped-form.yml does not listen to ${workflow}`);
  }
  const known = JSON.parse(read('.github/labels.json')).labels.map((/** @type {Label} */ label) => label.name);
  for (const label of LABELS) assert(known.includes(label), `"${label}" is not in .github/labels.json`);

  const sources = readSources();
  /**
   * @param {string[]} files
   */
  const asks = (...files) => reaching(files, sources);
  for (const file of [
    'src/moho/ui/CMauiEdit.cpp', 'src/moho/render/d3d/Shadow.cpp', 'src/scfa/gal/backends/vulkan/Device.cpp', 'src/platform/sdl/Shell.cpp',
    'src/moho/app/OnlineLauncher.cpp', 'src/online/FafServerSession.cpp', 'data/scfa/lua/ui/lobby.lua', 'data/scfa/effects/water_hd.fx',
    'tests/lua/LobbyTests.cpp', 'docs/playing/KEYBOARD.md', 'README.md', '.github/workflows/docs.yml', 'android/app/build.gradle.kts',
    'cmake/launch/steps.cmake', 'src/moho/ui/CMauiEdit.h', 'tools/setup/Run.cpp', 'tests/lua/CMakeLists.txt',
  ]) assert.strictEqual(asks(file), null, file);
  for (const file of [
    'src/moho/sim/Sim.cpp', 'src/moho/sim/UserArmy.h.in', 'src/moho/render/CDecalBuffer.cpp', 'src/lua/lvm.c', 'src/legacy/math/X87Soft.cpp',
    'src/legacy/containers/Vector.h', 'src/moho/render/camera/VTransform.h', 'src/scfa/core/utils/Hash.cpp', 'src/sources.cmake', 'src/sim_sources.cmake', 'src/CMakeLists.txt',
    'src/editor/CMakeLists.txt', 'src/server/ServerMain.cpp', 'data/scfa/lua/simInit.lua', 'data/scfa/modules/lua/sim/Orders.lua',
    'cmake/settings/fast.cmake', 'cmake/pgo/headless-linux-x64.profdata', 'cmake/ScfaPosixClient.cmake', 'CMakePresets.json', 'CMakeLists.txt',
    'dependencies/SDL3', '.gitmodules', 'tools/linux/toolchain.sh', '.github/actions/android-build/action.yml',
    '.github/workflows/android-client.yml', '.github/scripts/shipped-form.js', 'a-new-folder/file.cpp',
  ]) assert.strictEqual(asks(file), file, file);
  assert.strictEqual(asks('README.md', 'src/moho/ui/A.cpp', 'src/moho/ai/B.cpp'), 'src/moho/ai/B.cpp');
  assert.throws(() => clientOnly('set(_scfa_client_only_patterns "^moho/ui/")'));

  /**
   * @param {string} eventName @param {Partial<ChangedFile>[]} files @param {number} [count]
   */
  const outputOf = async (eventName, files, count = files.length) => {
    let output = '';
    const standIn = {
      github: { rest: { pulls: { listFiles: files } }, paginate: async (/** @type {unknown} */ list) => list },
      context: { eventName, repo: { owner: 'o', repo: 'r' }, payload: { pull_request: { number: 7, changed_files: count } } },
      core: { info() {}, setOutput: (/** @type {string} */ name, /** @type {string} */ value) => { output += `${name}=${value}`; } },
    };
    await reaches(/** @type {any} */ (standIn));
    return output;
  };
  assert.strictEqual(await outputOf('push', [{ filename: 'README.md' }]), 'shipped=true');
  assert.strictEqual(await outputOf('pull_request', [{ filename: 'README.md' }]), 'shipped=false');
  assert.strictEqual(await outputOf('pull_request', [{ filename: 'README.md' }], 3001), 'shipped=true');
  assert.strictEqual(await outputOf('pull_request', []), 'shipped=true');
  assert.strictEqual(await outputOf('pull_request', [{ filename: 'docs/Sim.cpp', previous_filename: 'src/moho/sim/Sim.cpp' }]), 'shipped=true');

  // How the builds stand, newest first, and what then happens to the issue. `plain`: only another job of the run failed.
  /**
   * @param {Record<string, string[]>} runs @param {string[]} titles
   */
  const changesOf = async (runs, titles) => {
    /**
     * @type {string[]}
     */
    const changes = [];
    /**
     * @param {string} what
     */
    const note = (what) => async (/** @type {any} */ ask) => { changes.push(`${what} ${ask.issue_number ?? ''} ${ask.state ?? ''} ${ask.body ?? ''}`); };
    const standIn = {
      github: {
        rest: {
          actions: {
            listWorkflowRuns: async (/** @type {{ workflow_id: string }} */ { workflow_id: id }) => ({
              data: {
                workflow_runs: (runs[id] ?? ['success']).map((conclusion, at) => ({
                  id: Object.keys(WORKFLOWS).indexOf(id) * 100 + at, name: id, conclusion: conclusion === 'plain' ? 'failure' : conclusion, event: 'push', html_url: `run-${at}`, head_sha: `${at}`.repeat(40),
                })),
              },
            }),
            listJobsForWorkflowRun: 0,
          },
          issues: {
            listForRepo: 0,
            create: note('create'), update: note('update'), createComment: note('comment'),
          },
        },
        paginate: async (/** @type {unknown} */ _, /** @type {{ run_id?: number }} */ { run_id: run }) => {
          if (run === undefined) return titles.map((title, at) => ({ title, number: at + 1 }));
          const id = Object.keys(WORKFLOWS)[Math.floor(run / 100)];
          const how = runs[id][run % 100];
          const job = id === 'linux-client.yml' ? 'released-client' : 'build';
          if (how === 'cancelled') return [{ name: job, conclusion: 'cancelled' }];
          return [{ name: job, conclusion: how === 'plain' ? 'success' : how }, { name: 'another', conclusion: how === 'plain' ? 'failure' : 'success' }];
        },
      },
      context: { repo: { owner: 'o', repo: 'r' } },
      core: { info() {}, notice() {} },
    };
    await tell(/** @type {any} */ (standIn));
    return changes;
  };
  assert.deepStrictEqual(await changesOf({}, ['another']), []);
  const opened = await changesOf({ 'linux-client.yml': ['cancelled', 'failure', 'failure', 'success'] }, ['another']);
  assert.strictEqual(opened.length, 1);
  assert(opened[0].startsWith('create ') && opened[0].includes('| linux-client.yml | released-client | [111111111](run-1) | [333333333...222222222]('), opened[0]);
  const renewed = await changesOf({ 'android-client.yml': ['timed_out'] }, ['another', TITLE]);
  assert(renewed.length === 1 && renewed[0].startsWith('update 2 ') && renewed[0].includes('longer than the last 50 runs'), renewed[0]);
  // A failed test of the plain form is no news about the shipped one, and closes the issue as a green run does.
  assert.deepStrictEqual(await changesOf({ 'linux-client.yml': ['plain', 'success'] }, []), []);
  assert.strictEqual((await changesOf({ 'linux-client.yml': ['cancelled', 'plain', 'failure'] }, [TITLE])).length, 2);
  assert((await changesOf({ 'android-client.yml': ['startup_failure', 'success'] }, []))[0]?.includes('GitHub cannot start the workflow'));
  const closed = await changesOf({ 'linux-client.yml': ['success', 'failure'] }, [TITLE]);
  assert.deepStrictEqual(closed.map((change) => change.split(' ').slice(0, 3).join(' ')), ['comment 1 ', 'update 1 closed']);

  // Whether a release may go out: `runs` newest first, one a day, the newest `age` days old.
  /**
   * @param {string[]} runs @param {Partial<{ eventName: string, actor: string, age: number }>} [start]
   */
  const releaseOf = async (runs, { eventName = 'workflow_run', actor = 'somebody', age = 0 } = {}) => {
    const now = Date.parse('2027-01-31T00:00:00Z');
    /**
     * @type {Record<string, string>}
     */
    const said = { warned: '' };
    await release(/** @type {any} */ ({
      github: {
        rest: {
          actions: {
            listWorkflowRuns: async (/** @type {{ workflow_id: string }} */ { workflow_id: id }) => {
              assert.strictEqual(id, 'shipped-tests.yml');
              return {
                data: {
                  workflow_runs: runs.map((conclusion, at) => ({
                    id: at, conclusion, event: 'schedule', html_url: `run-${at}`, head_sha: `${at}`.repeat(40), created_at: new Date(now - (age + at) * 86_400_000).toISOString(),
                  })),
                },
              };
            },
          },
        },
        paginate: async (/** @type {unknown} */ _, /** @type {{ run_id: number }} */ { run_id: run }) => [
          { name: 'linux', conclusion: 'success' }, { name: 'windows (windows-x86)', conclusion: runs[run] },
        ],
      },
      context: { eventName, actor, repo: { owner: 'o', repo: 'r' } },
      core: { setOutput: (/** @type {string} */ name, /** @type {string} */ value) => { said[name] = value; }, warning: (/** @type {string} */ text) => { said.warned = text; } },
    }), now);
    return said;
  };
  assert.deepStrictEqual(await releaseOf(['success', 'failure']), { warned: '', hold: 'false', line: 'Shipped tests: passed on 000000000, run-0', tested: '0'.repeat(40) });
  assert.strictEqual((await releaseOf(['cancelled', 'success'])).line, 'Shipped tests: passed on 111111111, run-1');
  const red = await releaseOf(['failure', 'success']);
  assert(red.hold === 'true' && red.warned === red.line && red.line.includes('failed (windows (windows-x86)) on 000000000, run-0'), red.line);
  assert.strictEqual((await releaseOf(['cancelled', 'timed_out', 'success'])).hold, 'true');
  const none = await releaseOf([]);
  assert(none.hold === 'true' && none.tested === '', none.line);
  assert.strictEqual((await releaseOf(['cancelled'])).hold, 'true');
  assert.strictEqual((await releaseOf(['success'], { age: OLDEST_DAYS })).hold, 'false');
  assert.strictEqual((await releaseOf(['success'], { age: OLDEST_DAYS + 1 })).hold, 'true');
  // By hand it goes on, and says so. replay-parity.yml starts one with the workflow's own token: that is not by hand.
  const byHand = await releaseOf(['failure'], { eventName: 'workflow_dispatch' });
  assert(byHand.hold === 'false' && byHand.warned.endsWith('Started by hand, so it goes on.'), byHand.warned);
  assert.strictEqual((await releaseOf(['failure'], { eventName: 'workflow_dispatch', actor: 'github-actions[bot]' })).hold, 'true');
  console.log('shipped-form.js: the three parts do as they say');
}

if (require.main === module) test().catch((error) => { console.error(error); process.exitCode = 1; });
