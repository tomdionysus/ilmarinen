# Ilmarinen on the new cluster model

2026-12-26, draft 1, not yet reviewed. The model is Dannan's cluster
design, draft 4g (sha256 6cbc000e9ca8b9b6...), and its record,
`2026-12-25-cluster-model.md` in Dannan's TODO, which wins where they differ.
Section numbers below are the design's. This takes the place of
`2026-12-25-cluster-merge.md` (never committed): clusters never merge (R24),
and what remains is one cluster's late returns and former members.

## What is kept where

One fixed domain, `ilmarinen`, named in the record that first shows a member
running it (4.1) and never ended. Deleting a repository is a merged delete
inside it.

| Data | Kind | Why |
|---|---|---|
| Repository shards (`ilmarinen.repos.<K>.<n>`): refs, packs, LFS entries | merged, our keep-both rule | a push is merged, `--atomic` too; a branch moved on both sides is kept both ways and reported (R19) |
| Directory: users, organisations, repositories, members, access, tokens, keys | merged | accepted by any node, alone included |
| Who holds a user's, organisation's or repository's name | decided, one key each | the first decided keeps it, the loser stands under a marked name (R12, R16) |
| Administrator role | merged, one grant a key, written once and then only as ended | removal is final (Tom, 2026-12-26); a new grant is a new id ("administrators", below) |
| Suspension of a user | merged | a cut-off node must be able to suspend |
| Maintenance lease (`repo/<id>/maint`) | decided register, longest term named | leases live on an agreed register (3.4) |
| LFS locks (not built) | decided | R22 |
| Issue and pull request numbers (not built) | decided, "accept now, number when decided" | R14 |

Making a thing with a name: the record, with its random identity, is written
merged at once; the name is then claimed by a set-if-absent on one key
("Names", below). Until that is decided the answer carries `name_unconfirmed`. No change of ours spans
several decided keys, so nothing here waits on 4.7's several-keys rule.

Object classes, all named at the domain's birth, since the set is fixed there:
`control` (shard trees), `data` (pack pieces, LFS objects), `index` (pack
indexes). `index` would replace the one-way move of
`2026-12-24-pack-indexes.md`; to be designed. Pieces and the records naming
them stay in the one domain, since collection does not cross domains.

## Our calls, by kind of condition (3.4)

- A push's old value, and "this name is free as far as this node knows": the
  node's own guard, part of a merged write.
- `If-Match` with a real tag in our REST API (`2026-11-29-design.md`, planned,
  no code): decided. `If-Match: *`: own guard. Merged objects take `If-Held`.
- A create retried with the same identity makes one thing (R20); not checked
  in the code today.

## Reading an object: four answers

| Answer | Fetch and LFS | Maintenance and refill |
|---|---|---|
| found | serve | go on |
| `copies_unreachable` | 503, Retry-After | stop, try again when a peer is heard |
| not found | serve the other packs, name the missing one | mark missing, keep the record |
| `named_and_gone` | as not found | as not found; told once |

**A lost piece.** A pack whose index is read but one of whose pieces is lost
for good ends what needs it as damage naming the pack, in a fetch, a push and
the API alike (`repo/serve.cpp`): "try again" would never come true. A piece
out of reach stays 503.

**A lost pack, as it is built.** Today any pack's own index that cannot be
read fails the whole load (`repo/snapshot.cpp`, `Loader::loaded`).
- An index answered not found or gone makes its pack *lost*: it is left out of
  the snapshot's packs and listed beside them, with why. Any other failure
  (out of reach, unfinished, a wrong kind or format) still fails the load.
- A multi-pack index that names a lost pack is not used in that load: it names
  each object once, in one pack, so an object also held by a present pack it
  covers would be missed. The present packs' own indexes are searched.
- A reachability index over a lost pack is unusable, as over any pack absent.
- An answer that ends for want of an object names the lost packs. The git
  service does this in one place, `stream`; push and the API do it for theirs.
