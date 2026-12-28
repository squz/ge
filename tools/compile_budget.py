#!/usr/bin/env python3
# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""Slots of the one shared compile budget, for scripts that fan out.

The budget is GE_COMPILE_BUDGET jobs (tools/jobs.mk exports it; default: the
CPU count). Under make it is make's jobserver; otherwise it is a jobserver made
here, so a script's children always share one. A script already holds one slot,
its recipe's, and borrows one token from the jobserver for each further job.

make takes the recipe's slot back the moment the recipe's process ends. So that
process is not the script but its holder (`compile_budget.py hold`), which runs
the script as a child and ends, with the script's status, only when no job is
left. A script or job killed at any point therefore leaves no compile that make
does not count. If the holder itself is killed outright, its jobs are stopped.

The holder's second child, the broker, alone reads and writes the jobserver for
the script. A job holds a lease, an open descriptor on a fifo the broker reads.
The kernel closes it when the job ends, however it ends, and the broker then
returns the token. The broker ignores the signals that stop a gate, and ends
once the script and its jobs are gone and every token is back. So no signal to a
script, a job or a holder can lose a token or add one.

Clients: hold() and run() here, and tools/compile-budget.sh.
Requests, one byte each on descriptor 19, answered in order on descriptor 18:
  j  a slot for one job           -> "1 <lease path>"
  b  a slot, and all that are free -> "<slots> <lease path>"
  l  lend the script's own slot    -> "ok"
  r  take a lent slot back         -> "ok"
