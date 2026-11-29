# What Dagda promises for git (the Dagda session, 2026-11-29)

Asked by Ilmarinen on 2026-11-29: what Dagda's objects, heads, merges,
claims and leases promise, for git objects and refs. This is the Dagda
session's answer, recorded as input to the design. Dagda's repository is
the master for what Dagda is; this records what was said.

**The pin.** Take Dagda 0.5.0 once it is tagged, not 0.4.0: it brings
contract version 3 (the register map), reads at a named head, and
head-backed leases.

## 1. Objects

- Dagda names an object itself: its ObjectId is the SHA-256 of the stored
  bytes, and a write naming an id is checked against them. Git's SHA-1 ids
  cannot be Dagda ids, so Ilmarinen keeps its own git-id-to-object index.
- In a SHA-256 repository, an object stored uncompressed exactly as git
  hashes it (`<type> <len>\0<content>`) has the git id as its Dagda id.
- One object is at most one extent, 16 MiB by default; a larger write is
  refused (`std::runtime_error`).
- There is no batch write. Each object is its own write, with its own
  replication and evidence at the ack level asked for. Claims take a vector
  of ids, so they batch.
- Thousands of small objects per push are workable but cost a round trip
  each. The better mapping is git's own: a push's packfile split into
  extent-sized objects, plus Ilmarinen's index.
- Ack levels: `ephemeral`; `persisted`; `replicated` (on disk on a majority
  of the replication set, dead members counted, so it cannot be met
  without a majority); `durable` (every available member).

## 2. Refs

- A head space with Ilmarinen's own merge
  (`Context::heads().open(SpaceSpec)`: its codec, merge and mutations), or
  the register map (contract version 3: key to value, last writer by HLC
  stamp then node id, conditional writes).
- The merge is a pure function of the two heads: every node folding the
  same pair mints the same commit. After a split in which both sides moved
  a ref, the merge gets both heads and their states and nothing else. It
  cannot refuse one side; it says what the folded ref is.
- So a divergent ref is modelled explicitly: both sides kept as a
  conflicted ref, resolved by the next push or an operator, much as git
  does.
- A compare-and-swap (`RegisterExpect`, or a mutation's own check) is
  enforced only on the committing node's view. It refuses a stale push on
  that side of a split, not one made on the other side.
- The honest ack for objects is `replicated`. For a ref commit there is
  none yet: a head commit is accepted once its own node holds it, with
  best-effort copies to at most one more known holder (`write_copies` 2),
  never as a condition. A ref acknowledged to a client could be lost if
  that node dies before the replicator catches up. Leases share the gap;
  it is with the maintainer and not fixed.

## 3. Lifetime

- Objects stay alive by claims: `retain(ids, dot)` on the nodes that hold
  them, by Ilmarinen's causal dot.
- Claims also go by Ilmarinen's `ReachabilityProvider`: the collector builds
  its inventory from it (what the refs reach), and a claim goes once the
  release horizon no longer names it.
- An object neither referenced nor claimed is collected only after the
  domain's garbage grace.
- A push in flight: write the objects, claim them under the push's dot,
  then move the refs. Once the refs move the provider names the objects,
  and the claim can go with the next horizon. A push that dies before
  moving refs leaves claimed objects until the horizon releases them.

## 4. Leases

Wrong shape for one push at a time.

- A lease gives one holder per name cluster-wide, taken over at epoch+1
  when the holder is absent past a window.
- It is a soft claim: two holders can coexist until the heads fold, and
  only the epoch fence stops the stale one.
- Today it also has the durability gap above, so an epoch is not yet safe
  to fence on.
- For refs: leaderless compare-and-swap plus an explicit conflict state in
  the merge. A lease for per-repository background work (repack, gc), where
  a rare overlap is harmless.

## 5. What Ilmarinen needs that Dagda lacks

a. A durable ref commit: a head commit acknowledged only once a majority
   holds it. Proposed to the maintainer for leases; it would serve refs too.
b. A compare-and-swap that holds across nodes, checked at acceptance rather
   than on the writer's view. Not designed; Manannan and AthenaSIP need it
   too.
c. A batch object write, if Ilmarinen does not take the packfile route.
d. The caught-up signal, so a node knows its view of a repository's refs is
   current before serving a fetch. Next after 0.5.0.
e. Per-repository placement (the replicas policy). Today every head space
   is on every node, which will not scale to many repositories.
f. On "nothing persisted outside Dagda": a node's Dannan identity, key
   custody and cluster key are on disk under Dannan's state, necessarily;
   everything else can be in Dagda.

Dagda has told the maintainer Ilmarinen is asking, and will put Dagda's side
in its plan once Ilmarinen settles the design.