- Three answers would be wrong rather than short, and are checked for: a push
  over history in a lost pack is reported "non-fast-forward", "bad ref" or
  "missing necessary objects" (`repo/push_command.cpp`, `check_commands`,
  `advance`), and a README there "damaged" (`api/service.cpp`, `find_readme`).
  With a pack lost, the push's report names it in place of those reasons, and
  the README is 503, naming it.
- The wordings, a pack named by its id, at most three and then "and N more":
  "missing necessary objects: the repository has lost pack <id>"; "the
  fast-forward check needs a commit not held: the repository has lost pack
  <id>"; an unpack refused for want of a base or an object ends "; the
  repository has lost pack <id>". With no pack lost, git's own words stand.
- Where push says it (`repo/push.cpp`): `check` runs on the blocking executor
  and turns `ReceivedPack::check`'s "missing necessary objects" into the
  unpack reason (`off_thread`); the other two reasons are `PushCommand`'s, made
  in `run_command`. Checks that cannot finish are already 503 there.
- A push that brings a lost pack again is taken: `run_command` drops the new
  pack only when it is among the packs present, so its index and pieces are
  stored again and its record is added again. A test shows the shard takes a
  record it already has.
- Maintenance keeps the lost pack's record: a repack removes only the packs it
  read. The indexes are made over the present packs, and again if it returns.
- While packs are lost, an object not there is logged as that, not counted as
  damage: it may be in one of them, and the lost packs are in the message. With
  none lost, a missing object is damage as before.
- A pack whose index is there and whose piece is lost is the other half: found
  only when the piece is read, and told by that read's answer.

A retired node may bring a pack back, so its record is never dropped for this.

## Faults in our own code to fix with it (found by reading, none reproduced)

1. An unfinished push is answered 500 without Retry-After (`repo/push.cpp:322`,
   `:349`; `http/git_service.cpp:498`): 503.
2. The git client is told "held by no node" where nodes were only out of reach
   (`repo/pack_store.cpp:122`, `:437`).
3. An unreadable multi-pack index is taken as uncovered and rebuilt
   (`repo/snapshot.cpp:213`, `repo/maintenance.cpp:48`): only on not found or
   `named_and_gone`.
4. Maintenance parks after five tries and is not woken when the other side is
   heard (`repo/maintenance_schedule.cpp:227`).
5. Refill's `missing_objects` cannot tell unreachable from gone
   (`repo/refill.cpp:168`).
Also: at most 4096 writers a key (`repo/records.h:79`); repack must refuse when
its `replicated` count is short (`repo/maintenance.cpp:448`).

## Founding and joining

- `ilmarinend init` runs the found act first (4.4), then writes the shard count
  and the first administrator. It takes `already_founded` as done and refuses
  `holds_stores`. It runs first, on one node; the rest join. One configuration
  fits every node: `cluster.bootstrap` goes.
- The start-up gate (`node/caught_up_gate.h`, `node/await_shards.h`) gives way
  to the set states, but not to `caught_up` alone. That one holds only while
  more than half the set is reached, this node counted (draft 4g), so a node alone
  or cut off would never be ready. A space counts once it has `arrived` and is
  behind no holder this node reaches, however few they are, as the gate counts
  today: draft 4g's `not_behind`, told apart from `caught_up` at our asking,
  with `holders_reached` to tell a lone node. Until it is served, `GateHeads` stays the port and the gate stays as it is.
- A former member's hand-over is answered explicitly, an empty one too, or its
  copies are never collected. Late data is judged item by item; what cannot be
  settled goes to an operator.

## The live cluster's move

One announced whole-cluster stop, with Tom's yes: clients kept off, every node
stopped, a copy of every store taken, the new build installed, all started
waiting, found-over (4.9) run once naming the nodes, every space's kind and
merge rule and every class; checked; clients let back. Until clients are let
back the old build and the copies are the way back. The first client write is
the point of no return. Proved on a copy of live state first.

## Ports

