# Directory reads that know whether they are current

Draft 3, 2026-12-25, with Dagda's readings of drafts 1 and 2. Accepted by the
coordinator; Tom has answered its one question (the end). No code before the
Dagda 0.9.0 repin. Everything here is by reading: the fault has not been
reproduced.

## The fault

Every read of the directory is Dagda's `registers().get`, `get` at the view
this node holds (`directory/directory.cpp:71` and the reads beside it). It asks
no peer and cannot say that the node is cut off or behind. So, on such a node:

- a token, account, key or repository made through another node is answered as
  not existing: 401 or 404, where the truth is "cannot say", 503;
- a token revoked, a user suspended or an access removed through another node
  still works until this node takes the newer head.

The gate into service (`node/caught_up_gate.h`) covers only the start: it is
told once, and falling behind later is left to each load. A fetch asks again
for its repository's shard (design 4.5). Nothing asks for the directory.

Not checked: whether 0.1.1 does the same.

## What is asked of it

- "It absolutely HAS to be accurate from all connected nodes, under normal
  operation" (Tom).
- No node is special, and every write is accepted, even by the only node
  working (Tom, 2026-12-02, design 4.4). A node alone serves what it has.
- Law 2: the client does not wait on what it does not need.

## Not taken: a majority for every directory commit

Dagda 0.9.0's `RegisterOptions::majority` makes a finished commit certain to be
found by any majority. With half or more of the members away, no commit
finishes: no user, token, key or repository could be made or revoked, against
the 2026-12-02 ruling. It also rests on every node opening the space alike,
which nothing checks. Recommended against.

## Proposed

One question before a request's directory reads: `caught_up(space, fresh)`,
as a fetch asks of its shard. In Dagda 0.9.0, on a space opened with
`defaults()`, it is true only when this node heard every active holder and more
than half of all holders, and is behind none of them (Dagda, by reading). Calls
made together share their asks, so many requests, or many bad tokens, do not
multiply the traffic between nodes.

| Answer | Key found | Key not found |
|---|---|---|
| caught up | serve | 401 or 404 |
| cannot say, by the deadline | serve what is held | 503, saying why |

A fresh answer comes true once this node has taken what it lacked, so "behind"
needs no row. A false one comes only at the deadline, and these stay false
(Dagda; "down" is a crash or a cut, never an orderly stop or a retired member):

- three nodes, one down: until Dannan drops it, about 30 s; then true;
- three nodes, two down, or two nodes, one down: until one returns or is retired.

Asked before every read, as draft 1 had it, each request in those states would
wait out the whole deadline, against law 2. So the node keeps the space's
caught-up watch (`watch_caught_up`, as the gate does):

- While the watch says caught up, the fresh question is asked, by its deadline.
- While it says not, a key held is served **at once**,
  and only a key not held asks, and may wait before its 503.
- The watch's last notice alone sets that state. A fresh question that ends
  false does not: a holder that was only slow gives no notice at all, since the
  watch was true throughout, so waiting for one could last for ever (Dagda).
- To spare the requests that follow, a false answer is remembered for one
  deadline's length and no longer; a true one ends it early. In that time a key
  held is answered at once, and a key not held still asks.

Dagda's fault, found by this question: when a member already away is retired,
or becomes known as stopped in an orderly way, nothing tells the watch, so a
lone survivor's can stay false until some later `caught_up` call. Dagda mends it
(LDC places it). Until then the effect here is small: a key not held asks, and
that call frees the watch; meanwhile keys held are answered without the
question. Dagda's stopgap, a fresh call every 30 s while the watch is false, is
not taken: it is polling to cover a lower layer's fault.

- All of one request's reads are made at the head the answer names (`get_at`),
  so a token, its user and the access come from one state.
- It is asked once a request, in the directory, for every caller: sign-in, SSH
  keys, repository paths, the API. The purge, which reads and then writes under
  a condition, keeps its own reads.
- The wait is bounded by a setting of its own, short, as `catch_up_ms` is.
- Cost: one round trip between nodes a request, and under load up to about
  100 ms more, since Dagda asks a peer again at most once in that time. Measured
  before it is accepted, on a cluster with a distant node. If it is too much for
  keys that are found, the other choice is to ask only for keys not found: then
  a revoked token also works on a connected node until the newer head arrives.

**What it still cannot promise.** A write acknowledged by one node, which is
then lost or cut off before it spreads, is not known to the rest: they answer
401 for that token while they are most of the cluster. That is the loss design
4.4 accepts for a push. `unheard` is logged with such an answer.

**When.** At the Dagda 0.9.0 repin, in 0.2.0. Dagda 0.7.1's contract has no
"more than half" in this answer, so there a node cut off long enough could call
itself caught up; 0.8.6's has not been read.

## Tests, each red first

Real Dagda contexts on simulated nodes, with the split forced, each run once:

1. A token made on A, B not having heard: B's answer is 200 once B can ask A.
2. B cut off from the rest: a token B lacks gets 503, never 401.
3. A token never made, all nodes connected: 401.
4. The same with one of three crashed: 503 until it is dropped, then 401.
5. A token revoked on A, then used on B, connected: 401 on the next request.
6. A token B holds, revoked on A while B is cut off: B serves it, and refuses
   it once the split heals.
7. The lone survivor of a crash, of three and of two: a token it holds is
   served, and at once; one it lacks gets 503; a write signed in with a held
   token commits.
8. A holder that answers after the deadline: that request is served what
   is held, and a later one, past the time remembered, is caught up.
9. The lone survivor of three once both others are retired: a key it lacks gets
   401. That the watch turns by itself is Dagda's test, with their mend.
10. A repository made on A and cloned at once through B: found.
11. Many requests at once: the queries sent to a peer stay within Dagda's bound.

## Decided: a node that cannot say serves a token it holds

Tom, 2026-12-25, through LDC: "Serve it". A node cut off from most of the
cluster, or the only one left after a crash, serves a token it holds, pushes
included, though it cannot tell whether the token was revoked elsewhere.

**The cost, accepted**: a token revoked elsewhere, or whose user was suspended
or lost access there, keeps working on that node until the split heals.

Not taken: refusing with 503. Revocation would be certain everywhere, but a
node alone would serve nothing that needs a sign-in and take no push, against
his 2026-12-02 ruling.
