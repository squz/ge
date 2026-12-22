# Dropship v1

Compile this optional client in the app target so mobile prebuilds shared by
multiple games never choose a tenant or enable production grants.

- On macOS, set GE_DROPSHIP=1 before including Module.mk.
- On iOS and Android, compile src/dropship/{api,client,operations,protocol}.cpp
  and the platform file (apple.mm with ARC and Security, or android.cpp with
  SDL and the ge.Dropship Java class from android-shared). Use C++20 and
  include ge/include and ge/vendor/include. Keep ge.Dropship if using R8.
- For production grants, explicitly set GE_DROPSHIP_GRANTS=1 in Make or
  define it for those translation units on mobile. Otherwise release builds
  omit grant handling. Define DEBUG=1 only for development. NDEBUG takes
  precedence. Android beta flavours define GE_DROPSHIP_BETA=1. On iOS the
  sandbox receipt indicates beta.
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
Only the built-in operation can write a grant. Pass links to handleLink. On Android, drain takeIncomingLink() on the game
thread: ge.GeActivity queues VIEW intents (the app declares the scheme's
intent filter). Links that handleLink declines are the app's own.
Call pump on the game thread after registration, regularly in the foreground
and once with false when backgrounding. It re-reads whole records on stream
events. A failed request raises an exception and schedules reconnect on a
later pump. A storage failure disables grants and requires reopening.
Treat control as untrusted preview data. It cannot authorize a purchase.

Transport is an outbound adapter. The tests provide a fake. The adapter must
supply fresh records, decoded Firestore fields, HTTP status and server
time in Unix ms (resolved status timestamp or HTTP Date). The client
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
reported on the next pump, including while disconnected. Continue pumping
on a timer when rendering is idle. Store purchase and restore buttons must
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