Written, none compiled: the found act (`node/found_act.h`); an index read with
its answer (`repo/control_reads.h`); pack objects (`repo/pack_objects.h`);
maintenance leases and a term's keeping (`repo/work_leases.h`,
`repo/term_leases.h`); one decided key and name claims over it
(`directory/decided_keys.h`, `directory/name_claims.h`). Today's Dagda can only
say "out of reach", never "not found" or "gone", so fault 3's mend ships only
with G3.

To come: the hand-over of a shard, which waits on the gap below; node and set
states (`not_behind`, `holders_reached`). The adapters are written when
Dannan's and Dagda's calls exist.

### Opening (`node/await_opening.h`; written, not yet compiled)

`AwaitOpening` asks for a space until it opens: again on a change it is told of,
never on a timer, one ask at a time. An ask whose end was not learnt is repeated
once at once, then left to the next change. The ask is a function, not an
interface: the served call is its one implementation. The adapter answers
`not_yet` for `no_entry`, `no_majority`, `domain_not_decided` and
`not_founded`, `unsettled` for `not_known_decided`, and `refused` for
`domain_ended` and `options_differ`. 6 tests.

### The directory's hand-over (`directory/late_records.h`; written, not yet compiled)

`take_over` pages a batch through the port `LateBatch`: a record never seen is
kept as written, one seen and removed stays removed, one that cannot be told
leaves the batch unanswered for an operator. The batch is answered only when
all of it was dealt with, an empty one too. 8 tests.

The name of every user and repository brought is owed a settlement again: it was
settled in the founding left, so nothing else would have it decided in this one.
That holds for a record found already held too, or a node stopping between the
keeping and the owing would leave the name undecided for good.

**Not to be wired before the callers use the role's own register below**: `admin` is
in the merged user record, so a brought user kept as written could be made an
administrator, and nothing handed over grants a role (4.9).

### Administrators (calls on `Directory`; written, not yet compiled)

Administrators live in a merged space, and taking one away is final: a removal
beats any later edit of that id for good, and adding the person again makes a
new id (Tom, 2026-12-26). The class written first keeps them as decided keys; it
was never compiled or wired, and goes.

The id is a grant's: each giving of the role writes one merged register,
`administrator/<user id>/<grant id>`, the grant id random. A user is an
administrator while any grant of theirs stands. Taking the role away writes
every grant this node holds as ended. A grant is written as standing once, on
condition that its key is absent, and after that only as ended, so no later
write brings it back; ended is a value, not a removal, so this does not lean on
how long the store keeps a removal's marker. A grant made on the other side of a
split, not heard of when the role was taken away, has another id and stands: it
is a new giving, and shows in the list.

Not a flag in the user record: there, a later write of the user's other details
on a cut-off node would bring back a role taken away on the other side. Giving
and taking away need no majority, and whether a user is one is read from what
this node holds, so a node cut off may hold to a role taken away until it hears.
What it cannot read makes nobody an administrator.

`User` loses `admin` when the callers move, which no longer waits on decided
keys: the user record's codec, sign-in and access (`auth/authenticate.cpp`,
`access/access.cpp`), the API's user calls (`api/service.cpp`, `api/model.cpp`)
and `init`'s first administrator (`node/init.cpp`). At the found-over, each
administrator there is gets a grant before the first request is served. The
hand-over leaves every brought `administrator/` key out, and logs it. Suspension
stays in the merged record.

Seeding (entries 128 and 132): any administrators' record of an older form stops
the seed; those administrators are carried over instead, once, by the node that
ran the founding act. What a node's settings name is never let in where this
node's copy shows it removed ("Removal stops it", Tom, 2026-12-26).

### Names (`directory/name_claims.h`; written, not yet compiled)

- The record is written first, merged. Its name is then claimed on one decided
  key whose value is the claimant's identity, so a claim made again is the same
  claim, and one whose answer was lost is settled by a strict read.
- A claim answers `held`, `taken` (by whom) or `unconfirmed`. No majority is
  `unconfirmed`, never a refusal. A rename claims the new name before it lets
  the old one go.
