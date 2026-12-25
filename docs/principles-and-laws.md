# Ilmarinen principles and laws

These principles and laws govern every part of Ilmarinen: `ilmarinend`, its
REST API and the administration frontend. They define the conceptual
boundary of the product and the priority contract every component must
preserve. They are constraints on design and implementation, not
performance aspirations.

The four scheduling laws and five self-healing disciplines keep the numbers
and order every project in the Tir stack cites them by, so "law 2" or
"discipline 5" means the same thing in Ilmarinen as in Dannan or Dagda. Each
change that touches scheduling, admission, priority, retry or recovery says
which law it serves and which discipline it follows.

## The principle behind the laws

Ilmarinen is built for the people who use it and run it. A developer
cloning, fetching or pushing, and an operator administering the cluster,
come before Ilmarinen's own work: repack, garbage collection, replication
catching up and webhook retries give way to them, and are nonetheless never
left undone. An answer a client is given is never a guess about what the
cluster holds.

It is built to an elite standard of engineering practice. It recovers by
itself from a node lost, a push cut off or a split healed, without an
operator's hand. It proves what it claims: compatibility with the standard
git client is shown by the real `git` run against a cluster, and a push is
acknowledged only once it is durable. It is bounded in every resource and
every wait: every parser of what a client sends, every queue, cache and
buffer, and every deadline.

The laws and disciplines below are how that principle is kept.

## Conceptual principles

### Ilmarinen is a git server

Ilmarinen is a distributed git server: it holds repositories and serves
them to the standard git client, with the users, organisations, keys,
tokens, access and webhooks that hosting needs. It is not a code review
platform, an issue tracker, a CI system or a general-purpose file store. A
feature outside hosting is added only by the owner's decision, never because
a neighbouring product has it.

### Authority and presentation remain separate

The cluster owns repository truth: which objects exist, where each ref
points, who may read and write, and how durable every acknowledged push is.
The git client and the administration frontend own presentation: what a
person sees, asks for and decides.

**The server serves facts; the client negotiates.** The server states what
refs a repository has, what it can send and what it will accept. What to
fetch, how deep and with which filter is the client's choice, made in git's
own negotiation. The server answers what was asked; it does not decide on
the client's behalf, and it never advertises a capability it cannot keep.

The administration frontend's model mirrors the REST API. It must not infer
cluster truth, invent a parallel model, or treat a cached page as
authority.

### Control, data and cache are distinct

