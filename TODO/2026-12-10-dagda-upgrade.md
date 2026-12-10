# Upgrading the live cluster from Dagda 0.7.0 to 0.8.3

The cluster skips 0.8.2 (Lir, 2026-12-10): 0.8.3 has its disk and wire
formats, so what follows holds for it, and it converges after a heal in
about a second, where 0.8.2 may take minutes.

Dagda's answer of 2026-12-10, read from the code of both tags. Nothing was
run on a mixed cluster, and no test mixes the versions.

- **Contracts 7 and 8 talk.** The contract is checked between a program and
  the library it links, never between nodes; the messages did not change.
  Ilmarinen checks its own library only (`tools/ilmarinend.cpp:180`).
- **Going back is not safe.** 0.8.2 writes CONTROL debts into
  `state/ledger/owed-copies.bin`; 0.7.0 refuses the file, or cuts it short
  and loses DATA debts. A node goes back only by restoring a backup of its
  state directory, taken with the node stopped, and loses what it wrote
  since.
- **Convergence.** Registers and heads converge with maintenance running.
  CONTROL offers and claims made by a 0.7.0 node while another was away were
  never recorded: offer and claim them again once all three run 0.8.2. DATA
  copies are owed on disk in both; a claim on a peer that was away is not.

## Order

1. Try the whole of it, a restore included, on a throwaway cluster of three.
2. The two nodes the others do not dial first; the node the dial-out-only
   one dials last. Check whether the other two stay connected without it.
3. Each node: stop, back up the state directory, upgrade, start.
   Keep the last one's outage under 30 s, or pause writes and leases: after
   30 s a lone node counts itself the majority.
4. Before the next node, on every node: all three active; in each space
   `head_holders_present` equals `head_holders`, `convergence.completed_epoch`
   equals `requested_epoch` and `claims_owed_commits` is 0;
   `repair.push_phase_complete` true and `repair.unsourceable` 0;
   `DistributedStore::owed_count()` and `control_owed_count()` 0. "Ready"
   means opened, not caught up. Status does not publish the two counts.

## To settle before it

- How Ilmarinen offers and claims its CONTROL objects again after the roll.
- How the two owed counts are read on a live node.
- Tom's word for the deploy itself.
- The standing rules for those nodes hold: never two down at once, an armed
  revert, a proven fresh login, and other
  services there keep live data in memory, so only `ilmarinend` restarts.