- The directory's merged name registers stay, in the same commit as the
  record: they are the node's own guard ("free as far as this node knows",
  refused at once) and how a path is found before its name is decided. Where
  the decided key has a value, that value wins; `holds_name` follows it.
- What is owed is stored: each commit that makes, renames or deletes a named
  thing also writes `name-owed/<name key>/<identity>`. Settling one entry is
  one rule: if the thing's record still has that name, claim it; otherwise
  release it. The entry is then removed, on condition that it is as it was
  read; if it is not, it is settled again. So a node that stops between the
  two steps loses nothing.
- Entries are settled by the call that wrote them, before it answers; and by
  any node at its start and when it gains `may_decide`. Doing one twice is
  harmless. No timer, and no walk of every record.
- A rename settles its new name first, and the old one only once the new one
  is held.
- `taken`, found by the call itself, before anything was answered: the call
  takes its own change back and answers a conflict, as today. The loser is
  kept under a marked name only when it had already been acknowledged as
  `name_unconfirmed`. If the taking back fails, it is kept and marked too.
- `taken` by a thing whose record here has another name is a release that was
  lost: that release is settled and the claim made once more. With no record
  here it stays `taken`, since the holder may be one not heard of yet.
- Each write of an entry carries a new random id, so an entry written again is
  never taken for the one that was read. The entry is read before the record:
  a change made after the record was read has written the entry anew, and the
  removal then fails and the name is settled again.
- The order of a rename is kept by the settling itself, not by its caller: an
  old name whose claimant's present name is still owed settles that one first,
  and stays while it is unconfirmed. `settle_all` goes in key order, so a rule
  kept only by the rename's own call would be broken by it. The one exception
  is a name another thing now wants: its holder's record has another name, so it
  is let go at once. Without it two things that swapped names while no majority
  was in reach would wait on each other for ever.
- A change that touches no name asks nothing of the decided keys.
- **To change for draft 4g's entry 115** (found by reading it, 2026-12-26): a
  refused claim frees its holder's when our copy shows the holder under another
  name, without asking whether that copy is later than the claim, so an old copy
  frees a name its holder has taken back. The claim's value is to be the
  identity and the version of the record that asked (`RegisterVersion`, ordered,
  which `Entry` has today); `present_name` gives the version with the name;
  a claim is let go only on a later one, by a compare against the value read,
  and a name taken back is claimed again with the later version. A record not
  here frees nothing: only an owed entry that says `removed` does, written in
  the removing commit and kept until the claim is freed (entry 122
  confirms it, where the copy holds no live thing under the id). One function
  compares versions and answers covers, does not cover or cannot say; only
  "covers" frees a claim. A name both cut-off sides gave one thing stays claimed
  and unconfirmed until any node rewrites the claim. A claim no copy can judge
  is freed by an operator's act.
- The administrators' seed (entry 124): each seeded grant's id is derived from
  the founding's id and the sign-in name (entry 128), and only the node that founded
  seeds again, against its own store: in a last-writer space, one that had not
  heard of a grant's ending would write over it.
- At the move of a cluster that has names already, an entry is written for each
  of them, since only a write leaves one. Until the decided-key adapter exists
  entries only pile up, so this does not ship before it.

### Marked names (written, never compiled)

- The form is the name, `~`, and the first 12 hex digits of the thing's
  identity, as Lugh has it. No owner or repository name may hold `~`, so nobody
  can take one. `Named<T>::holds_name` already tells a loser from a holder, so
  the mark is derived and not stored.
- A user who lost their name cannot sign in; the refusal gives the marked name
  (R12, R16). The API already shows `needs_rename` for a user; `marked_name` is
  added, null while the name is held.
- Found by reading: a repository that lost its name is shown by id with a
  `full_name` and a `clone_url` that lead to the other repository, and nothing
  says it needs a rename. The same holds when its owner lost their name. It is
  to show `needs_rename` and `marked_name`, a `full_name` built of the marked
  name of whichever of the two holds none, and no `clone_url` unless both hold.
