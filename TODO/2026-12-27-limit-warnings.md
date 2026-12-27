# A node warns well before a limit

Draft 1, accepted by LDC on 2026-12-27. Item (g) of the forge's order. Not built.

## Why

On 2026-12-26 the control store reached its limit and the forge refused pushes. Nothing had
said it was filling: `/health` was ready until the refusal, and no log line carried the
store's size. The same is so of the DATA store, and of a repository whose indexes are no
longer being built.

## What exists (read in Dannan 0.14.2 and Dagda 0.7.0, which 0.1.3 pins)

- `context.readiness().set(check, health, reason, valid_for)`. A degraded node serves and is
  placed as before; `GET /health` answers 200 and names the check, never its reason, as
  the route has no credential.
- `context.status().snapshot()` holds `dagda.control.used` and `.limit`, `dagda.storage.used`
  and `.limit`.
- `node::CountersLog` runs once a minute on injected time. A store's size has no event to
  wait on, so this look, already made, is the place for it.
- `repo::Maintenance` holds the repository's snapshot when a run ends.

## The stores

`node/fill_watch.{h,cpp}`: one watch for each store. It is given a store's used and limit
and answers a health, a reason and, when the level changed, a log line. Pure; no clock.

| Level | Entered at | Left below | Health | Log |
|---|---|---|---|---|
| filling | 75 percent of the limit | 70 | degraded | WARN, once on entering |
| nearly full | 90 percent | 85 | degraded | ERROR, once on entering |

- The gap between entering and leaving keeps a store at the edge from logging each minute.
- The line and the reason give used, limit, percent, and the setting that raises the limit.
- Settings: `storage.warn_percent` (75) and `storage.alarm_percent` (90); 1 to 100, warn
  below alarm, or the node refuses to start and names the setting. Leaving is 5 below.
- Checks: `ilmarinen.control_store`, `ilmarinen.data_store`.
- A limit of 0 or a figure not published is no level at all: it is logged once as not
  known, and never read as empty or full.
- The counters line gains `control used=.. limit=.. data used=.. limit=..`.

Never not_ready: a full store still serves every fetch.

## A repository's packs

0.1.3 has no limit on a repository's packs. What grows dear is the packs outside its
indexes, and in a healthy node the index rule keeps them at 16 or fewer.

- When a run of maintenance ends, or a fetch loads a snapshot, the count of packs outside
  the indexes is known with no extra read. Past `4 x index.packs` (64 by default) the
  repository is behind: WARN once with its id, its packs and the packs outside.
- The check `ilmarinen.indexes` is degraded while any repository is behind, its reason
  giving how many and the worst one. A later look that finds it at or below the rule
  clears it.
- At most 1024 are remembered, as maintenance's own set; past that the count says "at
  least". A restart forgets them, and the next push or fetch finds them again.
- The total is logged with the same line, not judged: with no limit there is nothing for
  it to be near.

## Slow answers from a peer

Dagda 0.7.0 publishes no count of answers to metadata history that ran out of time (2500
ms); it only logs them. Reading our own log for it would be a stopgap. LDC asks Dagda for a
counter on the new line, and it joins the counters line there.

## Limits this design imposes

None on the user. The 1024 bounds memory and only makes a count read "at least".

## Tests, each red first

1. A store at 74 percent is ready; at 75 degraded with one WARN; still one WARN a look
   later; at 72 still degraded; at 69 ready.
2. At 90 percent one ERROR; at 87 still that level; at 84 back to filling.
3. A figure missing, or a limit of 0: no health set, logged once.
4. Bad percentages are refused, the setting named.
5. A simulated node with a small control limit, filled by pushes: `/health` names
   `ilmarinen.control_store` with status 200 while pushes are still taken. This is the test
   of "well before".
6. A repository whose builds fail passes 64 packs outside: WARN once, `ilmarinen.indexes`
   degraded; a build that succeeds clears it.
7. Repository 1025 behind: the count says "at least", and nothing grows.

## Where

In the release that moves to the new Dannan and Dagda line, with items b, c and d.
