// Fails a pull request that changes what guards the project, until a maintainer has accepted that.
// Run by .github/workflows/pr-guards.yml through actions/github-script, and by `node .github/scripts/pr-guards.js`,
// which plants each kind of change and fails when one is not found.
//
// A test, a rule or a build setting stops nobody who changes it in the same pull request, by mistake or on purpose. So
// this runs the base branch's copy, and reads the pull request as text: none of its code runs here.
//
// GUARDED(checks): two things need a maintainer's word when somebody without write access brings them.
//   1. A change to an existing file of GUARDS: the checks themselves, the settings that decide speed and equal results,
//      the references that results are compared with, the workflows. A new one too, but below tests/, where only those of
//      SHOWN_WHEN_NEW count.
//   2. An added line of SILENCERS anywhere: it switches a check off for one place.
//   Why: https://github.com/Draiget/scfa-re/blob/master/docs/rules/a-change-to-a-check-needs-a-maintainer.md
//   To accept: read those changes, then set the label `guards: accepted`. Only people who may triage can set it. A new
//   push takes it off, as what was read is no longer what would be merged.

const ACCEPTED = 'guards: accepted';
const TRUSTED = new Set(['OWNER', 'MEMBER', 'COLLABORATOR']);

// Whole folders, so that a file which comes later is guarded without an edit here.
/**
 * @type {[RegExp, string][]}
 */