- Found by reading: `repos_of` lists by the name index, so such a repository is
  missing from its owner's list, and only an administrator's list of all shows
  it. `delete_user` looks for a user's repositories the same way, so it would
  delete the owner of one that lost its name.
- How its owner finds it (chosen 2026-12-26): an owner index,
  `owner-repo/<owner id>/<repo id>`, an `OwnedEntry` as tokens and keys have,
  written when the repository is made and removed when it is deleted. The walk
  that indexes keys and tokens (`IndexWalk`) indexes repositories after them,
  so existing ones need no step of their own at the found-over. An owner's list stays in the order
  of names, then goes on through the index with those that do not hold their
  name; the cursor of that second part is `~<repo id>`, which no name can be,
  and `~` alone where the names end. The first part lists only what holds the
  name it is listed under. `delete_user` goes through both parts. The cost: an
  owner's last pages walk the whole of their index. A mark written when a claim is lost was the
  other way; it would store what is derived.
- `Directory::repos` gives `Named<Repo>`, reading each name's register at the
  page's head as `users` does, so every repository shown says whether it holds
  its name.

### The maintenance lease (`repo/work_leases.h`; written, not yet compiled)

`WorkLeases::take(name, within)` answers `held` with a `HeldLease`,
`held_elsewhere`, `ask_again` or `unavailable`; `HeldLease` says `standing()`
and is let go by `give_up()`. The adapter over Dagda 0.8.6 keeps today's
behaviour; tests script the port (`test/fixtures/scripted_work_leases.h`).

The adapter over Dannan's register leases, to be written when G6 is served:

- `applied` is `held`; `declined` naming a holder is `held_elsewhere`; every
  refusal, `lease_wait` with its time left included, and `not_known` are
  `unavailable`. A lease that may or may not be held is never acted on.
- The term is counted from when the request was sent, on this node's elapsed
  clock. It renews at half the term, since a run may outlast any term.
- `standing()` holds only inside the term, with no loss told and no renewal
  declined.
- After `lease_wait` the work is asked for again on the event that ends the
  wait, never on a timer.
- The lease guards nothing: what is committed under it is safe done twice.
- The keeping of a term is `TermWorkLeases` (`repo/term_leases.h`; written, not
  compiled): counted from the asking, renewed at half the term, asked for again
  at half of what is left down to an eighth of the term, ended at once by a
  loss or a declined renewal, never stood up again by a late answer. It is
  timed by Dannan's `TimeWait` on the injected clock. Only the adapter of its
  port `TermLeases` waits for G6.
- **The space (chosen 2026-12-26):** a decided space of their own,
  `ilmarinen.maintenance`, one key per repository, its hexadecimal id. Not the
  names' space: a renewal is a decided, durable write every half term for as
  long as a run lasts, and the sets that decide names are not to carry it. The
  longest term is an option of the whole space, so nothing else is to share it.
  The purge of a deleted repository removes its key.
- **The term (chosen 2026-12-26): 5 minutes**, which is also the space's longest.
  A run may take hours, so a short term buys only traffic: this one is a renewal
  every two and a half minutes for each repository in work, and a renewal that
  fails is asked again for nearly two minutes more, which outlasts a restart or
  a short cut. The cost is that a holder's death, or a formation opened without
  consent, keeps that work waiting up to the term (and F). Nobody waits for
  maintenance, and a run cut short is safe done again. It is not a node's
  setting: the option is the space's, the same on every node.

### Objects by class (`repo/pack_objects.h`; written, not yet compiled)

`PackObjects` (`write_piece`, `read_piece`, `put_index`) carries every object
call `PackStore` makes; index reads go through `ControlReads`. The adapter over
Dagda 0.8.6 keeps today's levels; tests script the port
(`test/fixtures/scripted_pack_objects.h`).

