#!/usr/bin/env python3
"""The model (tools/netmodel) against the lab's games (docs/measurements/NETWORK_COMPARISON.md): each run's network as the model's
link, its prediction next to what the game measured.

    model_check.py <runs folder> --netmodel <scfa_netmodel binary> [--shell "<command reading a script on stdin>"]
        [--out <file.json>] [--server-tick ms]

e.g. --shell "ssh host bash -s" --netmodel /path/on/host/scfa_netmodel when scfa_netmodel is built on another machine.

A run's network is its layout and condition (profiles.py). A lockstep link between two players crosses both their home
connections: one way it takes the sum of their delays, the jitter of both (netem's paretonormal table, the model's Link.table), and
the loss of either, 1 - (1 - p)^2, on a loss chain that the sender's other links share. A player's link to the server crosses one home connection and the server's distance. Runs with one
connection different, uneven layouts, events, bandwidth limits or a real-adapter design are left out.
"""

import argparse
import statistics
import glob
import csv
import json
import math
import re
import os
import shlex
import subprocess
import sys

# Lab builds from this time (the binary of 2026-12-07 ~17:23 UTC) send DATA copies by default (net_DuplicateGapMs 20).
COPIES_DEFAULT_SINCE = 1796664188
# The lab's build from COPIES_DEFAULT_SINCE also resets a channel's reordering allowance after 16 losses with none
# spurious (ChannelConfig::reorderPersist, in its tree from 2026-12-07 10:40 UTC); the games before it ran without.
REORDER_PERSIST_SINCE = COPIES_DEFAULT_SINCE
# The server repeats each new range of a losing player's view stream twice by default (--view-repeats 2) since the
# commit of this time (9 December); a run's own --view-repeats wins.
VIEW_REPEATS_SINCE = 1796790211
DESIGNS = {'sv': 'server', 'ls': 'channel', 'lx': 'retail', 'ja': 'retail', 'jo': 'tuned'}


def link_of(run):
    lay = run['layout_values']
    if len(lay['players']) != 1 or run.get('scope', 'all') != 'all' or run.get('events'):
        return None
    cond = run['profile_values']
    if any(k in cond for k in ('up', 'down', 'kbit', 'competing')):
        return None
    home = lay['players'][0] + cond.get('delay', 0.0)
    sigma = cond.get('jitter', 0.0)
    p = cond.get('loss', 0.0)
    burst = cond.get('burst', 1)
    players = len(run['uids'])
    return {
        # Through both home connections, each with netem's paretonormal jitter; the sender's line carries its datagrams
        # to every other player, so the loss chain moves (players - 1) times as fast.
        'lockstep': {'latency': 2 * home, 'sigma': sigma, 'homes': 2, 'loss': 1 - (1 - p) ** 2, 'burst': burst,
                     'share': max(1, players - 1), 'reorder': 1},
        # The server's own line has no jitter: netem's floor at 0 ms applies to the home connection's share alone.
        'server': {'latency': home + lay['server'], 'fixed': lay['server'], 'sigma': sigma, 'homes': 1, 'loss': p,
                   'burst': burst, 'reorder': 1},
    }


def server_rate(d, run):
    """Datagrams a second the server sent each player, from its log's per-player compression lines ('Seat ...: ... in N
    datagrams'). The line before them is every player's total ('to players ... in N datagrams'); averaging it in, as
    this did until 2026-12-08, put the rate about 1.6 times too high with four players."""
    p = os.path.join(d, 'server.out')
    if not os.path.exists(p):
        return None
    counts = [int(m.group(1)) for m in re.finditer(r'compression: Seat [^:]*: [\d.]+ MB in (\d+) datagrams', open(p, errors='replace').read())]
    return sum(counts) / len(counts) / run['seconds'] if counts else None