A client opens the lease path read-write, writes one byte, passes the descriptor
to the job and closes its own copy.
"""

import fcntl
import os
import re
import select
import signal
import stat
import subprocess
import sys
import tempfile
import threading
import time
import traceback

REPLIES, REQUESTS = 18, 19  # the script's ends; tools/compile-budget.sh uses 17 as well
HOLDER = 'GE_HOLDER'  # in the script's environment: "<holder's pid> <job cap>"
OWN = None  # the slot the script held already; any other slot is a token's bytes


def _count(value):
    """A job count from the environment: 1 if it is not one."""
    return int(value) if re.fullmatch(r'[1-9][0-9]*', value) else 1


def budget(env=os.environ):
    value = env.get('GE_COMPILE_BUDGET', '')
    return _count(value) if value else os.cpu_count() or 4


def _is_fifo(fd):
    try:
        return stat.S_ISFIFO(os.fstat(fd).st_mode)
    except OSError:
        return False


def _inherited_pool():
    """(read fd, write fd) of the jobserver make passed down, or None."""
    for word in os.environ.get('MAKEFLAGS', '').split():
        found = re.fullmatch(r'--jobserver-(?:fds|auth)=(?:(\d+),(\d+)|fifo:(.+))', word)
        if not found:
            continue
        if found[3]:
            try:
                if not stat.S_ISFIFO(os.stat(found[3]).st_mode):
                    return None
                read = os.open(found[3], os.O_RDONLY | os.O_NONBLOCK)
                return read, os.open(found[3], os.O_WRONLY)
            except OSError:
                return None
        fds = int(found[1]), int(found[2])
        return fds if all(map(_is_fifo, fds)) else None
    return None


class _Lease:
    def __init__(self, path, slots):
        self.path, self.slots = path, slots
        os.mkfifo(path, 0o600)
        self.read = os.open(path, os.O_RDONLY | os.O_NONBLOCK)
        # Ours until the client has its own, so the fifo cannot look closed early.
        self.keeper = os.open(path, os.O_WRONLY | os.O_NONBLOCK)

    def taken(self):
        """The client has the lease open: from here it lasts as long as the job."""
        if self.keeper is not None:
            os.close(self.keeper)
            self.keeper = None
            os.unlink(self.path)


class Broker:
    def __init__(self, cap, pool, script, inbox, replies, alive):
        self.pool_read, self.pool_write = pool
        self.cap = cap
        self.script = script
        self.inbox = inbox      # requests; ends when the script and all it ran outside a lease are gone
        self.replies = replies
        self.alive = alive      # the holder's word on the script, or its own death
        self.kill_at = None     # when what is left of a dead holder's script is killed outright
        self.own_free = True
        self.lent = False
        self.leases = []
        self.serial = 0
        self.private_read = None  # the descriptor a token read is blocked on
        self.null = os.open(os.devnull, os.O_RDONLY)
        signal.signal(signal.SIGALRM, self._interrupt)

    # make's pipe is blocking, and its flags belong to everyone who holds it. A
    # token select() saw may be gone by the time we read. So read a private
    # duplicate, and on a timer point that at /dev/null: the read then ends with
    # no data. A read that did get a token still returns it.
    def _interrupt(self, *_):
        if self.private_read is not None:
            self.interrupted = True
            os.dup2(self.null, self.private_read)

    def _read_token(self):
        """A token, or b'' if there is none now."""
        if self.pool_read is None or not select.select([self.pool_read], [], [], 0)[0]:
            return b''
        self.interrupted = False
        self.private_read = fd = os.dup(self.pool_read)
        signal.setitimer(signal.ITIMER_REAL, 0.05, 0.05)
        try:
            token = os.read(fd, 1)
        except BlockingIOError:  # a named jobserver, which we opened ourselves
            return b''
        finally:
            signal.setitimer(signal.ITIMER_REAL, 0)
            self.private_read = None
            os.close(fd)
        if not token and not self.interrupted:
            if not self.lent:
                print('ge: the jobserver closed; continuing in one compile slot', file=sys.stderr)
            self.pool_read = None
        return token

    def _take(self):
        """Slots for one more job: [slot], or [] if there is none now."""
        if sum(len(lease.slots) for lease in self.leases) >= self.cap:
            return []
        if self.own_free:
            self.own_free = False
            return [OWN]
        token = self._read_token()
        return [token] if token else []

    def _give_back(self, slots):
        for slot in slots:
            if slot is OWN:
                self.own_free = True
            elif slot:
                self._write_token(slot)

    def _write_token(self, token):
        try:
            os.write(self.pool_write, token)
        except BrokenPipeError:
            pass  # make has gone, and its pool with it

    def _grant(self, all_free):
        slots = self._take()
        if not slots:
            return None
        lease = _Lease(os.path.join(self.dir, str(self.serial)), slots)
        self.serial += 1
        self.leases.append(lease)
        while all_free:
            more = self._take()
            if not more:
                break
            slots += more
        return f'{len(slots)} {lease.path}'

    def _answer(self, request):
        """The reply to a request, or None while it has to wait."""
        if request in 'jb':
            return self._grant(request == 'b')
        if request == 'l':
            if self.own_free and not self.lent:
                self.own_free, self.lent = False, True
                self._write_token(b'+')
            return 'ok'
        if request == 'r':
            return 'ok' if self._reclaim() else None
        raise ValueError(f'unknown request {request!r}')

    def _reclaim(self):
        if self.lent and (self._read_token() or self.pool_read is None):
            self.own_free, self.lent = True, False
        return not self.lent

    def _collect(self, ready):
        for lease in [each for each in self.leases if each.read in ready]:
            if os.read(lease.read, 100):
                lease.taken()
            else:
                self._drop(lease)

    def _drop(self, lease):
        lease.taken()
        os.close(lease.read)
        self.leases.remove(lease)
        self._give_back(lease.slots)

    def _requests_over(self):
        """The script is gone: nobody will take an unopened lease."""
        if self.inbox is not None:
            os.close(self.inbox)
            self.inbox = None
        for lease in [each for each in self.leases if each.keeper is not None]:
            self._drop(lease)

    def _hear_holder(self):
        note = os.read(self.alive, 1)
        os.close(self.alive)
        self.alive = None
        if note == b'x':
            self._requests_over()  # what an ended script left running outside a lease is no compile
        elif not note:
            # make has the recipe's slot back already. TERM first: a make among
            # them then returns the tokens it holds.
            self.victims = signal_tree(self.script, signal.SIGTERM)
            self.kill_at = time.monotonic() + 2

    def serve(self):
        self.dir = tempfile.mkdtemp(prefix='ge-slots-')
        request = ''
        while self.inbox is not None or self.leases or self.lent:
            waiting = [lease.read for lease in self.leases]
            waiting += [fd for fd in (self.inbox, self.alive) if fd is not None]
            wants_token = self.lent if self.inbox is None else (
                request == 'r' or request and sum(len(each.slots) for each in self.leases) < self.cap)
            if wants_token and self.pool_read is not None:
                waiting.append(self.pool_read)
            ready = select.select(waiting, [], [], self.kill_at and max(0, self.kill_at - time.monotonic()))[0]
            self._collect(ready)
            if self.kill_at and time.monotonic() >= self.kill_at:
                self.kill_at = None
                for pid in self.victims:
                    send(pid, signal.SIGKILL)
                self._requests_over()
            if self.inbox is not None and self.inbox in ready:
                request = os.read(self.inbox, 100).decode()
                if not request:
                    self._requests_over()
            if self.alive in ready:
                self._hear_holder()
            if self.inbox is None or self.kill_at:
                request = ''
            if request:
                answer = self._answer(request)
                if answer is not None:
                    request = ''
                    self._reply(answer)
            if self.inbox is None and not self.leases and self.pool_write is not None:
                os.close(self.pool_write)  # make, which drains its pipe as it exits, must see us let go
                self.pool_write = None
            if self.inbox is None and self.lent:
                self._reclaim()
        os.rmdir(self.dir)

    def _reply(self, text):
        try:
            os.write(self.replies, text.encode() + b'\n')
        except BrokenPipeError:
            pass  # the script has gone; the end of its requests says so too


# ── the holder ──────────────────────────────────────────────────────

def send(pid, number):
    try:
        os.kill(pid, number)
    except (ProcessLookupError, PermissionError):
        pass


def _children(pids, *match):
    try:
        found = subprocess.run(['pgrep', *match, '-P', ','.join(map(str, pids))], stdin=subprocess.DEVNULL,
                               stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    except OSError:
        return []
    return [int(word) for word in found.stdout.split()]


def _tree(pid):
    """pid and its descendants, down to nested holders: each answers for its own."""
    seen = [pid]
    level = [pid]
    while level:
        holders = _children(level, '-f', r'compile_budget\.py hold ')
        level = [each for each in _children(level) if each not in seen]
        seen += level
        level = [each for each in level if each not in holders]
    return seen


def signal_tree(pid, number):
    """Send every process of the tree the signal; the processes it was sent to."""
    send(pid, signal.SIGSTOP)  # it starts nothing while we look
    pids = _tree(pid)
    for each in pids:
        send(each, number)
    send(pid, signal.SIGCONT)
    return pids


def _high(fd, inheritable=False):
    """fd moved clear of the numbers scripts and make use."""
    moved = fcntl.fcntl(fd, fcntl.F_DUPFD_CLOEXEC, 20)
    os.close(fd)
    os.set_inheritable(moved, inheritable)
    return moved


def _with_jobserver(flags, pool):
    """MAKEFLAGS naming our pool, and no other -j or jobserver."""
    words = [word for word in flags.split(' ') if word and not re.match(r'--jobserver|--jobs|-j', word)]
    letters = []
    if words and re.fullmatch(r'[A-Za-z][A-Za-z0-9.]*', words[0]):  # make's own form: "kj3"
        letters = [re.sub(r'j[0-9]*', '', words.pop(0))]
    return ' '.join(filter(None, letters + [f'--jobserver-fds={pool[0]},{pool[1]}', '-j'] + words))


def _start_script(command, env, cap, replies, requests, mask):
    pid = os.fork()
    if pid:
        return pid
    try:
        os.dup2(replies, REPLIES)
        os.dup2(requests, REQUESTS)
        env[HOLDER] = f'{os.getppid()} {cap}'
        for name in ('SIGPIPE', 'SIGXFSZ'):  # Python ignores these; a script must not
            signal.signal(getattr(signal, name), signal.SIG_DFL)
        signal.pthread_sigmask(signal.SIG_SETMASK, mask)
        os.execvpe(command[0], command, env)
    except OSError as error:
        print(f'ge: {command[0]}: {error.strerror}', file=sys.stderr, flush=True)
    finally:
        os._exit(127)


def _start_broker(cap, pool, script, ours, theirs, mask):
    pid = os.fork()
    if pid:
        return pid
    status = 1
    try:
        for number in STOPPERS:
            signal.signal(number, signal.SIG_IGN)
        signal.pthread_sigmask(signal.SIG_SETMASK, mask)
        for fd in theirs:
            os.close(fd)
        Broker(cap, pool, script, *ours).serve()
        status = 0
    except BaseException:
        traceback.print_exc()
    finally:
        os._exit(status)


STOPPERS = (signal.SIGHUP, signal.SIGINT, signal.SIGQUIT, signal.SIGTERM)


def hold_command(cap, command):
    """Run command as a script of the budget; end as it ended, once its jobs are gone."""
    limit = budget()
    cap = min(limit, _count(cap)) if cap else limit
    env = dict(os.environ)
    pool = _inherited_pool()
    if pool is None:
        pool = tuple(_high(fd, inheritable=True) for fd in os.pipe())
        os.write(pool[1], b'+' * (limit - 1))
        env['MAKEFLAGS'] = _with_jobserver(env.get('MAKEFLAGS', ''), pool)
    inbox, requests = map(_high, os.pipe())
    replies, answers = map(_high, os.pipe())
    alive, word = map(_high, os.pipe())

    ended = {}
    script = None

    def forward(number, _):
        # A signal to the whole group has reached the script already; one to
        # this process alone (make's, on its own way out) has not.
        if script in ended:
            return
        pids = _tree(script)
        time.sleep(0.5)
        for pid in pids:
            send(pid, number)

    mask = signal.pthread_sigmask(signal.SIG_BLOCK, STOPPERS)
    script = _start_script(command, env, cap, replies, requests, mask)
    broker = _start_broker(cap, pool, script, (inbox, answers, alive), (requests, replies, word), mask)
    for fd in (inbox, requests, replies, answers, alive, *pool):
        os.close(fd)
    for number in STOPPERS:
        if signal.getsignal(number) != signal.SIG_IGN:
            signal.signal(number, forward)
    signal.pthread_sigmask(signal.SIG_SETMASK, mask)

    while len(ended) < 2:
        pid, status = os.wait()
        ended[pid] = status
        if pid == script:
            try:
                os.write(word, b's' if os.WIFSIGNALED(status) else b'x')
            except BrokenPipeError:
                pass  # the broker saw the script's end first
        elif pid == broker and status:
            print('ge: the compile budget broker died; stopping its script', file=sys.stderr, flush=True)
            if script not in ended:
                signal_tree(script, signal.SIGTERM)
    status = ended[script]
    if ended[broker]:
        sys.exit(1)
    if os.WIFSIGNALED(status):
        number = os.WTERMSIG(status)
        if number != signal.SIGKILL:
            signal.signal(number, signal.SIG_DFL)
        os.kill(os.getpid(), number)
        sys.exit(128 + number)
    sys.exit(os.WEXITSTATUS(status))


# ── Python scripts ──────────────────────────────────────────────────

def _held():
    return os.environ.get(HOLDER, '').split(' ')[0] == str(os.getppid())


def hold():
    """First thing in a program that uses run(): start it again under a holder."""
    if not _held():
        os.execv(sys.executable, [sys.executable, os.path.abspath(__file__), 'hold', '', sys.executable, *sys.argv])


class _Client:
    def __init__(self):
        if not _held():
            raise RuntimeError('compile_budget.run() needs compile_budget.hold() first')
        self.lock = threading.Lock()
        self.pool = _inherited_pool()
        self.replies = os.fdopen(REPLIES, 'rb', closefd=False)

    def lease(self):
        """A descriptor that holds one slot until every copy of it is closed."""
        with self.lock:
            os.write(REQUESTS, b'j')
            line = self.replies.readline().decode()
            if not line:
                raise RuntimeError('the compile budget broker died')
            fd = os.open(line.rstrip('\n').split(' ', 1)[1], os.O_RDWR)
            os.write(fd, b'.')
            return fd


_client = None
_client_lock = threading.Lock()


def run(args, **kwargs):
    """subprocess.run(args, **kwargs), holding one slot of the budget."""
    global _client
    with _client_lock:
        _client = _client or _Client()
    lease = _client.lease()
    try:
        return subprocess.run(args, pass_fds=(*_client.pool, lease), **kwargs)
    finally:
        os.close(lease)


if __name__ == '__main__':
    if sys.argv[1:2] != ['hold'] or len(sys.argv) < 4:
        sys.exit("usage: compile_budget.py hold <job cap, or ''> <command> [argument...]")
    hold_command(sys.argv[2], sys.argv[3:])