- a write says how it is to be held, `one_node` (a push) or `spread` (a
  repack), and answers the copies sought and reached; `PackStore` decides. The
  v10 adapter turns the call into its class: pieces, or indexes;
- a read answers `ObjectAnswer`'s five, never an end code of Dagda's;
- under v10, "not found" and `named_and_gone` answered with `handover` set are
  not final (its header says so outright), so they are `unreachable`.

A piece read that throws before it begins ends its waiters with that reason;
before, its entry stayed and later readers of the piece waited out their
deadlines.

The copies sought are never above the members that may hold the class
(`SpreadEvidence::members`, `spread_sought`), so a cluster of one node seeks
one and repacks. A member that is down still counts: with it away a repack
that falls short is not committed, and is tried again when it is heard.

## The ports read against the revised headers (2026-12-26)

Dannan's contract 2 at e34cf0bb, Dagda's v10 at 2bd42dd22. By reading only.

- **The found act** fits. `already_founded` is ours where the list shows this
  node as `Came::founded`, and `joined` where it shows `joined` or `former`.
  The adapter reads the list (`Cluster::list()`, `Member::came`), not
  `Found::cause`, which also has `back_from_away`, and that does not say who
  founded. A refusal `already_founded` that names a peer fills `peer`.
- **Decided keys** fit: `Expect::value_is` or `absent`, then `set` or `remove`;
  a strict `read` settles `not_known`, the claimant's identity being the value.
- **Leases by term** fit: `Lease::sent_ms`, `renew`, `give_up`,
  `on_lease_lost`; `not_known` stays `unavailable`.
- **Objects** fit: `one_node` and `spread` are `WriteLevel`'s; `ensure_local`
  gives refill the four answers; the index reads take them from `read`.
- **Opening** (the port to write): a fixed domain is refused `no_entry` until
  its identity has reached the node, cut off or not, so a joining node waits on
  `Catalogue::watch`, not on a timer. A merged space opens alone. A decided
  space's first opening needs a deciding half (`no_majority`,
  `domain_not_decided`), so it must never hold up the start: until it is open,
  names are unconfirmed and maintenance has no lease, and it is asked for again
  on an event.
- **The hand-over** fits the directory, which is a register space:
  `LateDataPort::keys` pages it, `keep_as_written` keeps a write at its own
  stamp, so nothing is written anew. A write `below_frontier` cannot be told
  from one deleted and forgotten: it goes to an operator.
- **Gap: the hand-over of a shard.** A shard is no register space. It has its
  own codec, merge and tree (`ShardOwner::spec`, `repo/shard.cpp`), and
  `keys`, `keep_as_written` and `HandoverRead` speak of register keys only.
  Nothing says how a host reads the brought head, or has it merged by the
  space's own rule. Without it the pushes a former member took alone could not
  be kept. Asked of Dagda through LDC (G7): for such a space, the brought state
  as the space's codec reads it, its tree nodes readable, and one call that
  merges it by the space's own merge with its dots as they were written.

## Needed from below (sent to LDC, 2026-12-26)

Dannan: D1 found act as a call; D2 found-over naming kinds, rules and classes;
D3 node states and the `member` event's cause; D4 member events and
`peer_in_reach`; D5 the clock port. Dagda: G1 open by domain, kind and rule; G2
object classes; G3 the four answers; G4 `arrived`, `caught_up`, `may_decide`;
G5 a decided change on one key; G6 lease with a term; G7 the hand-over and late
data; G8 the class a released store's control objects take. First needed: G1
and D1.

## Tests, each from the design's text and red first

- A node alone takes a push, a new user and a new repository, and answers.
- Two sides move one branch: both values stand and are reported.
- Two sides take one name: the first decided keeps it, the other is marked,
  keeps what it owns, and its tokens end.
- An old copy frees no name its holder has taken back; a record not here frees
  nothing; a removed thing's name is freed.
- Making an administrator on a node alone is taken; a role taken away is not
  brought back by a later write of the user's other details, nor by a hand-over.
