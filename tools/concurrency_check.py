"""Prove the board's concurrency limits, and that it says why it refused.

Phase 7.3 asks for bounded concurrency with an observable queue. The board has
two limits stacked:

  * per account  - `UserService::beginRun()`, AUTH_DEFAULT_CONCURRENT (1): a
    second concurrent turn from the SAME account is refused with 429 and a
    sentence, before the socket is handed to a task.
  * global       - the AiClient scheduler with AI_MAX_RUNS (1) tickets: a run
    that cannot start waits in line and the waiting client gets `queue` frames
    with its place, which is the only way a parked request can report progress.

So the interesting experiment is two DIFFERENT accounts at once (both pass the
account gate, so the second must queue), plus a third from the first account
(must be refused), plus a workflow trigger on top (it takes a global ticket and
must not break anything). Everything is measured from `/api/status`'s
`sched.running` / `sched.waiting` counters, which come from the scheduler itself.

Usage: python tools/concurrency_check.py [--host 192.168.1.53]
       [--user admin] [--pass iflytek2026]
       [--user2 bob] [--pass2 bob123456]
"""

import argparse
import http.cookiejar
import io
import json
import sys
import threading
import time
import urllib.error
import urllib.request


class Session:
    def __init__(self, host, user, password):
        self.host = host
        self.base = 'http://%s' % host
        self.user = user
        self.password = password
        self.jar = http.cookiejar.CookieJar()
        self.opener = urllib.request.build_opener(
            urllib.request.HTTPCookieProcessor(self.jar))

    def login(self):
        body = json.dumps({'user': self.user, 'pass': self.password}).encode()
        request = urllib.request.Request(self.base + '/api/login', data=body,
                                         headers={'Content-Type': 'application/json'})
        with self.opener.open(request, timeout=30) as answer:
            return json.loads(answer.read().decode())

    def get(self, path, timeout=30):
        return self._call('GET', path, None, timeout)

    def post(self, path, payload, timeout=30):
        return self._call('POST', path, payload, timeout)

    def delete(self, path, payload, timeout=30):
        return self._call('DELETE', path, payload, timeout)

    def probe(self, path, timeout=20):
        """One GET that never re-logs in, so a 401 can be observed."""
        request = urllib.request.Request(self.base + path,
                                        headers={"Accept": "application/json"})
        with self.opener.open(request, timeout=timeout) as answer:
            return json.loads(answer.read().decode())

    def _call(self, method, path, payload, timeout):
        """One request, with a single re-login if the board says 401.

        A 401 here is not a failed check: the board keeps one session per account,
        so anything that logs in elsewhere (a person, another test, a reboot that
        clears the table) can take the slot away mid-run. Retrying once keeps the
        measurement about concurrency instead of about who logged in last.
        """
        for attempt in (1, 2):
            body = None if payload is None else json.dumps(payload).encode()
            request = urllib.request.Request(self.base + path, data=body, method=method,
                                            headers={'Content-Type': 'application/json'})
            try:
                with self.opener.open(request, timeout=timeout) as answer:
                    return json.loads(answer.read().decode())
            except urllib.error.HTTPError as problem:
                if problem.code != 401 or attempt == 2:
                    raise
                self.login()


class Turn(threading.Thread):
    """One agent turn: how long, which frames, and how it was stopped."""

    def __init__(self, session, name, prompt, delay=0.0):
        threading.Thread.__init__(self, daemon=True)
        self.session = session
        self.name = name
        self.prompt = prompt
        self.delay = delay
        self.status = 0
        self.frames = []
        self.text = ''
        self.queue_at = None
        self.done_at = None
        self.refusal = ''

    def run(self):
        if self.delay:
            time.sleep(self.delay)
        body = json.dumps({'prompt': self.prompt,
                           'session': 'cc-' + self.name}).encode()
        request = urllib.request.Request(
            self.session.base + '/api/agent', data=body,
            headers={'Content-Type': 'application/json',
                     'Accept': 'text/event-stream'})
        started = time.time()
        try:
            with self.session.opener.open(request, timeout=300) as answer:
                self.status = answer.getcode()
                decoder = json.JSONDecoder()
                for raw in answer:
                    line = raw.decode('utf-8', 'replace').strip()
                    if not line.startswith('data:'):
                        continue
                    try:
                        frame = decoder.decode(line[5:].strip())
                    except ValueError:
                        continue
                    self.frames.append(frame)
                    kind = frame.get('t')
                    if kind == 'queue' and self.queue_at is None:
                        self.queue_at = time.time() - started
                    if kind == 'text':
                        self.text += frame.get('d', '')
                    if kind == 'err':
                        self.refusal = frame.get('d', '')
                    if kind == 'done':
                        break
        except urllib.error.HTTPError as problem:
            self.status = problem.code
            try:
                self.refusal = json.loads(problem.read().decode()).get('message', '')
            except Exception:
                self.refusal = 'HTTP %d' % problem.code
        except Exception as problem:  # a refused run is a result, not a crash
            self.refusal = '%s: %s' % (type(problem).__name__, problem)
        self.done_at = time.time() - started