const GUARDS = [
  [/^\.github\//, 'a workflow or a script of one'],
  [/^(cmake|launch)\/|^CMake(Presets\.json|Lists\.txt)$|^scfa(\.cmd)?$/, 'how the engine is built, checked and released'],
  [/^tests\/(launch\/|.*(Rules?|Gate|Guard|ToolchainCheck)[A-Za-z]*\.(cpp|h|py)$)/, 'a rule that reads the project'],
  [/^tests\/((math_dump|replay_sets|x87_reference)\/|(?!.*(CMakeLists|README)\.txt$).*\.(txt|tsv|csv|json|sets|dat|bin)$)/, 'results that others are compared with'],
  [/^docs\/rules\//, 'a rule of the project'],
  [/^(tools|tests)\/plan\//, 'what says which checks a change needs'],
  [/^(tools|tests)\/architecture-guard\//, 'what holds the modules to their architecture'],
  [/(^|\/)architecture\.module$/, 'the architecture that a module declares'],
  [/^tools\/(parity-data|replay-parity|replays|sync-routing|linux)\//, 'what plays the recorded games, and with which compiler'],
  [/(^|\/)(\.clang-tidy|[._]clang-format|\.shellcheckrc|\.editorconfig|\.gitattributes|\.?ruff\.toml|pyproject\.toml)$/, 'the settings of a linter'],
];

// Of these a new file below tests/ is shown too: it permits something, or stands in for a test that finds a fault.
const SHOWN_WHEN_NEW = /^tests\/architecture-guard\/|(^|\/)architecture\.module$/;

const NEVER_SILENT = 'docs/rules/every-program-fails-early-loudly-and-never-stalls.md';
/**
 * @type {[RegExp, string, RegExp?][]}
 */
const SILENCERS = [
  [/continue-on-error:\s*true/, `goes on after a failure, against ${NEVER_SILENT}`],
  [/\|\|\s*(true|:)(\s|$)/, `hides a failure, against ${NEVER_SILENT}`],
  [/(shellcheck disable=|NOLINT|noqa|zizmor: *ignore|clang-format off|diagnostic ignored|SuppressMessage|@ts-(nocheck|ignore|expect-error))/, 'switches a linter off'],
  [/(^|[\s"'=;(])-Wno-[a-z]|(^|\s)\/wd\d+/, 'switches a warning off'],
  [/(^|[\s"'=;(])\/W0\b/, 'switches all warnings off'],
  [/(^|[\s"'=;(])-w($|[\s"');])/, 'switches all warnings off', /(^|\/)CMakeLists\.txt$|\.(cmake|json|gradle|kts)$/], // elsewhere it is an option of grep and test
  [/^\s*(- )?if:\s*(\$\{\{\s*)?false\b/, 'never runs'],
  [/\b(DISABLED_[A-Z]|GTEST_SKIP\(|WILL_FAIL|@unittest\.skip|it\.skip\()/, 'skips a test'],
  [/SCFA_WARNINGS_AS_ERRORS(:\w+)?["':= ]+(OFF|0|false)/i, 'switches a guard of the build off'],
  [/-ffast-math|-Ofast|-ffp-contract=(on|fast)|\/fp:fast|-m(arch|cpu|tune)=|-mfma|-mavx|\/arch:AVX/, 'may give other results'],
  // Of the pragmas about floating point only those pass that switch the fused operation off.
  [/(#\s*pragma\s+|_Pragma\(\s*"\s*|__pragma\(\s*)(?!(clang\s+fp\s+contract\(off\)|fp_contract\s*\(off\)|STDC\s+FP_CONTRACT\s+OFF)\s*("?\s*\)|\/\/|$))(STDC|clang\s+fp|fp_contract|float_control|fenv_access)\b/i, 'may give other results'],
];

// How a test is declared. GoogleTest's macro also counts by its two names alone, `Suite,` and `Name` before `) {`: git may
// show a removed test from its second line on, with the first line of the next one at its end.
const TESTS = [
  /\bTEST(?:_F|_P)?\(\s*(\w+),\s*(\w+)\s*\)/g,
  /^ *(\w+),\n *(\w+)\n *\)\n *\{/gm,
  /^ *(?:async )?def (test_\w+)\(/gm,
  /^func ((?:Test|Fuzz)\w+)\(/gm,
  /\badd_test\(\s*NAME\s+([\w-]+)/g,
  /^ *(?:it|test)\(\s*(['"`].+?['"`]),/gm,
];

// These files name the tests. One more test there takes nothing away, so only a line that goes, or that narrows, counts.
const REGISTERS = /^tests\/(.*\/)?CMakeLists\.txt$/;
const NARROWS = [
  /\b(DISABLED|WILL_FAIL|SKIP_(RETURN_CODE|REGULAR_EXPRESSION)|(PASS|FAIL)_REGULAR_EXPRESSION|CONFIGURATIONS|EXCLUDE_FROM_DEFAULT_BUILD|BUILD_TESTING|CTEST_\w+)\b/,
  /\b(return|remove_test|list\(\s*(REMOVE|FILTER|POP)\w*)\b/i,
  /\bgtest_filter\b|\bGTEST_(FILTER|TOTAL_SHARDS|SHARD_INDEX)\b/i,
  /^\s*(function|macro)\(\s*(add_|set_|gtest_|scfa_)/i,
];

// The other lists of what is built. A source that comes or goes is ordinary; how it is built is not.
const LISTS = /(^|\/)CMakeLists\.txt$/;
const SOURCE = /^\s*"?[\w./${}+-]+\.(c|cc|cpp|cxx|m|mm|h|hpp|inl|inc|rc|manifest|asm|S)"?\s*\)?\s*$/;

/**
 * @typedef {ChangedFile & { patch: string }} ShownFile one whose changes GitHub shows
 */

/**
 * The lines of <file>, a list of what is built, that change more than its sources.
 * @param {ShownFile} file
 */
function rebuilt(file) {
  return file.patch.split('\n').filter((line) => /^[+-]/.test(line) && !/^\s*(#|\)?\s*$)/.test(line.slice(1)) && !SOURCE.test(line.slice(1)))
    .map((line) => `${file.filename}: how something is built: ${line.slice(0, 120)}`);
}

/**
 * Whether each block of CMake that <lines> open ends in them, and none that was there before.
 * @param {string[]} lines
 */
function balanced(lines) {
  let open = 0;
  for (const line of lines) {
    if (/^\s*(if|foreach|while|function|macro|block)\s*\(/i.test(line)) open += 1;
    if (/^\s*else(if)?\s*\(/i.test(line) && open === 0) return false;
    if (/^\s*end(if|foreach|while|function|macro|block)\s*\(/i.test(line)) open -= 1;
    if (open < 0) return false;
  }
  return open === 0;
}

/**
 * What <file>, one that names tests, loses by its change.
 * @param {ShownFile} file
 */
function narrowed(file) {
  /**
   * @type {string[]}
   */
  const found = [];
  /**
   * @param {string} why
   * @param {string | undefined} line
   */
  const say = (why, line) => found.push(`${file.filename}: ${why}: ${(line ?? '').trim().slice(0, 120)}`);
  const lines = file.patch.split('\n');
  // The bracket that ends a list moves down when a name is added below.
  /**
   * @param {string} line
   */
  const bare = (line) => line.slice(1).replace(/\)\s*$/, '').trim();
  const added = new Set(lines.filter((line) => line.startsWith('+')).map(bare));
  for (const line of lines) {
    if (line.startsWith('-') && bare(line) !== '' && !/^\s*#/.test(line.slice(1)) && !added.has(bare(line))) say('a line that names tests goes', line.slice(1));
    if (line.startsWith('+') && !/^\s*#/.test(line.slice(1)) && NARROWS.some((pattern) => pattern.test(line.slice(1)))) say('fewer tests may run or fail', line.slice(1));
  }
  for (let start = 0; start < lines.length; start += 1) {
    if (!lines[start].startsWith('+')) continue;
    let end = start;
    while (lines[end]?.startsWith('+')) end += 1;
    const group = lines.slice(start, end).map((line) => line.slice(1));
    // git may show the same change some lines lower, with the end of the block above it as the end of the new one.
    let whole = balanced(group);
    for (let up = 1; !whole && up < group.length && lines[start - up] === ` ${group[group.length - up]}`; up += 1) {
      whole = balanced([...group.slice(-up), ...group.slice(0, -up)]);
    }
    if (!whole) say('a condition around tests that were there', group.find((line) => /^\s*(if|else|end|foreach|while|function|macro|block)/i.test(line)));
    start = end;
  }
  return found;
}

/**
 * The tests that <text> declares.
 * @param {string} text
 */
function testsIn(text) {
  return TESTS.flatMap((pattern) => [...text.matchAll(pattern)].map((found) => found.slice(1).join('.')));
}

/**
 * The lines of <patch> that begin with one of <marks>, without the mark.
 * @param {string} patch
 * @param {string} marks
 */
function linesOf(patch, marks) {
  return patch.split('\n').filter((line) => marks.includes(line[0])).map((line) => line.slice(1)).join('\n');
}

/**
 * Whether GitHub shows the changes of <file>.
 * @param {ChangedFile} file
 * @returns {file is ShownFile}
 */
const isShown = (file) => file.patch !== undefined;

/**
 * One text for each test that <files> take out. One that moved to another file is still there.
 * @param {ChangedFile[]} files
 */
function lostTests(files) {
  const read = files.filter(isShown);
  const left = new Set(read.flatMap((file) => testsIn(linesOf(file.patch, ' +'))));
  return read.flatMap((file) => [...new Set(testsIn(linesOf(file.patch, '-')))].filter((test) => !left.has(test))
    .map((test) => `${file.filename}: takes out the test ${test}`));
}

// A file of tests, and where an assertion begins in it. `assert x` of Python has no bracket.
const TEST_FILE = /^tests\/|(^|\/)(test_[^/]*\.py|[^/]*(_test\.go|\.(test|spec)\.[jt]sx?|Tests?\.(cpp|h)))$/;
const ASSERTION = /\b(?:(?:EXPECT|ASSERT)_\w+|Expect[A-Z]\w*|(?:static_)?assert\w*|expect|t\.(?:Error|Fatal)f?)\s*\(|^\s*assert\s+[^(\s].*/gm;

/**
 * The end of the bracket that opens at <at> in <text>, or the text's end when a hunk cuts it.
 * @param {string} text
 * @param {number} at
 */
function closed(text, at) {
  let open = 0;
  for (let i = at; i < text.length; i += 1) {
    if (text[i] === '(') open += 1;
    if (text[i] === ')' && (open -= 1) === 0) return i + 1;
  }
  return text.length;
}

/**
 * The assertions of <code>, each in one line without spaces, so that a new line break changes none.
 * @param {string} code
 */
function assertionsIn(code) {
  const text = code.replace(/(^|\s)(\/\/|#).*$/gm, '$1'); // one in a comment asserts nothing
  const found = [];
  let past = 0;
  for (const begin of text.matchAll(ASSERTION)) {
    if (begin.index < past) continue; // inside the one before
    past = begin.index + begin[0].length;
    if (begin[0].endsWith('(')) {
      past = closed(text, past - 1);
      for (let next; (next = /^\s*\.[\w.]+\(/.exec(text.slice(past)));) past = closed(text, past + next[0].length - 1); // expect(a).toBe(b)
    }
    found.push(text.slice(begin.index, past).replace(/\s+/g, ''));
  }
  return found;
}

/**
 * One text for each assertion that <files> take out or change. One that moved is still there.
 * @param {ChangedFile[]} files
 */
function lostAssertions(files) {
  const tests = files.filter(isShown).filter((file) => [file.previous_filename, file.filename].some((name) => name && TEST_FILE.test(name)));
  /**
   * @param {ShownFile} file
   * @param {string} marks
   */
  const hunks = (file, marks) => file.patch.split(/^@@.*$/m).flatMap((hunk) => assertionsIn(linesOf(hunk, marks)));
  const left = new Map();
  for (const assertion of tests.flatMap((file) => hunks(file, ' +'))) left.set(assertion, (left.get(assertion) ?? 0) + 1);
  const found = [];
  for (const file of tests) {
    for (const assertion of hunks(file, ' -')) {
      const more = left.get(assertion) ?? 0;
      if (more > 0) left.set(assertion, more - 1);
      else found.push(`${file.filename}: an assertion goes or changes: ${assertion.slice(0, 120)}`);
    }
  }
  return found;
}

/**
 * What needs a maintainer's word in <files>, as GitHub lists them: `filename`, `previous_filename`, `status` and
 * `patch`, which GitHub leaves out when it is long. Returns one text for each.
 * @param {ChangedFile[]} files
 */
function weakened(files) {
  const found = [...lostTests(files), ...lostAssertions(files)];
  for (const file of files) {
    const names = [file.previous_filename, file.filename].filter((name) => name !== undefined);
    const guard = GUARDS.find(([path]) => names.some((name) => path.test(name)));
    // A new test takes nothing away. A new file elsewhere can: CMake, the linters and GitHub find theirs by themselves.
    const isNewTest = file.status === 'added' && file.filename.startsWith('tests/') && !SHOWN_WHEN_NEW.test(file.filename);
    if (guard && !isNewTest) {
      found.push(`${names.join(' -> ')} (${file.status}): ${guard[1]}`);
    }
    if (!isShown(file)) {
      if (!guard && file.changes > 0) {
        found.push(`${file.filename}: GitHub shows no changes of it, as there are too many`);
      }
      continue;
    }
    if (names.some((name) => REGISTERS.test(name)) && file.status !== 'added') {
      if (file.status === 'modified') found.push(...narrowed(file));
      else found.push(`${names.join(' -> ')} (${file.status}): it names tests`);
    }
    if (!guard && LISTS.test(file.filename) && !REGISTERS.test(file.filename)) found.push(...rebuilt(file));
    // The guards name what they forbid, so a new one would report itself.
    if (guard && file.status === 'added' && /pr-guards\.js$|ScfaCheck/.test(file.filename)) continue;
    let line = 0;
    for (const text of file.patch.split('\n')) {
      const hunk = /^@@ -\d+(?:,\d+)? \+(\d+)/.exec(text);
      if (hunk) {
        line = Number(hunk[1]);
        continue;
      }
      if (text.startsWith('-') || text.startsWith('\\')) continue;
      if (text.startsWith('+') && !/(?<!CMakeLists)\.(md|txt)$/.test(file.filename)) {
        for (const [pattern, why, where] of SILENCERS) {
          if (pattern.test(text.slice(1)) && (!where || where.test(file.filename))) found.push(`${file.filename}:${line}: ${why}: ${text.slice(1).trim().slice(0, 120)}`);
        }
      }
      line += 1;
    }
  }
  return found;
}

/**
 * The state of one pull request: what was found, and whether it stops the merge.
 * @param {{ association: string, labels: string[], action: string, files: ChangedFile[] }} pull
 */
function decide({ association, labels, action, files }) {
  const found = weakened(files);
  const accepted = labels.includes(ACCEPTED) && action !== 'synchronize';
  return { found, stops: found.length > 0 && !TRUSTED.has(association) && !accepted, dropLabel: action === 'synchronize' && labels.includes(ACCEPTED) };
}

/**
 * @param {Run<PullRequestContext>} run
 */
async function run({ github, context, core }) {
  const pull = context.payload.pull_request;
  const where = { owner: context.repo.owner, repo: context.repo.repo };
  const files = await github.paginate(github.rest.pulls.listFiles, { ...where, pull_number: pull.number, per_page: 100 });
  if (files.length < pull.changed_files) {
    core.setFailed(`GitHub lists ${files.length} of ${pull.changed_files} changed files, so the others were not read. Split the pull request.`);
    return;
  }
  const { found, stops, dropLabel } = decide({
    association: pull.author_association, labels: pull.labels.map((label) => label.name), action: context.payload.action, files,
  });
  if (dropLabel) {
    await github.rest.issues.removeLabel({ ...where, issue_number: pull.number, name: ACCEPTED }).catch((error) => {
      if (error.status !== 404) throw error;
    });
  }
  if (!found.length) return;
  await core.summary.addHeading('What guards the project changes here', 3).addList(found.map((text) => text.replace(/[<>&]/g, (c) => `&#${c.charCodeAt(0)};`))).write();
  const text = `${found.length} changes to what guards the project:\n${found.join('\n')}`;
  if (stops) {
    core.setFailed(`${text}\n\nThat can be right. A maintainer reads them and sets the label "${ACCEPTED}": docs/rules/a-change-to-a-check-needs-a-maintainer.md`);
  } else {
    core.notice(text);
  }
}
module.exports = Object.assign(run, { decide });

// ---- Proof ----
if (require.main === module) {
  /**
   * @param {string} filename
   * @param {string} status
   * @param {string[]} added
   */
  const from = (filename, status, ...added) => ({ filename, status, changes: added.length, patch: ['@@ -1,0 +1 @@', ...added.map((a) => `+${a}`)].join('\n') });
  /**
   * @param {ChangedFile[]} files
   * @param {{ association?: string, labels?: string[], action?: string }} more
   */
  const stranger = (files, more = {}) => decide({ association: 'CONTRIBUTOR', labels: [], action: 'opened', files, ...more }).stops;
  /**
   * @type {string[]}
   */
  const wrong = [];
  /**
   * @param {string} what
   * @param {boolean} is
   * @param {boolean} should
   */
  const expect = (what, is, should) => { if (is !== should) wrong.push(`${what}: ${is ? 'stops' : 'passes'}`); };
  for (const path of ['.github/workflows/linux-client.yml', '.github/CODEOWNERS', 'CMakePresets.json', 'cmake/ScfaCheckSettings.cmake',
    'cmake/ScfaCodegen.cmake', 'cmake/ScfaSettings.cmake', 'cmake/ScfaApplySettings.cmake', 'cmake/ScfaTools.cmake', '.github/actions/tools/action.yml', 'cmake/settings/exact.cmake', 'cmake/settings/a-new-one.cmake', 'cmake/toolchains/linux-clang-x64.cmake', 'cmake/pgo/headless-linux-x64.profdata',
    'cmake/launch/check-files.cmake', 'cmake/launch/checks/linux-client.cmake', 'cmake/launch/linters/shellcheck.cmake',
    'docs/rules/a-warning-stops-the-build.md',
    'tests/launch/ScriptRules.cpp', 'cmake/gates/MathCalls.cpp', 'cmake/gates/Gates.cpp', 'cmake/ScfaGates.cmake', 'tests/x87_reference/hard-cases.txt', '.clang-tidy', '.shellcheckrc']) {
    expect(`${path} modified`, stranger([from(path, 'modified', 'x')]), true);
    expect(`${path} removed`, stranger([{ filename: path, status: 'removed', changes: 1, patch: '-x' }]), true);
    expect(`${path} renamed away`, stranger([{ filename: 'x.txt', previous_filename: path, status: 'renamed', changes: 0 }]), true);
  }
  // Files of these kinds are not named anywhere above: one that comes later is guarded too.
  for (const path of ['cmake/ScfaNew.cmake', 'cmake/ScfaCompile.sh', 'cmake/launch/commands/new.cmake', 'cmake/launch/systems/linux.cmake', 'launch/linux/new.sh',
    'cmake/settings/new.cmake', 'CMakeLists.txt', 'tests/launch/new.sh', 'tests/linux/ToolchainCheck.cpp', 'tests/sim_math/known_macos-arm64.txt',
    'tests/sim_math/golden.txt', 'tests/math_types/golden.txt', 'tests/math_dump/retail_values.txt', 'tests/linux/libm_allowlist.txt', 'tests/replay/zoo/golden_26930624.txt',
    'tests/replay_sets/26881085.tsv', 'tools/parity-data/desynced/3841.txt', 'tools/replays/Shard.cpp', 'tools/sync-routing/policy/3841.tsv', 'tools/linux/toolchain.sh', 'cmake/ScfaCompilerCache.cmake',
    'tools/plan/policy.json', 'tools/plan/Plan.cpp', 'tests/plan/PlanTests.cpp',
    'tools/architecture-guard/core/checks/structure/place/FileLiesInAPart.cpp', 'tools/architecture-guard/architecture.module',
    'tools/architecture-guard/CMakeLists.txt', 'tests/architecture-guard/itself/OwnTreeTests.cpp', 'tools/another/architecture.module', 'architecture.module']) {
    expect(`${path} modified`, stranger([from(path, 'modified', 'x')]), true);
  }
  for (const path of ['scfa', 'scfa.cmd', 'tests/launch/EntryRules.cpp', '.github/workflows/command.yml', 'docs/rules/one-command-does-each-task.md']) {
    expect(`${path} modified`, stranger([from(path, 'modified', 'x')]), true);
  }
  for (const path of ['tests/architecture-guard/growth/New.h', 'tests/architecture-guard/CMakeLists.txt', 'tools/architecture-guard/core/New.cpp',
    'architecture.module', 'src/new/architecture.module', 'tests/new/architecture.module']) {
    expect(`${path} added`, stranger([from(path, 'added', 'x')]), true);
    expect(`${path} removed`, stranger([{ filename: path, status: 'removed', changes: 1, patch: '-x' }]), true);
    expect(`${path} renamed away`, stranger([{ filename: 'x.md', previous_filename: path, status: 'renamed', changes: 0 }]), true);
    expect(`${path} renamed to`, stranger([{ filename: path, previous_filename: 'x.md', status: 'renamed', changes: 0 }]), true);
  }
  for (const path of ['tests/launch/New.cpp', 'tests/architecture-guards.md', 'tests/new/architecture.module.md']) {
    expect(`${path} added`, stranger([from(path, 'added', 'x')]), false);
  }
  for (const path of ['cmake/settings/new.cmake', '.github/workflows/new.yml']) expect(`${path} added`, stranger([from(path, 'added', 'x')]), true);
  /**
   * @type {[string, string, boolean][]}
   */
  const lines = [['tools/a/CMakeLists.txt', 'target_compile_options(a PRIVATE -w)', true], ['tools/a.sh', 'if [ -w "$folder" ]; then', false],
    ['tools/a.sh', 'grep -w main', false], ['tools/a/CMakeLists.txt', 'add_compile_options(/W0)', true], ['tools/a.yml', '    if: ${{ false }}', true], ['tools/a.yml', '    if: false', true]];
  for (const [path, line, should] of lines) {
    expect(`added to ${path}: ${line}`, stranger([from(path, 'modified', line)]), should);
  }
  for (const line of ['    continue-on-error: true', 'ctest || true', '# shellcheck disable=SC2312', 'int x; // NOLINT', 'x = 1  # noqa: E501',
    '#pragma clang diagnostic ignored "-Wunused"', 'add_compile_options(-Wno-unused)', '/wd4996', 'TEST(A, DISABLED_B)', '  GTEST_SKIP();',
    'cmake -DSCFA_WARNINGS_AS_ERRORS=OFF', '-DSCFA_WARNINGS_AS_ERRORS:BOOL=OFF', '"SCFA_WARNINGS_AS_ERRORS": "OFF"',
    'add_compile_options(-ffast-math)', '-march=native',
    '/fp:fast', '-ffp-contract=fast',
    '#pragma STDC FP_CONTRACT ON', '  # pragma clang fp contract(fast)', '#pragma clang fp contract(off) reassociate(on)', '#pragma fp_contract (on)',
    '#pragma float_control(precise, off)', '_Pragma("STDC FP_CONTRACT ON")', '__pragma(fenv_access(on))']) {
    expect(`added: ${line}`, stranger([from('src/a.cpp', 'modified', line)]), true);
  }
  for (const line of ['#pragma clang fp contract(off)', '#pragma fp_contract(off)', '#pragma STDC FP_CONTRACT OFF // as everywhere', '#pragma once']) {
    expect(`added: ${line}`, stranger([from('src/a.cpp', 'modified', line)]), false);
  }
  for (const path of ['tools/ruff.toml', 'src/moho/.clang-tidy', 'launch/.shellcheckrc', 'tools/pyproject.toml']) {
    expect(`${path} added`, stranger([from(path, 'added', 'x')]), true);
  }
  /**
   * @param {string} path
   * @param {string[]} lines
   */
  const change = (path, ...lines) => stranger([{ filename: path, status: 'modified', changes: lines.length, patch: ['@@ -1,9 +1,9 @@', ...lines].join('\n') }]);
  expect('no check of the settings', change('CMakeLists.txt', '-scfa_check_settings()'), true);
  expect('no options for equal results', change('src/netlink/CMakeLists.txt', '-target_link_libraries(scfa_netlink PRIVATE scfa_codegen)', '+target_link_libraries(scfa_netlink PRIVATE)'), true);
  expect('a rule out of its program', change('tests/launch/CMakeLists.txt', '-  "${CMAKE_CURRENT_LIST_DIR}/OptimizeRules.cpp"'), true);
  expect('a cache that ignores the compiler', change('cmake/ScfaCompilerCache.cmake', '-  compiler_check=content', '+  compiler_check=none'), true);
  expect('a source more and one less', change('src/CMakeLists.txt', '+  "moho/sim/New.cpp"', '-  "${SRC}/moho/sim/Old.cpp")', '+)', '+  # a note', '+'), false);
  // The files that name the tests: what is added passes, what goes or narrows stops.
  for (const path of ['tests/CMakeLists.txt', 'tests/core/CMakeLists.txt']) {
    for (const [what, ...lines] of [
      ['one more test', ' add_test(NAME a COMMAND a)', '+add_executable(b EXCLUDE_FROM_ALL "b.cpp")', '+target_link_libraries(b PRIVATE gtest_main)', '+add_test(NAME b COMMAND b)'],
      ['one more file at the end of a list', ' add_executable(a', '-  "a.cpp")', '+  "a.cpp"', '+  "b.cpp")'],
      ['one for a system', ' add_test(NAME a COMMAND a)', '+if(SCFA_PLATFORM_MACOS)', '+  add_test(NAME b COMMAND b)', '+else()', '+  message(STATUS "no b")', '+endif()'],
      ['one for a system, as git may show it', ' if(WIN32)', '   add_test(NAME a COMMAND a)', ' endif()', '+', '+if(APPLE)', '+  add_test(NAME b COMMAND b)', '+endif()'],
      ['the same, some lines lower', ' if(WIN32)', '   add_test(NAME a COMMAND a)', ' endif()', ' if(APPLE)', '+  add_test(NAME b COMMAND b)', '+endif()', '+if(APPLE)', '   add_test(NAME c COMMAND c)', ' endif()'],
      ['a comment', '-# Tests of water', '+# Tests of water, which must not be DISABLED'],
    ]) expect(`${path}: ${what}`, change(path, ...lines), false);
    for (const [what, ...lines] of [
      ['a test goes', '-add_test(NAME a COMMAND a)'],
      ['a file goes from a list', ' add_executable(a', '-  "a.cpp"', '   "b.cpp")'],
      ['a line changes', '-add_test(NAME a COMMAND a)', '+add_test(NAME a COMMAND true)'],
      ['switched off', '+set_tests_properties(a PROPERTIES DISABLED ON)'],
      ['meant to fail', '+set_tests_properties(a PROPERTIES WILL_FAIL ON)'],
      ['skipped', '+set_tests_properties(a PROPERTIES SKIP_RETURN_CODE 1)'],
      ['passes by its words', '+set_tests_properties(a PROPERTIES PASS_REGULAR_EXPRESSION ".")'],
      ['out of the default run', '+add_test(NAME b COMMAND b CONFIGURATIONS Nightly)'],
      ['some of its cases', '+set_tests_properties(a PROPERTIES ENVIRONMENT "GTEST_FILTER=-Water.*")'],
      ['the rest is not read', '+return()', ' add_test(NAME a COMMAND a)'],
      ['a condition around it', '+if(WIN32)', '   add_test(NAME a COMMAND a)', '+endif()'],
      ['the other half of a condition', ' if(WIN32)', '+else()', '   add_test(NAME a COMMAND a)', ' endif()'],
      ['a condition ends early', ' if(WIN32)', '+endif()', '+if(NEVER)', '   add_test(NAME a COMMAND a)', ' endif()'],
      ['add_test gets another meaning', '+function(add_test)', '+endfunction()'],
      ['taken out of a list', '+list(REMOVE_ITEM tests a)'],
    ]) expect(`${path}: ${what}`, change(path, ...lines), true);
    expect(`${path} removed`, stranger([{ filename: path, status: 'removed', changes: 1, patch: '@@ -1 +0,0 @@\n-x' }]), true);
    expect(`${path} added`, stranger([from(path, 'added', 'add_test(NAME a COMMAND a)')]), false);
  }
  // Each kind of test, taken out, and moved to another file.
  /**
   * @param {string} filename
   * @param {string[]} lines
   */
  const takes = (filename, ...lines) => ({ filename, status: 'modified', changes: lines.length, patch: ['@@ -1,9 +1 @@', ...lines].join('\n') });
  for (const lines of [['TEST(', '  Water,', '  IsWet', ')', '{', '}'], ['  Water,', '  IsWet', ')', '{', '}', 'TEST('], ['TEST_F(Water, IsWet)', '{}'],
    ['    def test_water(self):'], ['func TestWater(t *testing.T) {'], ['add_test(NAME water COMMAND scfa_water_tests)'], ["  it('is wet', () => {"]]) {
    const gone = takes('tests/a', ...lines.map((line) => `-${line}`));
    expect(`taken out: ${lines.join(' ')}`, stranger([gone]), true);
    expect(`moved: ${lines.join(' ')}`, stranger([gone, takes('tests/b', ...lines.map((line) => `+${line}`))]), false);
  }
  for (const [what, path, ...lines] of [
    ['compares with itself', 'tests/sim/A.cpp', '-  EXPECT_EQ(got, expected);', '+  EXPECT_EQ(got, got);'],
    ['the second line of one', 'tests/sim/A.cpp', '   EXPECT_EQ(', '     got,', '-    expected', '+    got', '   );'],
    ['goes', 'tests/sim/A.cpp', '   const int a = Ask();', '-  ASSERT_NE(a, 0) << "none";'],
    ['one of two equal ones', 'tests/sim/A.cpp', '   EXPECT_TRUE(a);', '-  EXPECT_TRUE(a);'],
    ['of the compiler', 'tests/sim/A.cpp', '-static_assert(sizeof(A) == 8);', '+static_assert(sizeof(A) >= 8);'],
    ['of a rule', 'tests/sim/A.cpp', '-  ExpectFound(Rule, a, "b");'],
    ['of C', 'tests/sim/a.c', '-  assert(a == b);', '+  // assert(a == b);'],
    ['Python', 'tools/a/test_a.py', '-        self.assertEqual(a, b)', '+        self.assertEqual(a, a)'],
    ['Python, bare', 'tools/a/test_a.py', '-    assert a == b', '+    assert a == a'],
    ['Go', 'tools/a/a_test.go', '-    t.Fatalf("got %v", got)', '+    t.Logf("got %v", got)'],
    ['TypeScript', 'tools/a/a.test.ts', '-    expect(a).toBe(b);', '+    expect(a).toBe(a);'],
  ]) expect(`an assertion changes: ${what}`, change(path, ...lines), true);
  for (const [what, path, ...lines] of [
    ['one more', 'tests/sim/A.cpp', '   EXPECT_TRUE(a);', '+  EXPECT_EQ(got, expected);'],
    ['broken into lines', 'tests/sim/A.cpp', '-  EXPECT_EQ(got, expected);', '+  EXPECT_EQ(', '+    got,', '+    expected', '+  );'],
    ['a line beside one', 'tests/sim/A.cpp', '-  const int a = 1;', '+  const int a = 2;', '   EXPECT_TRUE(a);'],
    ['in the engine', 'src/a.cpp', '-  assert(a);'],
  ]) expect(`no assertion changes: ${what}`, change(path, ...lines), false);
  expect('an assertion that moves', stranger([takes('tests/a.cpp', '-  EXPECT_TRUE(a);'), takes('tests/b.cpp', '+  EXPECT_TRUE(a);')]), false);
  expect('a call that is taken out', stranger([takes('src/a.cpp', '-  Draw(', '-    water,', '-    depth', '-  );')]), false);
  expect('a long file without its changes', stranger([{ filename: 'src/a.cpp', status: 'modified', changes: 9000 }]), true);
  expect('ordinary code', stranger([from('src/moho/sim/Sim.cpp', 'modified', 'const int x = a || b;', 'x -= Wnode;')]), false);
  expect('a new test', stranger([from('tests/launch/NewRules.cpp', 'added', 'TEST(A, B) {}')]), false);
  expect('a test of a class', stranger([from('tests/core/CpuBudgetTests.cpp', 'modified', 'TEST(A, B) {}')]), false);
  expect('a guide that names a flag', stranger([from('docs/A.md', 'modified', 'never -ffast-math')]), false);
  const bad = [from('CMakePresets.json', 'modified', 'x')];
  expect('accepted by a maintainer', stranger(bad, { labels: [ACCEPTED], action: 'labeled' }), false);
  expect('pushed again after that', stranger(bad, { labels: [ACCEPTED], action: 'synchronize' }), true);
  expect('by a maintainer', stranger(bad, { association: 'MEMBER' }), false);
  if (wrong.length) {
    console.error(`pr-guards.js decides wrongly:\n${wrong.join('\n')}`);
    process.exit(1);
  }
  console.log('pr-guards.js: each planted change is decided rightly.');
}