- `init` twice: `already_founded`, nothing changed. On old stores: refused.
- Each of the four object answers, at fetch, LFS, repack and refill.
- An empty hand-over is answered.

## Names, as entry 115 is built

- **The value** of a name's decided key: `NameClaim{claimant, asked}`, record
  kind 15, `asked` the version (stamp, node) of the whole record that asked.
  `OwedName` gains `removed`; `present_name` answers the name with its record's
  version.
- **Covers** is one function in `name_claims`, yes or not: "does not" and
  "cannot say" both free nothing. Today's versions are in one total order, so
  they cannot tell two writes made apart from one that followed the other: a
  cut-off side's later write can free a name the other side's record still
  has, and its holder is then shown as needing a rename. Dagda's v10 versions
  can say so, and nothing here ships before them.
- **`claim(key, claim)`**: change from nothing; on `declined`, another's is
  `taken` (with its whole claim), the same claimant's at a version no older is
  `held`, at an older one is written again with ours by a compare against the
  value read. A decline that names what was expected is unconfirmed.
- **`release(key, claimant, ours)`**, `ours` none for a thing removed for good:
  begins from what this node holds as decided, or a strict read when that is not
  a claim it may free; removes by a compare against that value; judges again on
  `declined`. It answers `released` (nothing or another holds it), `kept` (this
  copy does not cover the claim) or `unconfirmed`.
- **Settling** a thing whose record is not here releases only when its owed entry
  says `removed`, or when this same settling has already read the record here (it
  was deleted meanwhile, and the delete's own settling may have spent the entry
  before the claim was decided); otherwise it is unconfirmed and the entry stays.
  An old name
  goes only once the new one is decided its own: known from what this node holds
  as decided, else by settling the new name first. A new name that is another's
  leaves the old claim, until another asks for that name.
- **A name found taken**: the holder's claim goes if its record here has another
  name and covers the claim, or its owed entry for that name says `removed`.
  `kept` leaves it taken.
- **A delete** writes `removed` on the entry of the name the thing has, and on
  every other entry still owed for it, read through first.
- Left to an operator's act: a thing deleted on one side while the other renamed
  it, whose later name has no `removed` entry.
- Tests, each with its break: an old copy frees nothing; a name taken back stays
  and its claim is written again; a thing not here frees nothing and stays owed;
  a removed thing's names go, its unsettled old one too; an old name stays while
  the new one is another's; one name given on two sides stays claimed.
- Code facts settled for it: `NameClaim` and its codec go in
  `directory/records`, which then includes `dagda/heads/register_map.h` for
  `RegisterVersion` (a u64 stamp, then the node's 16 bytes; only the core library
  and the record fuzzer compile it). A record that is here again after a removal
  is judged by the record, never by the `removed` entry.

- A holder whose record here has another name is let go for the next claimant
  without waiting for its new name to be decided (3.7: "or another thing asks for
  the old name"). A holder that cannot be read leaves the claim unconfirmed.
- `ARenameMadeWhileTheNameIsBeingClaimedIsNotLost` expected the new name still
  owed; that was wrong by this design, since settling the old name settles the
  new one first: it now expects it decided and nothing owed.

## The directory's concurrent rule

`Directory::open` names `ConcurrentRule::later_write_wins` on the store's
defaults. Every space founded by a released Dagda (to 0.8.6) has that rule, and
opens under it; unnamed, a space founded on the 0.9.0 line would be `keep_both`
for good (Dagda, through LDC, 2026-12-26).
`DirectoryTest.OfTwoWritesASplitKeptApartOneIsKept` holds it.

## If grants ever move to the store's own removal marker

A space's options are fixed when it is founded (Dagda, through LDC, 2026-12-26):
it would be a new space, founded with `tombstone_wins`, `TombstonePolicy::never`
and `ConcurrentRule::later_write_wins` (the default is `keep_both`). An
administrator carried over gets an id derived from the old record, put expecting
the key absent. Nothing here needs it: grants are ended by a value.