Ilmarinen separates control (membership, health, readiness, configuration,
the refs and directory records in Dagda's head spaces), immutable object
DATA (packs and their indexes in Dagda's object store) and optional,
non-authoritative CACHE (decoded indexes, recently read objects). Every
component preserves this distinction in its own behaviour:

- control and status operations remain responsive independently of pack
  transfer, repack and garbage collection;
- object DATA is read from Dagda's objects, by the ids the repository's
  record names;
- cached state is an optimisation, never proof of what a ref points at or
  of what a client may do.

### A transfer has one owner

A clone, fetch or push is one session, owned by the connection that
carries it. The session owns its negotiation state, its pack stream and
its claims on objects; nothing else creates, replaces or abandons them. When
the client goes, the session ends and releases what it held, within a
deadline. A push's objects stay claimed only until its refs move or the
claims' horizon releases them.

A newer request supersedes obsolete work: a cancelled fetch stops building
its pack, and a client that disconnects mid-push leaves nothing half-applied
to its refs.

### Work is bounded and event-driven

Demand, resource availability, completion, queue transitions and pressure
thresholds wake work through events. Polling, artificial quiet periods and
unbounded hidden work are not substitutes for explicit ownership and bounded
state transitions.

Retries, buffering, recovery, queues and caches must be bounded. Failure and
degraded states must be visible and actionable rather than becoming
indefinite waiting.

### Compatibility is explicit

Compatibility with the standard git client is defined by named gates, run
against the real `git`, not assumed. Every protocol version, capability and
object format Ilmarinen advertises is one it serves completely; a fallback
for an older client is deliberate and tested, and must not silently weaken a
guarantee, an access check or the priority contract.

## The classes of work

- **Control** is health, membership, readiness, configuration and
  directory coordination, status, cancellation and shutdown, and the bounded
  control work needed to admit a client's request. It must stay answerable
  whatever else is happening, because it is how the cluster, the load
  balancer and the operator find out anything at all.
- **A client** is a person or program using the system right now: fetching
  or pushing, or using the REST API and the frontend. Fetch and push are
  the point of the system and are equals: neither yields to the other. A
  fetch is its ref advertisement, its negotiation and its pack as it streams
  out; a push is its ref advertisement, its pack as it streams in, the
  checks of that pack, the writing of its objects, the moving of its refs
  and its report. The bytes of a pack are client work for as long as they
  flow in either direction, so a client whose clone is still draining, or
  whose push is still being made durable, is a client present.
- **A loader** is durable work somebody asked for that must finish but need
  not finish first: delivering a push's webhooks, and importing or
  mirroring a repository from elsewhere.
- **Speculative** work, the background work of law 2, is everything nobody
  is waiting for: repack, the building of multi-pack and reachability
  indexes, the purge of deleted repositories, garbage collection,
  diagnostics. Nobody waits for it, but it must happen: none of it is
  switched off or starved because the node is busy (law 2). A repository
  whose packs have passed the bound for a repack, one whose indexes are
  behind its packs, a deleted one whose records still stand, and garbage
  nothing names are all owed progress (law 4): reads slow with every pack
  left unfolded, and a disk fills with what nobody can read.

Work has exactly one class, and every part of Ilmarinen that admits, paces,
schedules or measures work reads that one class from Dannan's work classes.
None keeps its own notion of which work is which.

A request's class is the class of answering it; the work it starts has its
own. A push is client work from its first byte to its report, and the
webhooks it sets off are loader work; a request to repack a repository is
answered as client work and run as speculative work.

What work may wait on is said beside its class: by default control may wait
on its own state device and locks, never the DATA device or the network, and
every other class on anything; work may allow itself less, never more.

## Scheduling laws

1. **Thou Shalt Not Make Control Wait.** Cluster membership, health,
   readiness, configuration, cancellation, shutdown and the bounded control
   work needed to admit a client's request must never queue behind or execute
   inline with bulk data work. Control has independently reserved admission
   and execution capacity which lower classes never occupy. Shared physical
   capacity may be used work-conservingly only while an independent control
   submission credit and a bounded completion path remain available.
   Control's reservation is a floor, not a share of the clients': it is set
   aside first, and client priority operates within what remains. A node that
   serves clones perfectly while failing to answer its health check has
   broken this law, and its load balancer and its peers will both take it
   for dead.
2. **Thou Shalt Not Make The Client Wait. And no client may be allowed to
   make another client wait.** Fetch and push, with the control work
   required to serve them, have priority over everything but control, to a
   point, and equal priority with each other: a fetch never waits for a push
   because it is a push, nor a push for a fetch. Maintenance and background
   work must happen: a share of the node's CPU, bandwidth, memory and time is
   always reserved for it, an idle node gives it all of them, and its share
   rises as its backlog grows, up to a bound, whatever the client is doing.
   The loader has a reserved share of its own. Within what is left the client
   comes first, and loader and background work may cost a client no more than
   their shares. The shares are options with documented defaults, not part of
   the law; none of them may be zero. The second clause is not a footnote:
   protecting clients as a class against
   loader and speculative work is only half of the law. One client must not
   be able to consume a shared resource to the point where another cannot
   start, whether it is fetching or pushing, so every per-client resource
   needs a bound per account, a bound per address for clients with no
   account, and a component-wide one.
3. **Thou Shalt Not Make The Loader Wait, Unless It Would Make A Client
   Wait.** In the absence of client contention, webhook delivery and
   imports must use the available storage, network, CPU and replication
   capacity. They may be paced for hard capacity, durability, bounded
   memory, fairness or genuine downstream throughput limits, but not by an
   artificial quiet period or the mere existence of other loader work. Its
   second clause makes it subordinate to law 2: loader work yields to a
   client rather than negotiating with one, down to its reserved share and no
   further.
4. **Thou Shalt Not Shoot Thyself In The Foot.** No operation, code path or
   subsystem may leave a node, a repository or the cluster in a state it
   cannot recover from on its own. It is different in kind from the three
   above: laws 1-3 decide who goes first, this one decides what may not be
   done **at any priority**. It is a veto over all three and where it
   conflicts it wins, because a component that has destroyed itself serves no
   client.

   "Non-recoverable" is deliberately broad, and means any of these:

   - it needs physical access to fix, which on a remote node means an outage
     lasting until somebody travels;
   - it needs manual state surgery, or an operator who knows an undocumented
     incantation;
   - it loses data that was already acknowledged, a push above all;
   - it cannot be stopped or restarted cleanly, so the ordinary remedy is
     unavailable;
   - it degrades without bound and offers no path back - a loop that will not
     finish, a queue that will not drain, a budget that cannot admit one item.

   The last is the easiest to ship by accident and the hardest to see, because
   the component stays up and reports itself healthy the whole time.

   Its test: *if this goes wrong on the node furthest away, does it come back
   without me?* If the honest answer is no, it does not ship in that form.

These laws define priority, not polling. Client demand, resource
availability, durability completion, queue transitions and pressure
thresholds must wake or pace work through events.

They also define priority, not exclusion. The strict order is:

```text
control > client >> loader > speculative
```

Capacity is work-conserving where safe, but a lower class may have only a
bounded amount of non-pre-emptible work outstanding when a higher class
arrives. The loader's share and the background share must each prove
continued progress under sustained fetching and pushing, for every kind of
work in the class: repack, index building, purge and garbage collection
alike. A gate that waits for the node to be quiet breaks this.

## Self-healing disciplines

Law 4 comes with five disciplines governing how a component behaves when
something is wrong. They exist because a system whose failures do not fail
loudly produces outages that are only visible one at a time, each hiding the
next. They are cited by number like the laws.

1. **Re-derive, don't assert.** A check that fails against recorded evidence
   probes the ground truth and re-stamps the evidence. It never retries the
   stale assertion, and bookkeeping that could be cheaply re-derived is never
   trusted over the truth it records.
2. **One work-item policy.** Every retried unit of work has backoff, a failure
   budget, a parked state that is visible, and an operator action. No loop
   retries at a fixed interval, and no wait on another component lacks a
   deadline. "Not yet" must never silently become "forever".
3. **Recover by resolving.** Recovery paths do not throw on an inconsistency
   that has a deterministic resolution: they resolve it, log one line, record
   the outcome so the next start does not see it again, and count it. Only a
   genuinely fatal condition may refuse to start: for recovery, that is key
   mismatch or header corruption. A configuration the node cannot work with
   is a separate matter, refused at startup for the operator to correct. A
   component that stays up with a counter to read beats one that exits
   correctly.
4. **Compact history out of the hot path.** The size of live state is a
   function of what is live, not of its history. Retirement history and
   resolved conflicts belong in separately compacted structures, so that
   read, merge, replay and transfer cost scales with the repositories rather
   than with their past. (This one bites hardest in the shard spaces'
   records: delivered webhooks and resolved conflicted refs leave them.)
5. **A bound smaller than one unit of its own work is not a bound.** A cache
   whose eviction policy can evict everything a running operation needs to
   make progress converts a linear operation into a quadratic one, silently.
   The same holds for any budget: if it cannot admit one item, it does not
   degrade gracefully, it fails superlinearly and without a log line. Prefer a
   bound derived from the observed unit size over a byte count chosen when the
   unit was smaller, make a budget that cannot admit one item a visible error
   at startup, and count pinned or exempt entries against the budget rather
   than reporting a capacity the caller cannot actually use. (A pack index
   cache holds at least one whole index; a pack being built for a clone is
   streamed, never held whole.)

## Non-bypassable end-to-end invariant

Classification at the transport, API or frontend boundary is necessary but
insufficient. Priority must accompany a request through every resource it
can wait for or occupy:

```text
client intent -> transport (HTTP, SSH) -> server admission
              -> executor -> lock -> buffer/byte credit -> CPU work
              -> Dagda read or write -> replication -> pack stream
```

No function called from bounded work may hide an unbounded subordinate
operation. A lower-priority operation may not hold a shared lock, executor
slot, buffer reservation, network allowance or object claim while waiting for
slow work if doing so can block control or client progress.

Priority inversion is a correctness failure, not merely a poor benchmark.
Bookkeeping, webhooks, diagnostics, repack and garbage collection must not
delay a ref advertisement, a negotiation, a pack in flight in either
direction, or a push's report.

These are software scheduling invariants, not a promise that failed hardware
or an unavailable peer has zero latency. When a required resource is
unavailable, the higher class must complete from already-published state
where its contract permits or fail/degrade within an explicit boundary. It
must never wait indefinitely while lower-priority work continues against the
same resource.

## Review gates

Any material change is reviewed against these questions, beside the gates in
`CONTRIBUTING.md`.

- Can control, cancellation, shutdown or error recovery become queued behind
  pack transfer, repack, webhooks, diagnostics or speculative work? (Law 1.)
- Can a fetch or a push wait for unrelated bookkeeping, caching, webhooks,
  repack or another client's work? Does either yield to the other? (Law 2.)
- Is webhook delivery or an import held back by anything other than a
  client or a genuine hard limit? (Law 3.)
- Can any loader or background work be switched off, given a zero share or
  starved because the node is busy? Does an idle node give background work
  everything, and does its share rise with its backlog? (Laws 2 and 4.)
- If this goes wrong where nobody can reach it, does it come back on its own?
  Can an acknowledged push be lost? (Law 4.)
- Is any retry, queue, buffer, cache, recovery loop or in-flight session
  unbounded, or bounded below one unit of its own work? (Disciplines 2 and
  5.)
- Is polling being introduced where an event or owned state transition
  exists?
- Is cached or local state being mistaken for repository truth or for
  permission?
- Does a compatibility path silently change a guarantee, an access check or
  the priority contract?

If any answer is uncertain, add characterization or regression coverage
before changing the mechanism.
