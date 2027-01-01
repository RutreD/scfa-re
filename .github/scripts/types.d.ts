// What the scripts of this folder use of GitHub and of Node, for the type check of cmake/launch/linters/javascript.cmake.
// It holds nothing else, so that no package has to be kept up for it: something new that a script uses is added here.

// ---- GitHub, as its REST interface answers: https://docs.github.com/en/rest ----

interface Repo {
  owner: string;
  repo: string;
}

interface Label {
  name: string;
}

/**
 * Null or without a login: the account was deleted.
 */
type Actor = { login?: string; type?: string } | null;

interface ChangedFile {
  filename: string;
  previous_filename?: string;
  status: string;
  changes: number;
  patch?: string; // GitHub leaves it out when it is long
}

interface Commit {
  sha: string;
  parents: unknown[];
  commit: { message: string };
}

interface ListedPullRequest {
  number: number;
  title: string;
  body: string | null;
  state: string;
  author_association: string;
  labels: Label[];
}

/**
 * One that was asked for by its number.
 */
interface PullRequest extends ListedPullRequest {
  mergeable: boolean | null; // null: not worked out yet
  changed_files: number;
}

interface ListedIssue {
  number: number;
  title: string;
}

/**
 * `conclusion` is null while it runs: https://docs.github.com/en/rest/actions/workflow-runs
 */
interface WorkflowRun {
  id: number;
  name: string;
  event: string;
  conclusion: string | null;
  head_sha: string;
  html_url: string;
  created_at: string;
}

interface Comment {
  node_id: string;
  html_url: string;
  author_association?: string;
  body?: string;
  user: Actor;
}

type Page = { per_page: number };
type OfPull = Repo & { pull_number: number };
type OfIssue = Repo & { issue_number: number };
type Call<Ask, Data> = (ask: Ask) => Promise<{ data: Data }>;

interface GitHub {
  paginate<Ask, One>(call: Call<Ask, One[]>, ask: Ask): Promise<One[]>;
  graphql(query: string, values: Record<string, unknown>): Promise<unknown>;
  rest: {
    pulls: {
      get: Call<OfPull, PullRequest>;
      list: Call<Repo & Page & { state: string; base: string }, ListedPullRequest[]>;
      listCommits: Call<OfPull & Page, Commit[]>;
      listFiles: Call<OfPull & Page, ChangedFile[]>;
    };
    issues: {
      get: Call<OfIssue, { body?: string | null }>;
      getComment: Call<Repo & { comment_id: number }, Comment>;
      listEvents: Call<OfIssue & Page, { event: string; label?: Label; actor: Actor }[]>;
      listLabelsOnIssue: Call<OfIssue & Page, Label[]>;
      addLabels: Call<OfIssue & { labels: string[] }, unknown>;
      removeLabel: Call<OfIssue & { name: string }, unknown>;
      listForRepo: Call<Repo & Page & { state: string; creator: string }, ListedIssue[]>;
      create: Call<Repo & { title: string; body: string; labels: string[] }, unknown>;
      createComment: Call<OfIssue & { body: string }, unknown>;
      update: Call<OfIssue & { body?: string; state?: string }, unknown>;
    };
    actions: {
      listWorkflowRuns: Call<
        Repo & Page & { workflow_id: string; branch: string; status: string },
        { workflow_runs: WorkflowRun[] }
      >;
      listJobsForWorkflowRun: Call<Repo & Page & { run_id: number }, { name: string; conclusion: string | null }[]>;
    };
    repos: {
      compareCommitsWithBasehead: Call<Repo & { basehead: string }, { commits: Commit[] }>;
    };
  };
}

// ---- The events, by the name that starts a workflow: https://docs.github.com/en/webhooks ----

interface PushContext {
  eventName: 'push';
  ref: string;
  repo: Repo;
  payload: { before: string; after: string };
}

interface PullRequestContext {
  eventName: 'pull_request' | 'pull_request_target';
  repo: Repo;
  payload: { action: string; pull_request: PullRequest };
}

interface IssueContext {
  eventName: 'issues';
  repo: Repo;
  payload: { issue: { number: number } };
}

interface CommentContext {
  eventName: 'issue_comment';
  repo: Repo;
  payload: { comment: { id: number } };
}

interface WorkflowRunContext {
  eventName: 'workflow_run' | 'workflow_dispatch';
  actor: string;
  repo: Repo;
}

// ---- What actions/github-script hands to a script: https://github.com/actions/github-script ----

interface Core {
  info(text: string): void;
  notice(text: string): void;
  warning(text: string): void;
  setFailed(text: string): void;
  setOutput(name: string, value: string): void;
  summary: Summary;
}

interface Summary {
  addHeading(text: string, level: number): Summary;
  addList(items: string[]): Summary;
  write(): Promise<Summary>;
}

interface Run<Context> {
  github: GitHub;
  context: Context;
  core: Core;
}

// ---- Node: https://nodejs.org/api ----

declare const __dirname: string;
declare const console: { log(text: string): void; error(text: unknown): void };
declare const process: {
  argv: string[];
  exitCode?: number;
  exit(code: number): never;
  cpuUsage(before?: { user: number; system: number }): { user: number; system: number };
};
declare function setTimeout(run: () => void, milliseconds: number): unknown;
declare const module: { exports: any };
declare const require: { (name: string): any; main: unknown };

declare module 'fs' {
  export function readFileSync(file: string, encoding: 'utf8'): string;
  export function readdirSync(folder: string, options: { recursive: true }): string[];
}
declare module 'path' {
  export function join(...parts: string[]): string;
  export const posix: { join(...parts: string[]): string; dirname(file: string): string };
}
declare module 'child_process' {
  export function execFileSync(program: string, words: string[], options: { encoding: 'utf8' }): string;
}
declare module 'assert' {
  function assert(value: unknown, message?: string): asserts value;
  namespace assert {
    function strictEqual(actual: unknown, expected: unknown, message?: string): void;
    function throws(run: () => unknown): void;
    function deepStrictEqual(actual: unknown, expected: unknown, message?: string): void;
  }
  export = assert;
}