def sample(session, stop, samples, failures):
    while not stop.is_set():
        try:
            status = session.get('/api/status', timeout=15)
            sched = status.get('sched') or {}
            samples.append((time.time(), int(sched.get('running', -1)),
                            int(sched.get('waiting', -1)),
                            int(status['heap']['free']),
                            int(status.get('uptime', 0))))
        except Exception as problem:
            failures.append('%s: %s' % (type(problem).__name__, problem))
        stop.wait(0.35)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--host', default='192.168.1.53')
    parser.add_argument('--user', default='admin')
    parser.add_argument('--pass', dest='password', default='iflytek2026')
    parser.add_argument('--user2', default='bob')
    parser.add_argument('--pass2', dest='password2', default='bob123456')
    parser.add_argument('--max-runs', type=int, default=1,
                        help='AI_MAX_RUNS the firmware was built with')
    args = parser.parse_args()

    out = io.open('tools/concurrency_check.log', 'w', encoding='utf-8')
    checks = []

    def say(line):
        print(line)
        out.write(line + '\n')
        out.flush()

    def check(ok, label, detail=''):
        checks.append((bool(ok), label))
        say('%s %s%s' % ('PASS' if ok else 'FAIL', label,
                         '' if not detail else ' :: ' + str(detail)))

    first = Session(args.host, args.user, args.password)
    check(first.login().get('ok') is True, 'logged in as ' + args.user)

    second_account = Session(args.host, args.user2, args.password2)
    try:
        second_account.login()
        have_second = True
    except urllib.error.HTTPError as problem:
        have_second = False
        say('skip second account (%s): %s' % (args.user2, problem))
    setup = first

    # One session per account is deliberate (auth_core.c: "a second login replaces
    # the first"), so the OLDER cookie has to stop working. State it, because it
    # looks like a bug the first time a second device kicks you out.
    stale = Session(args.host, args.user, args.password)
    stale.login()
    # Ask with the OLDER cookie (setup's) and do NOT let it re-login: _call() treats
    # a 401 as "somebody else took the slot" and signs in again, which would hide
    # exactly this check's answer.
    try:
        setup.probe('/api/session', timeout=20)
        check(False, 'one session per account (the newer login wins)')
    except urllib.error.HTTPError as problem:
        check(problem.code == 401, 'one session per account (the newer login wins)',
              'older cookie -> %d' % problem.code)
    setup.login()  # take the slot back

    name = 'cc-probe'
    try:  # a previous interrupted run may have left the probe behind
        setup.delete('/api/workflows', {'name': name})
    except Exception:
        pass
    setup.post('/api/workflows', {'name': name, 'title': '并发探针',
                                  'trigger': 'manual', 'prompt': '只回答两个字：收到'})
    known = [item for item in setup.get('/api/workflows').get('items', [])
             if item.get('name') == name]
    check(bool(known), 'workflow exists for the trigger', len(known))

    stop = threading.Event()
    samples = []
    failures = []
    threading.Thread(target=sample, args=(setup, stop, samples, failures),
                     daemon=True).start()

    slow = '请分点解释 TCP 三次握手和四次握手，尽量详细，不少于三百字。'
    turn_a = Turn(setup, 'a', slow)
    turn_b = Turn(second_account if have_second else setup, 'b',
                  '请分点解释为什么 TCP 需要 TIME_WAIT，尽量详细，不少于三百字。',
                  delay=1.5)
    turn_c = Turn(setup, 'c', '只回答两个字：收到', delay=3.0)
    turn_a.start()
    turn_b.start()
    turn_c.start()

    time.sleep(5.0)
    trigger_at = time.time()
    trigger = setup.post('/api/workflows/run', {'name': name, 'wf': name})
    check(trigger.get('ok') is True, 'workflow run accepted', trigger.get('note', ''))

    for turn in (turn_a, turn_b, turn_c):
        turn.join(320)
    stop.set()

    running = [row[1] for row in samples if row[1] >= 0]
    waiting = [row[2] for row in samples if row[2] >= 0]
    say('')
    say('samples=%d  max running=%d  max waiting=%d  free %d..%d'
        % (len(samples), max(running or [0]), max(waiting or [0]),
           min(row[3] for row in samples) if samples else 0,
           max(row[3] for row in samples) if samples else 0))

    check(max(running or [0]) <= args.max_runs,
          'never more than AI_MAX_RUNS model calls at once',
          'max=%d limit=%d' % (max(running or [0]), args.max_runs))

    uptimes = [row[4] for row in samples if row[4] > 0]
    rebooted = [(a, b) for a, b in zip(uptimes, uptimes[1:]) if b < a]
    check(not rebooted, 'the board did not reboot during the test',
          'uptime %s..%s' % (uptimes[0] if uptimes else '-',
                             uptimes[-1] if uptimes else '-')
          + ('' if not rebooted else ' :: went backwards %d times' % len(rebooted)))

    answered = [turn for turn in (turn_a,) if turn.text]
    check(bool(answered), 'the admitted turn got an answer',
          'a %.1fs text=%d %s' % (turn_a.done_at or -1, len(turn_a.text),
                                  turn_a.refusal or '-'))

    # The second account is either parked in the scheduler queue (heap had room) or
    # refused with a sentence (it did not). Both are bounded behaviour; what would
    # not be is silence or a dead socket.
    parked = turn_b.queue_at is not None or bool(turn_b.text)
    refused_b = turn_b.status in (429, 503) and bool(turn_b.refusal)
    check(parked or refused_b, 'the second account was queued or told why not',
          'b status=%d %.1fs queue_at=%s text=%d say=%s'
          % (turn_b.status, turn_b.done_at or -1, turn_b.queue_at,
             len(turn_b.text), turn_b.refusal or '-'))
    if parked and turn_b.text:
        check(max(waiting or [0]) >= 1 or turn_b.queue_at is not None,
              'the queued turn was visible in sched.waiting or via a queue frame',
              'max waiting=%d' % max(waiting or [0]))

    refused = turn_c
    check(refused.status == 429 and bool(refused.refusal),
          'a second turn from the same account is refused with a reason',
          'status=%d %.1fs %s' % (refused.status, refused.done_at or -1, refused.refusal))

    # While a turn held the only ticket the workflow could not start. Now that the
    # board is idle it must actually run and record it.
    setup.post('/api/workflows/run', {'name': name, 'wf': name})
    fresh = []
    for _ in range(60):
        time.sleep(2.0)
        after = setup.get('/api/workflows')
        item = [row for row in after.get('items', []) if row.get('name') == name]
        runs = (item[0].get('runs') or []) if item else []
        fresh = [run for run in runs if run.get('at', 0) >= int(trigger_at) - 2]
        if fresh:
            break
    check(bool(fresh), 'the workflow ran once the board was idle', len(fresh))
    if fresh:
        check(bool(fresh[0].get('ok')) or bool(fresh[0].get('why')),
              'the workflow recorded an outcome, not silence',
              'ok=%s why=%s bytes=%s' % (fresh[0].get('ok'), fresh[0].get('why') or '-',
                                         fresh[0].get('bytes')))

    check(not failures, 'the status probe never failed while the board was busy',
          '%d failures%s' % (len(failures), '' if not failures else ' :: ' + failures[0]))

    try:
        say('cleanup: %s' % json.dumps(setup.delete('/api/workflows', {'name': name}))[:80])
    except Exception as problem:
        say('cleanup failed: %s' % problem)

    bad = [label for ok, label in checks if not ok]
    say('')
    if bad:
        say('CONCURRENCY FAILED (%d of %d checks): %s'
            % (len(bad), len(checks), '; '.join(bad)))
        out.close()
        return 1
    say('CONCURRENCY OK (%d checks)' % len(checks))
    out.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
