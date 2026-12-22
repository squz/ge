# Dropship v1

Compile this optional client in the app target so mobile prebuilds shared by
multiple games never choose a tenant or enable production grants.

- On macOS, set GE_DROPSHIP=1 before including Module.mk.
- On iOS and Android, compile src/dropship/{api,client,operations,protocol}.cpp
  and the platform file (apple.mm with ARC and Security plus
  environment_apple.swift, or android.cpp with SDL and the ge.Dropship Java
  class). Use C++20 and include ge/include and ge/vendor/include. Keep
  ge.Dropship if using R8.
- ge.Dropship lives in its own source set, android-shared/src/dropship/java,
  never in android-shared/src/main/java, so the template's default source
  directories do not put it in a build. Add that directory only to the
  variants that compile Dropship (a beta build) and have the release check
  assert that `Lge/Dropship;` is absent from a production DEX.
- For grants, explicitly set GE_DROPSHIP_GRANTS=1 in Make or define it for
  those translation units on mobile. Otherwise release builds omit grant
  handling. Define DEBUG=1 only for development (build_project.rb does so
  for iOS Debug). NDEBUG takes precedence.

## Environments

Dropship is a staff and tester tool. Public store users must be unaffected,
so the engine enforces one rule: in production Dropship is inert. It makes
no network request, creates no key or state file, ignores pairing links
and never overrides ownership. Protocol::enabled also refuses grants to a
production installation whatever a policy says, and Client refuses to be
constructed for one.

- development: DEBUG=1 without NDEBUG.
- Android beta: the app compiles Dropship only into beta builds and defines
  GE_DROPSHIP_BETA=1 there; the running package must be Tenant::app.
  Production store builds leave Dropship (and INTERNET) out entirely.
- iOS beta: one binary serves TestFlight and the App Store, so the decision
  is made at run time from a StoreKit 2 AppTransaction that StoreKit
  verified, for Tenant::app, with environment sandbox, while the running
  bundle id is also Tenant::app. TestFlight installs qualify. App Review
  also runs in sandbox, so a reviewer's install is beta and stays idle:
  with no pairing link from the staff console it makes no request.
- Anything else, any error and the 10 s decision deadline: production.

The decision is lazy. An install that never receives a Dropship link and
has no earlier state never decides, opens a key or touches the network.
- Disclose the staff-only tool in every submission's review notes per
  Dropship protocol v1 §8.4. Describe one-time staff pairing, signed
  installation-specific expiring Full game and Trial overrides, the
  platform kill switch, unchanged store transactions, and how a reviewer
  can use the sandbox or request access. Record that version and text
  before enabling the platform in the tenant policy.

## App integration

Call ge::dropship::install once after ge::iap::setCatalogue. Supply a compiled
Tenant with the app ID, model, endpoints, preview link prefix, pinned current
and next public keys, notice callback and transport. Installation snapshots
local product IDs and titles from the registered catalogue, before the
store needs to return its listings. For YourWorld2, register base with
title Countries pack and the store SKU com.squz.yourworld.base. No keys
or endpoints are inferred from incoming links.

Register operations with registerOperation(spec, handler). The spec follows
the v1 capabilities schema. Return a state object or throw to reject.
Handlers run on the game thread, inside pump. Only the built-in operation
can write a grant. Pass links to handleLink; it only queues them, and
nothing longer than 512 bytes is Dropship's. On Android, drain
takeIncomingLink() on the game thread: ge.GeActivity queues VIEW intents
(the app declares the scheme's intent filter). Links that handleLink
declines are the app's own.

The client, its transport and all network I/O run on one Dropship thread.
pump only exchanges messages with it: call it every frame on the game
thread to deliver notices, previews, handler calls and entitlement
changes, with false while backgrounded. The thread also follows the
platform's own lifecycle (UIApplication notifications, Android process
importance), so a background transition the game never sees still takes
it offline. While paired it re-reads whole records on stream events; a
failure reconnects after a backoff. Unpaired, it makes no request at all;
unpairing also drops stored grants. A storage failure disables grants and
requires reopening. Treat control as untrusted preview data. It cannot
authorize a purchase.

Transport is an outbound adapter. The tests provide a fake. It returns raw
bytes with the HTTP status and server time (HTTP Date) and must honour the
limits in include/ge/dropship.h: a 15 s total deadline per request, no
redirects, and at most 1 MiB of body. Dropship refuses any URL outside
Tenant::database and Tenant::firestoreDocuments. Every response goes
through one bounded parser (1 MiB, depth 32, no duplicate keys, exactly one
value) and then Transport::decode; anything malformed is a failure, never
a 2xx with an empty record, so a captive-portal page cannot unpair or
erase anything. The client
derives the channel locally from the exact proof submitted in the claim.
Older code-based pairings display PAIR AGAIN and require a new claim.
Do not log URLs or claims.
There is no Firebase client, project configuration or authority in ge.

The adapter must support the channel's acks stream alongside commands,
control and tenant policy. On connection, stream events and each heartbeat,
the client reads commands and acks together. It restores missing or replaced
acknowledgements from its signed decisions while their commands remain on
record. A 401 or 403 marks the slot refused, raises an ACKNOWLEDGEMENT
REFUSED notice and stops repairs across restarts. A changed command JWS
under the same ID reopens the slot and resends the original acknowledgement
without repeating the operation. Other failures retry after reconnect,
once every pending upload has had a turn.

With grant support enabled, install attaches grantFor(id) to ge::iap::owned.
Each query verifies the signed grant again. Both incoming commands and
stored grants require the device's platform in their signed payload.
A missing or invalid grant delegates to the store. The store ledger,
buy, restore, transaction handling and purchase analytics never consult
the override.

Register ge::iap::onEntitlementsChanged on the game thread and re-read
owned("base") there. Read once at startup as well. The listener receives
grant transitions even when a purchase keeps the answer true. Expiry is
reported on the next pump, including while disconnected. Ownership
queries verify against an immutable snapshot the Dropship thread
publishes; they never wait on it. Store purchase and restore buttons must
remain accessible under a Full game grant.

The signed state file belongs exclusively to Dropship. Apple uses a
backup-excluded Application Support directory and random key tag. On iOS a
fresh container loses the tag even when the Keychain survives. Android uses
noBackupFilesDir. Do not sync these files. Until a fresh policy verifies
again, the last confirmation expires at the earlier of maxStaleS or seven
days. A fresh invalid policy disables grants immediately. Revocations
remain in force even after the policy goes stale or the app restarts.

## Verification

make dropship-test (also part of make unit-test and make bullseye) exercises
both release configurations, using temporary in-memory P-256 keys.
test/dropship/vectors.json is the v1 fixture from Dropship commit
76a2dc29a6250b40ee8456d2423007340470dde3 with only the unused keys object
removed via `jq 'del(.keys)'`. Keep test assets out of the app. The test
claim and derived channel emitted in build/dropship/claim.json can be
verified by the Dropship Python reference. A live journey requires the
tenant, rules and authority.
