# Historical: TLA+ models of the removed `ged` daemon

**Not a gate. Not current.** These specs model `ged`'s session lifecycle and
wire handshake (`daemon.go`), a daemon that Plateau P (🎯T145, 2026-07-11)
deleted. The stream relay now lives in spyder, and ge's own session code
(`src/bridge/ServerSession.mm`, per-session state, 🎯T163) is not described by
these specs. Running TLC on them decides nothing about ge or spyder today.

Nothing in `make`, CI or bullseye runs them. They are kept as a record of the
invariants `ged` was designed against. If a live session-lifecycle spec is
wanted, write one against `ServerSession.mm` or spyder's relay and wire it to a
bounded `make tla` target; do not revive these.

`tla2tools.jar` is deliberately not in the tree (no committed binaries).