def view_minutes(d, seconds):
    """The game's mean view size (bytes) minute by minute, from the players' received wire KB/s in their probe logs
    ("rate a-b s: ... wire in x"), as the run's mean is taken below: the game's whole minutes that every probe saw
    for 30 s or more (the probes go on a few seconds after the game ends)."""
    per = []
    for f in sorted(glob.glob(os.path.join(d, 'probe-*.out'))):
        mins, seen = {}, set()
        for line in open(f, errors='replace'):
            m = re.search(r'rate (\d+)-\d+ s: [\d.]+ KB/s, wire in ([\d.]+)', line)
            if m and m.group(1) not in seen:
                seen.add(m.group(1))
                mins.setdefault(int(m.group(1)) // 60, []).append(float(m.group(2)))
        per.append(mins)
    if not per:
        return None
    out = []
    for k in range(min(min(max(m) for m in per) + 1, int(seconds // 60)) if all(per) else 0):
        if not all(len(m.get(k, [])) >= 30 for m in per):
            break
        kbs = sum(sum(m[k]) / len(m[k]) for m in per) / len(per)
        out.append(max(200.0, kbs * 100.0 * 1168.0 / 1228.0))
    return out or None


def lab_depth(d):
    """The client display's buffer depth in a client-server game: how long each beat waited between arriving and being
    shown (shown_s - arrived_s in the beat logs), in beats of 100 ms, the mean over every player's beats from beat 50."""
    w = []
    for f in sorted(glob.glob(os.path.join(d, 'beat-*.csv'))):
        for r in csv.DictReader(open(f)):
            try:
                k, arrived, shown = int(r['beat']), float(r['arrived_s']), float(r['shown_s'])
            except (TypeError, ValueError, KeyError):
                continue
            if k >= 50 and shown >= arrived:
                w.append((shown - arrived) / 0.1)
    return statistics.mean(w) if w else None


def server_gc(d):
    """The server's full Lua collection, every 70th beat, from the game's own beat logs: how late that beat's view
    and the next one left, past the five beats before (server_s, the server's send time; arrived_s in games before it
    was logged, where the network adds its own spread), each collection after the first 20 s in order: the model
    replays them (servergclist), the least over the players for each. It is the server's CPU time, not the network: an input to the model like the server's
    tick time, measured per game because it grows with play (40-60 ms early, 90-230 ms after 8 minutes) and differs
    between games."""
    files = sorted(glob.glob(os.path.join(d, 'beat-*.csv')))
    if not files:
        return None
    per = {}
    for f in files:
        rows = list(csv.DictReader(open(f)))
        col = 'server_s' if rows and 'server_s' in rows[0] else 'arrived_s'
        x = {}
        for r in rows:
            try:
                v = float(r[col])
            except (TypeError, ValueError):
                continue
            if v > 0:
                x[int(r['beat'])] = v - int(r['beat']) * 0.1
        for k in x:
            if k >= 200 and k % 70 == 0 and all(k - j in x for j in range(1, 6)) and all(k + j in x for j in range(4)):
                base = statistics.median(x[k - j] for j in range(1, 6))
                per.setdefault(k, []).append([(x[k + j] - base) * 1000.0 for j in range(4)])
    if len(per) < 3:
        return None
    # The collection's beat and the three after it (the large ones hold up to three more).
    # The least over the players: a collection holds every player's view alike, a lost datagram only one player's.
    return [[max(min(v[j] for v in per[k]), 0.0) for j in range(4)] for k in sorted(per)]


def run_script(shell, lines, jobs=6):
    """The lines run `jobs` at a time where the shell is, their outputs printed back in order. The script goes on the
    shell's stdin as bytes: text mode on Windows would end each line with CR."""
    script = ['d=$(mktemp -d)', 'export d', "cat > $d/cmds <<'EOF_CMDS'"]
    script += ['%s > $d/%d.out 2>&1' % (line, i) for i, line in enumerate(lines)]
    script += ['EOF_CMDS', "nice -n 10 taskset -c 8-14 xargs -P %d -d '\\n' -I{} sh -c '{}' < $d/cmds" % jobs,
               'for i in $(seq 0 %d); do cat $d/$i.out; done' % (len(lines) - 1), 'rm -rf $d']
    out = subprocess.run(shell, input=('\n'.join(script) + '\n').encode(), capture_output=True)
    out.stdout, out.stderr = out.stdout.decode(), out.stderr.decode()
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('runs')
    ap.add_argument('--netmodel', required=True)
    ap.add_argument('--shell', default='bash -s')
    ap.add_argument(
        '--netem-table',
        default='/usr/lib/x86_64-linux-gnu/tc/paretonormal.dist',
        help="netem's paretonormal table where scfa_netmodel runs (iproute2's tc/paretonormal.dist)",
    )
    ap.add_argument('--out')
    ap.add_argument(
        '--server-gc',
        action='store_true',
        help='replay the collections of each client-server game (servergclist, from its beat logs). Off by '
        'default: it explains the 150 ms game without loss, whose every freeze falls on one, but '
        'raises the lossy games 1.3-1.6 times, where the freezes of the lab fall on collections no more '
        'often than by chance',
    )
    ap.add_argument(
        '--mean-view',
        action='store_true',
        help='give the model one mean view size for the whole game. By default it gets the game view size '
        'minute by minute (viewlist, from the probe logs): views grow from about 5 to 57 KB/s a player '
        'over 10 minutes, and with that 25 of 31 client-server games came within 2 times against 22 of 30',
    )
    ap.add_argument(
        '--display',
        help='scfa_netbench where scfa_netmodel runs: client-server freezes from the client display code '
        'over the views the model draws beat by beat',
    )
    ap.add_argument(
        '--server-tick',
        type=float,
        default=None,
        help='the server tick time T_s (ms); by default measured on the clean run A-r0-sv',
    )
    a = ap.parse_args()
    cases = []
    for tag in sorted(os.listdir(a.runs)):
        d = os.path.join(a.runs, tag)
        if not (os.path.exists(os.path.join(d, 'summary.json')) and os.path.exists(os.path.join(d, 'run.json'))):
            continue
        run = json.load(open(os.path.join(d, 'run.json')))
        s = json.load(open(os.path.join(d, 'summary.json')))
        if (s.get('all') or {}).get('shown_ms', {}).get('p50') is None:
            continue  # a run that measured nothing (a failed start)
        # The setup is the last part of the name that names one: "B-bad-all-ls", and "W-wifi-sv-s1" for a repeat.
        design = next((p for p in reversed(tag.split('-')) if p in DESIGNS), None)
        if design is None:
            continue
        link = link_of(run)
        if not link:
            continue
        players = len(run['uids'])
        setup = DESIGNS[design]
        if setup == 'server':
            # The view size from what the players received: wire KB/s at 10 views a second, less datagram overhead.
            kbs = sum(p['wire_in_kbs']['mean'] for p in s['players']) / len(s['players'])
            view = max(200.0, kbs * 100.0 * 1168.0 / 1228.0)
            args = dict(link['server'], view=round(view))
            rate = server_rate(d, run)
            if rate:
                args['downrate'] = round(rate, 1)
            vl = view_minutes(d, run.get('seconds', 0)) if not a.mean_view else None
            if vl:
                args['viewlist'] = ','.join('%.0f' % v for v in vl)
            # The server's timeout copies (--timeout-copy-ms): as the run's --server-extra gave them. The lab's builds
            # so far had them off unless asked.
            extra = (run.get('server_extra') or '').split(',')
            if '--timeout-copy-ms' in extra and extra.index('--timeout-copy-ms') + 1 < len(extra):
                args['timeoutcopy'] = float(extra[extra.index('--timeout-copy-ms') + 1])
            # The server's view repeats (the model's srepeats; it has no loss gate, so they act as always on).
            repeats = 2 if run.get('started', 0) >= VIEW_REPEATS_SINCE else 0
            if '--view-repeats' in extra and extra.index('--view-repeats') + 1 < len(extra):
                repeats = int(float(extra[extra.index('--view-repeats') + 1]))
            if repeats:
                args['srepeats'] = repeats
            gc = server_gc(d) if a.server_gc else None
            if gc:
                args['servergclist'] = ','.join(':'.join('%.0f' % v for v in g) for g in gc)
        else:
            # The game's beat round: a beat runs once every player has every player's ack of every beat.
            args = dict(link['lockstep'], players=players, ackround=1)
            if setup == 'tuned':
                # Our engine sends DATA copies by default since COPIES_DEFAULT_SINCE (the lab's build of that time);
                # a run before it had none unless it named net_DuplicateGapMs.
                con = dict(kv.split('=', 1) for kv in (run.get('con_extra') or '').split(';') if '=' in kv)
                default = 20 if run.get('started', 0) >= COPIES_DEFAULT_SINCE else 0
                args['net_DuplicateGapMs'] = int(con.get('net_DuplicateGapMs', default))
            if setup == 'channel':
                args['consent'] = 1  # native ICE runs on libjuice, which checks consent
                args['echo'] = 1  # and on our netlink, whose offerer drops a link without echo answers for 10 s
                # The switches a run set with --con-extra. A run without them took the build's defaults: on (1) in
                # the lab's builds from COPIES_DEFAULT_SINCE, off in the runs before both changes.
                on = 1 if run.get('started', 0) >= COPIES_DEFAULT_SINCE else 0
                con = dict(kv.split('=', 1) for kv in (run.get('con_extra') or '').split(';') if '=' in kv)
                args['consentreq'] = int(con.get('net_NativeNetConsent', on))
                args['alivedata'] = int(con.get('net_NativeNetAlive', on))
        if setup in ('server', 'channel'):
            args['reorderpersist'] = 16 if run.get('started', 0) >= REORDER_PERSIST_SINCE else 0
        cases.append((tag, setup, args, s))
    lines = []
    for i, (tag, setup, args, _) in enumerate(cases):
        kv = ' '.join('%s=%s' % (k, v) for k, v in dict(args, netemtable=a.netem_table).items())
        disp = ' --display %s' % a.display if a.display and setup == 'server' else ''
        lines.append('%s predict setup=%s %s --json%s' % (a.netmodel, setup, kv, disp))
    # T_s from the clean server run first (the model with T_s = 0 against the game), then every prediction with it.
    shell = shlex.split(a.shell)
    out = run_script(shell, lines)
    preds = [json.loads(l) for l in out.stdout.splitlines() if l.startswith('{')]
    if len(preds) != len(cases):
        sys.exit('scfa_netmodel gave %d predictions for %d cases: %s' % (len(preds), len(cases), out.stderr[-500:]))
    tick = a.server_tick
    if tick is None:
        for (tag, setup, args, s), p in zip(cases, preds):
            if tag == 'A-r0-sv':
                tick = s['all']['shown_ms']['p50'] - p['order_p50']
        tick = tick or 0.0
        lines = [l.replace('setup=server', 'setup=server --server-tick %.1f' % tick) for l in lines]
        out = run_script(shell, lines)
        preds = [json.loads(l) for l in out.stdout.splitlines() if l.startswith('{')]
    rows = []
    print('server tick T_s = %.1f ms (from A-r0-sv)' % tick)
    print('%-16s %-8s %18s %18s %22s' % ('run', 'setup', 'order p50 m/g', 'order p99 m/g', 'frozen ms/min m/g'))
    for (tag, setup, args, s), p in zip(cases, preds):
        al = s['all']
        if setup == 'server':
            meas_stall = al.get('stall_left_ms_per_min', {}).get('mean')
            # The lab counts freezes from the moments real beats were shown, less the made-up beats' cover: the same
            # count over the model's views through the client's display code when it ran, else the formula.
            model_stall = p.get('sim_stall_left_per_min', p['stall_per_min'])
        else:
            meas_stall = al.get('stall_ms_per_min', {}).get('mean')
            # The model beat by beat (p['stall'] is the first-order formula), counted per minute of beats; the lab
            # counts per minute of wall-clock time, which the frozen time itself lengthens: s / (1 + s / 60,000).
            model_stall = p['stall_paced'] / (1.0 + p['stall_paced'] / 60000.0)
        row = {'run': tag, 'setup': setup, 'link': args,
               'model': {'order_p50': p['order_p50'], 'order_p99': p.get('order_p99'), 'stall_per_min': model_stall},
               'game': {'order_p50': al['shown_ms']['p50'], 'order_p99': al['shown_ms']['p99'], 'stall_per_min': meas_stall}}
        if setup == 'server':
            # The display's depth, beats waiting between arrival and display: the client's display code over the
            # model's views when it ran (sim_wait), else the window formula's depth; the lab's from its beat logs.
            row['model']['depth'] = p.get('sim_wait') if p.get('sim_wait') is not None else p.get('depth')
            row['game']['depth'] = lab_depth(os.path.join(a.runs, tag))
        rows.append(row)
        print('%-16s %-8s %8s / %-8s %8s / %-8s %10s / %-10s' % (
            tag, setup, p['order_p50'], round(al['shown_ms']['p50'], 1), p.get('order_p99'), round(al['shown_ms']['p99'], 1),
            model_stall, None if meas_stall is None else round(meas_stall, 1)))
    if a.out:
        json.dump({'server_tick_ms': tick, 'rows': rows}, open(a.out, 'w'), indent=1)


if __name__ == '__main__':
    main()
