# Ilmarinen - Completed Work

The record, newest first.

## 2027-01-01: a repository brought back after its deletion stays deleted

Branch feature/deleted-reads, merged as develop 06354dd (parents 8dfd704,
b7cb4b2), by LDC's ruling (ACTIVE.md, Decisions, "Reads in Directory
honour the deletion marker"). The five reads (repo, repo_at_path,
named_repo, repos, repos_of, and both resolve overloads through them) read
the deletion marker at the head the record was read at; a marker that is
there is a deletion whatever its bytes, and a marker read that cannot
happen fails the read. The purge alone reads through
named_repo_ignoring_marker. Listings drop marked rows, so a directory page
may be short or empty and not the last; every caller reads on by `next`,
and the API's fill reads past such pages inside the request's limit, so a
client never sees one. The name stays taken until the purge: a create at
such a path answers 409. The cost is one more register read per resolve:
in an existing round by path, by name and in repos_of; one more round in
repo by id and in repos.

Reds 8766c32 (10 of 28 failed: nine for their reasons, one fixture fault
fixed in ddeaa9c) and ddeaa9c (the call-limit rounds, 7 of 15 failed, each
for its reason); the mend 23a8457 and 810fd90 (-Werror=shadow); b2eefc4
and cd10bbe bring eight round pins (6 API, 2 git routes) to the marker's
read, tests only; b7cb4b2 the CHANGELOG and docs/api.md, docs only. The
named cases at 810fd90: 147 passed, 6 failed (the API pins). The whole
suite at b2eefc4: 1347 of 1349; at cd10bbe: 1349 passed, 0 failed, 14
DISABLED, as at 8dfd704. Logs build/logs/leg-8766c32, leg-ddeaa9c,
leg-23a8457, leg-810fd90, suite-b2eefc4, suite-cd10bbe. LDC read and
accepted the diff and was sent the merge id.

## 2027-01-01: a census that stops keeps its count

Branch feature/census-stops, merged as develop 8dfd704 (parents a110387,
697bb5c), by the design LDC accepted with eight points (ACTIVE.md,
Decisions, "A census that stops"). `ilm node copies` reads each page whole
before adding it. A failure, a page that is no census, or a next that is no
cursor after the first page stops the census: what was counted is printed,
it exits 1, the summary says where it stopped and why, and JSON's `stopped`
gives {after, pages, why}. A 503 is asked again with the same cursor. The
wait is the larger of Retry-After and a backoff from 1 s, for about
--retry-for (1 s to 24 h, default 2 m) from the page's first 503, and each
wait is a line on stderr. `--after` takes a census up, gives `from`, and is
never complete. New: the Pause port (cli/ports.h) and SleepingPause;
node_command takes Pause& and the steady TimeSource; duration_of moved to
flags.{h,cpp}; census_cursor.cpp includes <algorithm>.
- Red c5e2d82 (CliNode*:CliPager*): 27 passed, the 8 new cases failed, each
  for its reason. a55cba6 did not build: it included dannan/http/fields.h,
  which is in Dannan's working tree and not in the pinned tag (d33b5c2
  drops it). Green d33b5c2: 35 of 35.
- Whole suite at 697bb5c: 1336 passed, 0 failed, 14 DISABLED (1329 before,
  plus 7 new). Logs: build/logs/leg-c5e2d82.log, leg-a55cba6.log,
  leg-d33b5c2.log, suite-697bb5c.log.
- docs/api.md and CHANGELOG say what ilm does.

## 2027-01-01: the copy census's pages

Branch feature/census-pages, merged as develop a110387 (parents 2abfef5,
257fb93). The census lists the multi-pack and reachability indexes'
candidates as uncounted, counts the Git LFS objects' pieces, and comes in
pages by cursor, each reading its own head (Tom's rulings of 01-01).
GET /api/v1/repos/{id}/copies takes after, answers next, head and unknown
with a Link; a bad cursor or a census refusal is 422, a page not finished
503. ilm node copies follows the pages, checking each next with
parse_census_cursor (9def476 moves the cursor to repo/census_cursor).
Gates: the walk 31 of 31 at 32c72b5; the API red at 3884535 for its
reason; the CLI red at 95b7d28, 79 passed and the 5 CliNodeCensus cases
failed for their reason (log leg-95b7d28.log); the CLI green at 44af8fc,
130 of 130 (log leg-44af8fc.log); check on the Mac at 257fb93, exit 0,
363 files; the whole suite at 257fb93, 1329 passed, 0 failed, 14 DISABLED
(log suite-257fb93.log). Did not build alone: 5c8b2b0, db43ed7, f99c838,
f133d24, 6dfff1c, d1737db. ad4509a withdrawn. LDC accepted the merge and
left one finding, ACTIVE.md's item 1a.

The record as the work went:
feature/census-pages (off develop 2abfef5), LDC told the
design 01-01 and the five conditions taken (below). Done: the kinds
red 644653f (ApiServiceTest.TheDocumentsCensusKindsAreThoseTheCensusEmits;
copy_census.h `counted`), 1 failed for its reason; fix feef403
(openapi.json lfs_piece), green 2 of 2; logs build/logs/kinds-*.
Now (wt-merge, feature/census-pages, pushed to 32c72b5). The reds at
9f99e98: 29 ran, 14 passed, 15 failed, each for its reason (LDC
accepted; log build/logs/census-red-9f99e98.log). f0f0cbc sets the ask
case's offset to 5. The zero case: ad4509a's setup was refused at its
commit (the commit check refuses a zero index, shard.cpp:632-633), so it
never ran; 64c4b91 reaches the deletions through delete and purge and
passes on the current walk (a slot of deletions only reads as none,
repositories.cpp:151; log zero-red-64c4b91.log), so it is a guard, not
a red. c10e85f is the split case: a repack across a split beside a
delete and purge leaves a live slot with the zero candidate. It failed
in setup at c10e85f and 2eeab95 (the repack commit ran out its
deadline); c548508 waits until node 1 counts node 0 as gone (the cause
taken from the maintenance tests' comment, repo_maintenance_test.cpp
:265-267, not read in Dagda's commit path), and there it fails for its
reason: the zero id listed as a multi-pack index (:365; log
split-red-c548508.log). LDC accepted it, and f26b589's comment says:
only the multi-pack zero shows because the old walk lists an id once
whatever its kind; the case guards the walk, since the copies route
resolves through the directory, which the case never writes (404), and
a caller could meet the zero only through a directory record a split
brings back before the next purge (Next, item 2). DONE: the walk,
f99c838 (the draft), f133d24 (Dannan's net::Writer for identity_of;
f99c838 did not build, GCC 14 -Wfree-nonheap-object), 32c72b5 (a
-Wshadow; f133d24 did not build). Green at 32c72b5: 31 of 31 with
CopyCensusTest.*:CensusCursorTest.*:FuzzSmoke.* (log
census-green-32c72b5.log), LDC told. The API: red 6dfff1c did not
build (GCC -Wdangling-reference at api_service_test.cpp:1360); 3884535
keeps the body, and there it failed for its reason at :1362 (no next,
head, unknown; log api-red-3884535.log), LDC told. Code 65707cf
(read_after, shared with read_page; parse_census_cursor refusing is
422, a census `refused` is 422, not finished stays 503: ask again with
the same after; the body gains unknown, next, head; after_link, the
Link with only after). Its run: 70 of 71, the one failure the test's
own (it expected a relative Link; the fixture's node has a public URL,
so the Link is absolute as a list's is; log api-green-65707cf.log),
corrected by d1737db. The CLI red 1ccf889 (CliNodeCensus: five cases;
the counted-by-id case's pages gain unknown, next, head). The leg at
d1737db did not build (GCC -Wrange-loop-construct, cli_node_test.cpp:257,
a loop copying each string; log leg-d1737db.log); 95b7d28 takes each by
reference. At 95b7d28: 79 passed, the 5 CliNodeCensus cases failed for
their reason (one page read; log leg-95b7d28.log), LDC told. 9def476
splits the cursor into repo/census_cursor; 44af8fc is the CLI code,
using parse_census_cursor. Its green: 130 of 130 with
CliNode*:CliPager*:ApiServiceTest.*:ApiModel.*:CopyCensusTest.*:
CensusCursorTest.*:FuzzSmoke.* (log leg-44af8fc.log), LDC told. 257fb93:
the docs (api.md, openapi.json, CHANGELOG); check on the Mac, exit 0,
363 files. IN PROGRESS: the whole suite once at 257fb93 (log
suite-257fb93.log). No commit in wt-merge while a leg runs: leg.sh
holds it detached. NEXT: the merge to develop (message as planned:
5c8b2b0, db43ed7, f99c838, f133d24, 6dfff1c and d1737db did not build;
ad4509a withdrawn; 65707cf's run red through the test's own error),
LDC told the total, head, log and merge id; COMPLETED.md's entry.
Implementation design (copy_census.cpp): gather, then ask. Each item
carries its own cursor; the (max_objects+1)th distinct item sets `cut`.
Stages: m and r (candidates sorted, unique, zero dropped, those >= the
cursor's identity); p (packs listed after hex(P)[0:63], ids < P
dropped; P gone means the next pack at offset 0; the index is offset 0,
piece j is j+1; offset > 1+pieces is refused); l (the same listing;
live candidates by identity_of; an identity not found restarts the
object; pieces, then data pieces by lfs_names runs; offset > total is
refused). `position` is where the gather is, at each source's end
after it ({p,P,,1+pieces}), so an offset equal to the end is accepted.
Ask: T = min(ask, page deadline); ask only while left >= T, each with
T; end when none are in flight. End: the done prefix up to the first
counted item never asked (its cursor is next), else cut, else position
if the gather did not end; unknown = asked, unanswered; nothing done
with a next: not finished, why names the next's source. complete =
finished, no next, no unknown. identity_of = dagda::store::object_id
over length and piece_bytes (8 bytes each, big-endian), a manifest
byte, the pieces. Cursor parse: five fields split on '.', "1", a stage
of m|r|p|l, 64 lowercase hex digits or empty, a nonzero identity, a
decimal offset, then the per-stage rules of copy_census.h.
LDC (01-01, after the red) accepted the whole-value identity and the
unknown reading, and added:
1. An ask is unknown only after its own full ask time. Plan: a new
   CensusLimits.ask (ms; configurable like the others), each count
   given min(ask, page deadline); no ask starts with less than that
   left; the page finishes once in-flight asks answer, next at the
   first never asked. Red of its own on stepped time: in_flight 1,
   ask 100 ms, answers after 40 ms, deadline 250 ms: four answered,
   no unknown, finished, next at pack offset 5 (the index, never asked, and four pieces), each ask's wait 100 ms.
   Today every ask gets the whole page's remaining time
   (copy_census.cpp:203), so this is a real change.
2. complete is per page. The CLI carries unknowns across pages and
   exits non-zero on any; docs/api.md says to follow next while there
   is one, not to loop until complete.
3. finished false with no next means ask again with the same after
   (docs/api.md); the CLI treats it as a failure naming the source, a
   case in the CLI red.
The ask red's offset: db43ed7 expects 4 (a misreading conceded to LDC);
the index is uncounted, never asked (copy_census.cpp:73-75, :199-203),
so it is 5, set by a commit of its own. 5c8b2b0 and db43ed7 do not
build (GCC -Wdangling-else); the reds count from 9f99e98, the merge
says so. The zero-candidate fault gets a red of its
own (a deleted multi-pack and a deleted reach candidate, neither listed,
the census complete), seen failing at its own commit; today's walk lists
them as objects nobody could count (copy_census.cpp:122, :134).
Then: the implementation (walk order m, r, p, l; a zero
midx or reach candidate is a deletion and is skipped); the API and CLI reds and code; docs; merge. Next: the paging red (interface plus cases, walk
unchanged), then the walk, API, CLI, docs/api.md, CHANGELOG, the whole
suite, merge, LDC told the counts.
The red's design, worked out 01-01 from copy_census.{h,cpp}:
- CensusCursor {stage m|r|p|l, source (pack or LFS oid hex, empty for
  m and r), identity, offset}, text "1.<stage>.<source>.<identity>.
  <offset>", census_cursor_max bounds it; parse_census_cursor and
  to_string, canonical, with fuzz/census_cursor_fuzz.cpp (round trip).
- m and r: candidates sorted by id, identity = the first not done,
  offset 0. p: offset counts [index, pieces...] (a pack is immutable
  by id). l: candidates sorted by identity = sha256 of the candidate's
  value (length, piece size, manifest, pieces), which is stronger than
  the "manifest or first piece" told to LDC (say so at the red); the
  offset counts within that candidate (pieces, then data pieces); no
  candidate of that identity restarts the object at 0. A source gone
  goes on after its key. An offset past the source's end: refused.
- Census gains `unknown` (asked, not answered by the page's deadline:
  done, so a page always moves on), `next`, `at` (the head), `refused`
  (422). complete = finished, no next, no unknown. Dedupe within a page
  only. Asks stream while the window is gathered (in_flight bound); at
  the deadline the page is the done prefix, next at the first not done;
  an empty prefix is an error naming the source. count() takes
  std::optional<CensusCursor> after.
- Existing cases whose deadline pages now finish with unknowns (Counts
  AnsweredAfter..., TheLastCountAnswered..., NoCountEverAnswers...,
  OneCensusEndedByItsDeadline...) change their assertions, not their
  claim; the commit says so.
- New cases: LFS of lfs_pieces_max+2 over >= 3 pages, complete; resume
  inside a pack (max_objects 3, each object listed exactly once);
  manifest superseded between pages (same oid, other seed), no new
  piece missed; one silent count is unknown and the next page goes on;
  deadline 0 at a pack cursor is an error naming the pack; offset past
  the end refused; cursor parse bounds. API (fixture census_limits):
  pages via next, Link and ?after=, head named, bad or repeated after
  422, past-end 422. CLI: follows next, rows of every page, exit 1 on a
  failed page (says how far), on unknowns, on next equal to after; says
  when the head moved. GET /repos/{id}/copies answers one window of at most 4096
objects per request, each its own 60 s, with `next` (body and Link);
?after=<next> resumes; `complete` when no next. Each page reads its own
head and names it. The cursor (a versioned parser, with a fuzz target)
is the key before the source, the source's key and an offset into it,
since a listing's next is exclusive (repositories.h:72-115); a source
gone by then starts its successor at 0. Walk order: midx and reach
candidates; each present pack (index, then pieces); each LFS object
(candidates' pieces, then the manifest's data pieces). The CLI's
`copies` follows next. Red first (interface in the red commit, walk
unchanged): an LFS object of lfs_pieces_max + 2 data pieces censused
complete with default limits over at least three pages; the API and
CLI page cases. Own commit: openapi.json's copies route still says LFS
is not counted and its kind enum lacks lfs_piece (reported to LDC).
LDC accepted, with five conditions (01-01), each red first:
1. The cursor names the identity its offset counts in (the LFS
   candidate's manifest or first piece, an index candidate's object
   id); another identity restarts that source at 0. Red: a manifest
   replaced between two pages, no piece of the new one missed.
2. Every page makes progress: out of time with objects done, it
   answers them with `next`; with none, an error naming the source,
   never `next` equal to `after`. Red: one silent source, the client
   does not loop. (So each listed object carries its position.)
3. An object whose count could not be asked is listed as unknown, not
   skipped. The CLI exits non-zero when a page failed or the walk did
   not reach complete, and says how far it got.
4. The CLI keeps no set of what it saw: its totals are of listings, and
   it says when the head changed between pages.
5. The parser bounds the cursor's length; an offset past the source's
   end is 422. A case resumes inside a pack, besides the LFS one.
And a test compares openapi.json's kind enum with the kinds the code
emits, red first, in the openapi fix's commit.

## 2027-01-01: the settings stand-in held to the node

Branch feature/settings-contract, merged as develop 2abfef5. admin/test/
contract.test.ts reads the settings routes from a real node (the listing
equals the stand-in's six; a set and its return; the digits-as-text 422;
the idle hold), and the stand-in refuses in the service's words ("<name>
takes <bounds>"). Red 0ae5135: 1 failed, 20 passed, 7 expected fail
(build/logs/admin-red-0ae5135.log); fix c67c6f6: 21 passed, 7 expected
fail (admin-green-c67c6f6.log). Check 0. The C++ tree is e53128c's. LDC told.

## 2027-01-01: the admin's settings screen

Branch feature/admin-settings, merged as develop d1f9bb0. The cluster's six
settings as the service lists them (value, default, set, bounds), one opened
under its row to set (PUT) or, once confirmed, to return to its default
(DELETE); the section is ilmarinen:admin's. A numeric setting sends a JSON
number when one holds the digits exactly, the text typed otherwise, so every
refusal is the service's, shown as given. Red b00148f (the tests and a
stand-in for the routes, admin/test/stand.ts): tools/ci.sh admin 6 failed,
11 passed, 7 expected fail (build/logs/admin-red-b00148f.log). Screen
99defd3: 17 passed, 7 expected fail (admin-green-99defd3.log). Changelog
1646c06. Check 0. The C++ tree is e53128c's (1310 passed, 0 failed, 14
DISABLED_). LDC told.

## 2027-01-01: the cluster's settings (finding 4, slices 1 to 8)

Branch feature/cluster-settings, merged as develop 0c20410. The six
settings every node must hold alike (https.public_url,
lfs.max_object_bytes, ls_refs.max_prefixes, https.idle_ms,
maintenance.index.max_unnamed_packs and .growth_divisor) live in the
store, under /api/v1/settings, and a node file naming one is refused;
Git LFS objects past one record's pieces are stored as a manifest; an
LFS download reads each 1 MiB window under its own 2 min budget;
https.idle_ms is held at 120000 (PUT 422) until the Dannan 0.16.0 pin.
Last commits: 565fcb1/c857f09 (download red and fix), 78506e4 (fuzz
seed), 8f10492/6c99748 (the example file red and fix), f1ccc19/0d05ec2
(the idle hold red and fix), f95cbc5, 7e16796, e53128c (slice 8 docs).
Reds seen failing at their own commits: build/logs/red-example-8f10492*,
red-idle-f1ccc19*. Filtered at f95cbc5: 186 passed, 0 failed
(green-slice8-f95cbc5*). Gate at e53128c: check 0; release, the whole
suite, 1310 passed, 0 failed, 14 DISABLED_ (1279 and 12 before; the two
new DISABLED_ are LfsPacedTest's stall case, until the Dannan pin, and
RefillTest's manifest case, until the Dagda 0.9.0 pin; log
build/logs/whole-e53128c.log, -build.log). LDC told.

The slice record, as the plan held it:

- In progress: finding 4, branch feature/cluster-settings (worktree
  build/wt-merge) off develop 469e38d, pushed; the design is copied in
  (cc65eb4; red 8 split into Content-Length and chunked, d8704a0). Slice 1
  landed (9cd74c3). Slice 2: reds 28e50fc and 08332b4 seen failing
  (build/logs/settings-red-08332b4.log, settings-red-dir-08332b4.log: 4
  ClusterSettings and 3 Directory reds fail, the records red crashes on its
  stub); code cfdda06; a run of ClusterSettings, DirectoryRecords,
  DirectoryTest and NodeSettings at cfdda06 passed 67 and failed 1, a test
  fault (a read on a space with no head), mended in fe25f8b.
  Slice 3: 410308d takes AwaitShards's watch, retries and barrier out as
  node/directory_watch.h; at 410308d AwaitShards, AwaitStop, NodeInit,
  CallLimits and the slice 2 suites passed 98 of 98
  (build/logs/watch-split-410308d.log). ClusterSettings's reds 2312efa
  seen failing, 5 of 5 on the stub (build/logs/snapshot-red-2312efa.log);
  its body 2b4e427: those suites and ClusterSettingsTest passed 103 of 103
  (build/logs/snapshot-green-2b4e427.log).
  Slice 4: red 3 73240da seen failing, 5 of 19 in NodeSettings and
  Ilmarinend, each because nothing was refused
  (build/logs/nodefile-red-73240da.log); four NodeSettings tests of the
  six keys now check the cluster's bounds equal the node file's and that
  the node refuses them (none deleted; the count holds). Code be556b2:
  the six stay known to the reader only to be refused, naming key and
  route, never the value (Dannan's Settings::refuse prints the value, so
  the refusal builds its own ConfigError); NodeSettings and Ilmarinend
  passed 19 of 19 at be556b2 (build/logs/nodefile-green-be556b2.log).
  NodeSettings's six fields stay at their defaults until slice 6 moves the
  consumers. The root 933a6b3: ClusterSettings starts after the directory
  opens, with its own DagdaGateHeads and the shard wait's retry; its
  first read starts AwaitShards (the node not ready until then, "reading
  the cluster's settings"); after that a failed read warns and keeps the
  last good values, never unready; stopped first in on_stop, so no wait
  starts past its barrier. No in-suite test serves a whole node: red 7 is
  proven by ClusterSettingsTest, and at the cluster gates. Slice 4 done:
  Ilmarinend, NodeSettings and ClusterSettings passed 28 of 28 at 933a6b3
  (build/logs/root-settings-933a6b3.log).
  Slice 5: reds 2c143d4 (ApiServiceTest
  TheClusterSettingsAreListedReadPutAndDeletedByAnAdministrator and
  ASettingOfTheWrongFormOrOutOfItsBoundsIs422AndNothingIsWritten), made
  to build under -Werror at 066e26b, failed as designed (404: no route;
  build/logs/api-settings-red-066e26b.log). The code and docs are 95e3386
  (model.h and .cpp: read_setting_value, setting_json, settings_json;
  service.cpp: list, get, put and delete_setting and four routes;
  docs/api.md rows and a paragraph; openapi.json the two paths and the
  SettingName, SettingValue, Setting and Settings schemas); 95e3386 did
  not build (model.h lacked cluster_settings.h), mended in c2fa5ac. Slice
  5 done: ApiServiceTest.* and ApiModel* passed 67 of 67 at c2fa5ac
  (build/logs/api-settings-green-c2fa5ac.log). Shape: {"name", "value",
  "default", "set", "bounds"}; PUT and DELETE answer 200 with the setting
  as it now is; non-admin 404 and anonymous 401, as the node routes.
  Slice 6, in progress, on feature/cluster-settings (pushed). Interface
  36534ea: directory::CurrentValues and default_values() in
  directory/cluster_settings.h, `settings` in GitServiceOptions and
  ApiOptions, `index_rule` in MaintenanceOptions, none read yet. Reds
  d30fb0f (mended e64a5df: -Werror shadow and braces; f683a3a: red 2 made
  its repository with make_repo, directory alone, so the refs' commit was
  refused, now api_repo; 8a asserts the batch's error instead of throwing
  on it). At e64a5df (build/logs/settings-red-e64a5df.log): 8a failed as
  designed (the batch offered actions past the lowered value); 8b passed,
  as it does today (the route already answers 411 to no Content-Length):
  it guards the route's new 64 GiB body limit; red 2 failed in setup.
  Red record f683a3a (build/logs/settings-red-f683a3a.log): red 2 failed
  as designed (the snapshot took 2, the next ls-refs still filtered to
  refs/heads/main); 8a as designed (the batch offered 101 bytes past
  100); 8b passed, the guard.
  Green 01-01 at ee09fd1 (pushed): the consumers as shaped below, and one
  change the shape missed: the server serves before the root's last
  statement on several io threads, so ClusterSettings is made before the
  services (git's values until the first read) and its watch started last,
  as before; a `cluster_settings` assigned after serving would have been
  read racily. The filtered run (HttpGitServiceTest*, HttpLfsTest*,
  ApiServiceTest.*, Maintenance*, RepackRun*, Push*, NodeSettings*,
  Ilmarinend*, ClusterSettings*) passed 227, 2 DISABLED_ (the two JSON
  404/405 cases), red 2, 8a and 8b among them
  (build/logs/settings-green-ee09fd1.log, -build.log); check 0 (360, 359).
  Filtered: it does not gate. Next: slice 7 (the LFS manifest form, reds
  10 to 12, and an extent under 16 KiB refused).
  Slice 7 (in progress), feature/cluster-settings in wt-merge. The reds
  are written and seen failing (c413157, db79ff9; build/logs/slice7-red-*:
  43 cases, 33 passed, 10 failed, each for the design's reason: records,
  shard claims, lfs store red 10, census, refill, LfsPacedTest's stall
  and progress cases, LfsCommitBudget). The faults of the tests and stubs
  met on the way are fixed (6ac930c, c413157, 8b6b458, db79ff9; the
  census and refill helpers now write under the per-piece budget, as an
  upload does). Written, not yet built: 8151bf0 (the version 2 codec,
  the shard claiming the op's data pieces, their count checked) and
  a767bd9 (name_lfs, lfs_names, read_lfs; the census and the refill
  reading each manifest's name list a run of names at a time, the
  refill's unread manifests in RefillReport::unread; write_pieces'
  EachPiece moving its deadline at each piece acknowledged, "no piece
  written in N ms"; the commit under lfs_commit_budget). The per-node
  LFS check is already gone from tools/ilmarinend.cpp (read 01-01); the
  16 KiB refusal belongs in node::pack_options (node/settings.cpp:170),
  whose red is 9b53adf (NodeSettings.AnExtentUnder16KiBIs...).
  Run 01-01 at 9b53adf, the slice 7 filter plus NodeSettings.*
  (build/logs/slice7-red-9b53adf.log, -build.log): it builds; 91 passed,
  5 failed. Findings, read from code except where said, to LDC before
  any fix:
  Landed since on feature/cluster-settings (pushed):
  - 0ce1836 pack_options refuses an extent under 16 KiB
    (lfs_extent_least, node/settings.h), naming it and lfs_length_max.
  - 569ef5e LfsPacedTest stall case DISABLED_ (12 to 13): at Dannan
    0.14.2 sim::Time does not watch (TimeSource::watch returns 0), so a
    TimeWait polls a real timer for world ms; re-enabled at the pin.
  - de274ec the manifest census case sets max_objects (the census
    paging is its own work, after slice 8).
  - ca42864 LfsStoreTest reads in windows of 1 MiB, each under its own
    deadline, as a download reads.
  - 40e1ddb RefillTest manifest case DISABLED_ (13 to 14): the push's
    settle fails first, the sim store landing about 5 DATA copies a
    second (287 of 8199 in 60 s of world time, 8105 prompt copies owed,
    1 queued). Asked of Dagda 01-01 (sim pacing or the real store; if
    real, a capability finding for its 0.9.0); LDC copied. Re-enabled
    unchanged at Dagda's answer.
  Run at 40e1ddb, the slice 7 filter plus NodeSettings.* (-j2;
  build/logs/slice7-40e1ddb.log, -build.log): 94 passed, 0 failed
  (96 less the two DISABLED_). Filtered: not a gate. LDC told.
  - 565fcb1 the download red: HttpLfsTest.ADownloadThatKeepsMovingIsSent
    WholePastAnyTotal (ten 1000-byte windows at 15 s each, fetch 60 s).
  - c857f09 GitServiceOptions::lfs_read_budget (2 min), a fresh CallLimit
    per window's read in read_object; the lookups keep fetch. The old
    ADownloadsReadsHaveOneLimitTogether restated to the ruling, body kept,
    as AReadPastItsWindowsBudgetEndsTheDownload (budget 10 s, reads 15 s:
    503 before the head). Not yet run: red and green in one run next.
  - Run HttpLfsTest.* (-j2; build/logs/lfsread-*.log): red 565fcb1 11
    passed, 1 failed (the new case, cut mid-body: "read: partial
    message"); green 78506e4 12 passed, 0 failed. LDC told.
  - 78506e4 the fuzz seed: a manifest candidate at the least extent
    (8193 data pieces of 16 KiB, 17 name pieces). Run at the minor's fuzz.
  - Finding, the example node file (config/config.yaml, installed as
    /etc/ilmarinen/config.yaml) set https.idle_ms, refused since
    be556b2: a node started as shipped exited 2. Red 8f10492
    (NodeSettings.TheExampleNodeFileNamesNoClusterSetting, not yet
    run); fix 6c99748 (the six leave the example, a comment names the
    PUT). LDC ruled the upgrade path, below.
  - Finding, https.idle_ms is read by nothing in production
    (ClusterValues::idle's only readers are tests; the git routes take
    GitServiceOptions::idle, fixed 120000, git_service.cpp:885-980). A
    PUT of it is stored and changes nothing. LDC ruled (b), below.
  - The idle hold (Decisions, 01-01): red f1ccc19
    (ApiServiceTest.AnIdleInsideItsBoundsIs422UntilTheGitRoutesTakeALiveIdle,
    seen failing, below); fix 0d05ec2 (api/model.cpp: a PUT inside the bounds
    is 422 "https.idle_ms is held at 120000 until the git routes take a
    live idle: every node uses 120000", the listing shows 120000, set
    false, whatever is stored; docs/api.md and openapi.json's
    setSetting say so, LB timeouts at least 120 s). Goes at the pin.
  - The two reds seen failing at their own commits (logs build/logs/red-example-8f10492*, red-idle-f1ccc19*):
    the example file's message held "a cluster setting"; the idle PUT
    answered 200, set true. LDC accepted.
  - Slice 8 docs f95cbc5, 7e16796, e53128c: install.md's cluster
    settings section and Upgrading, the LFS bounds (16 MiB extent fixed
    by the store at this pin, 4,096 pieces at most, inside Dagda's
    tested 50,000; 503 only for a commit that cannot happen now),
    haproxy.cfg, the man page, CHANGELOG 0.2.0. LDC accepted e53128c.
  - The store's claims cap (LDC 01-01, read from code): ClaimDebts'
    2^18 bound is on Dagda's working branch, not 0.8.6; it counts the
    claims kept too, so it is transient unless one commit alone passes
    it, and reaches Ilmarinen as a message only. Asked of Dagda 01-01,
    LDC copied: after 0.9.0's windowed claims, does a never-fits
    refusal remain? If none: the transient one as its own outcome with
    its counts; Ilmarinen answers 503 and logs them, no 422. If one
    does: its own outcome; at the pin the LFS upload's 422 red lands
    first (413 is taken, git_service.cpp:974), naming the piece count
    and the bound, then the fix. Dagda answered 01-01 (by design, not
    built): none remains, since owed claims become one small record per
    commit, so one commit always fits and a full ledger is transient. The
    refusal becomes its own outcome with the fresh and kept counts, the
    bound and the members behind; a NodeOptions bound (named in Dagda's
    red list) lets a test fill it with a few commits. At the 0.9.0 pin:
    red first, the LFS upload answers 503 with Retry-After and logs
    those counts; no 422 is built.
  Next:
  1. One run (LDC 01-01: each red built and run at its own commit and
     seen failing for its reason before its fix counts; logs to
     build/logs/): NodeSettings.TheExampleNodeFileNamesNoClusterSetting
     at 8f10492, the idle case at f1ccc19, then NodeSettings.*,
     ApiServiceTest.*, HttpLfsTest.* and the slice 7 filter green at the
     head; then the whole suite once (expect 14 DISABLED_), the merge,
     LDC told (total, head, log, merge id), the COMPLETED.md handoff.
     The reds are done; the filters run green at f95cbc5 (running).
  2. The admin settings page (open from before).
  Queued after slice 8 (LDC 01-01, with the census paging): fetch's 6 h
  and push's 1 h totals (git_service.h:122-127) become progress budgets
  per window or pack chunk, the idle kept, the totals removed; docs
  state the floor rate (window / budget) and, until then, that the
  totals stand. Red first on stepped time.
  Dagda 0.9.0 (answered 01-01): replication is one object at a time in
  series (presence, copy, durable acknowledgement) in the real store, a
  capability mend beside the large-commit claims: batched presence,
  pipelined copies per lane, batched acknowledgements; red is our
  8,199-piece shape. At the 0.9.0 pin re-enable RefillTest.DISABLED_
  AManifestsDataPiecesAreFetchedThroughItsNameList, unchanged.
  3. Green on the slice 7 filter, then the whole suite once. Tom
  ruled the claims (Decisions, 01-01). How it is built, settled 01-01:
  - LfsValue becomes its own struct (repo/records.h:154, now
    git::PackBytes): length, piece_bytes, pieces, then `manifest`, last,
    so aggregate initialisers stand. Inline: pieces are the data pieces.
    Manifest: pieces are the name list's, whose bytes are the data
    pieces' 32-byte names in order, cut at piece_bytes like any object's
    (a name may span two pieces; capacity is no less than 256*E^2).
  - Encoding: an entry holding a manifest candidate is written at
    version 2, each LFS value after a form byte (1 inline, 2 manifest);
    every other entry stays version 1, byte for byte (red 11 pins them).
    Version 2 is refused for other kinds and with no manifest candidate.
    whole() for a manifest: more than 8192 data pieces, length at most
    the setting's 64 GiB, name pieces ceil(data*32/piece_bytes) and at
    most 8192.
  - lfs_store gains name_lfs (data PackBytes to a value: inline, or the
    name list written then a manifest, the data names kept) and
    read_lfs (a manifest reads the names of the pieces a range covers,
    then their bytes). The upload, the git service's reads and the
    tests use them. AddLfsObject gains `data`, claimed with `pieces`
    by introduced() (repo/shard.cpp:429).
  - The census (copy_census.cpp:160) and refill (refill.cpp:38) read a
    manifest's name list after their walk, as they read pack indexes
    (:142, :135). Purge writes deleted_lfs() over the key
    (shard.cpp:581) and needs no change.
  - SimRepositories gains recut(bytes). AnUploadWhoseCommitThrows
    (http_git_service_test.cpp:1239) recuts at 32 bytes, where 8193
    pieces' name list is itself 8193 pieces, past the bound, so the
    fault stays a defect the guard contains.
  - Reds: 10 (lfs store, 8193 pieces of 1000 bytes stored on node 0
    and read, whole and in ranges, on node 1), 11 (golden version-1
    bytes; a guard, passing before and after), 12 (a manifest whose
    name-piece count or length is wrong is refused), plus a claims red
    (shard test) and census and refill reds for a manifest.
  - Dagda, 01-01 (traced in code, nothing run; largest tested 50,000
    ids a commit): one commit of about 4.2 million DATA claims (64 GiB
    at a 16 KiB extent) is not to be relied on. Causes, in Dagda:
    claims owed elsewhere capped at 2^18 (the commit refused past it),
    prompt owed claims bounded at 32 MiB (late past it), claim_data's
    ranked records per object (gigabytes at that count), and the whole
    claim under one deadline, unmeasured. A cap in Dagda, sent to LDC
    01-01; Dagda holds a red at 2^22 pieces in its plan. Ilmarinen's
    manifest is built to the 64 GiB bound regardless; its tests stay at
    a few thousand pieces, inside every Dagda bound.
    LDC accepted (01-01), with three conditions, in the design under
    "The piece cap". First, until Dagda's fix is pinned, slice 8's
    docs state the 50,000-piece tested figure for small extents and
    how the refusal looks. Second, an oversized commit is refused whole
    with Dagda's evidence, proved by a red if a fixture can lower the
    bound. Third, at the fix's pin, one gate case at 64 GiB and a
    16 KiB extent.
  - Dagda takes the claims mend for 0.9.0. It claims in windows, holding
    64 MiB per commit, and a retry carries on where it stopped. Its red
    at 2^22 uses Ilmarinen's commit budget: 60 s plus 1 s per 1,000
    pieces claimed (4,262 s there). Dagda reports a measured rate over
    1 ms a piece, which then goes to Tom.
  - Finding (01-01, read from code, sent to LDC): lfs_store, a fixed 30
    minutes (http/git_service.h:160) set by no setting, covers the
    piece writes and the commit together. 64 GiB would need 36 MB/s
    sustained. LDC ruled the fix (01-01): bound progress, not the total,
    because a rate is still a cap and any rate is a guess.
    - Each piece write gets a fixed budget, fit for one write of an
      extent to Dagda. A stalled store fails within one budget; a slow
      upload that keeps making progress never fails.
    - The client's side is bounded already by https.idle_ms.
    - The commit gets a budget per attempt: 60 s plus 1 s per 1,000
      pieces claimed. A failed attempt's evidence passes through, and
      the retry resumes by Dagda's rule.
    - Both budgets are constants in the code, each with its reason.
      There is no new setting, and nothing goes to Tom.
    - Reds, on stepped time with no sleep: a stalled piece write fails
      within one budget; an upload that keeps progressing passes the
      old 30 minutes; the commit's budget grows with the piece count.
    - Found 01-01 (read from code), LDC accepted as planned: the LFS
      route's idle, lfs_store + idle (http/git_service.cpp:960), still
      bounds the whole storing over HTTP, since no byte moves meanwhile.
      At the Dannan 0.16.0 pin the route's handler_idle goes to 0, the
      lfs_store option goes, and the HTTP red (outlasting 30 minutes) is
      written in that commit. write_pieces' derived backstop is accepted.
      Slice 8 docs add (LDC): the answer is silent while the object is
      stored, so the site proxy's server timeout must cover the storing
      of the largest object, figured from the per-piece budget.
  Dannan, 01-01: Tom said yes to Exchange::set_idle(milliseconds) in
  0.16.0, after row 10: called before the body is read or the answer
  begun, it replaces the route's idle for that exchange. At the 0.16.0
  pin the git service calls it per request with the snapshot's idle.
  Dannan sends the final signature and its rule for the handler's idle
  first.
  Implementation, read from the code (next, after the red run):
  - MaintenanceOptions takes `directory::CurrentValues settings` as the
    others do, replacing `index_rule` (repo/ already includes directory/:
    purge.h, records.h); repo/snapshot.h gains index_rule_of(ClusterValues).
    maintenance.cpp :240, :421, :728 read it once a run.
  - git_service.cpp: Call gains `values`, read once in call_for (:863);
    :257 index, :638 public_url, :666 the batch's bound, :363 upload_v2's
    limits copy with max_prefixes from values. The upload route (:952-970):
    body_limit 64 GiB (the setting's top), call made first, the 413 against
    call->values. GitServiceOptions loses public_url, lfs_max_object_bytes
    and index.
  - api/service.cpp :503, :539, :845, :949, :1019: public_url from a
    snapshot read once a call; ApiOptions loses public_url; the test's
    limits() at :216 serves it through `settings`.
  - NodeSettings loses https.public_url, https.idle, lfs_max_object_bytes,
    ls_refs_max_prefixes and index (settings.h :90, :93, :104-105, :109);
    git_options.idle stays git's default (the gap above). ilmarinend.cpp
    :429, :451-457 (the extent check goes), :462; the root wires
    `[&cluster_settings] { return cluster_settings->current(); }`.
  - Tests: http_git_service_test.cpp :332-333 and :629-630 (index_rule
    and lfs_max into `cluster`), repo_maintenance_test.cpp :147,
    node_settings_test.cpp :153 (the field is gone; :157 holds the claim).
  Its shape, read from the
  code: directory::CurrentValues, a function returning the snapshot, is a
  `settings` field of GitServiceOptions, ApiOptions and
  MaintenanceOptions, defaulting to git's values as the structs' other
  fields default (the test fixtures set it; the root wires
  `[&cluster_settings] { return cluster_settings->current(); }`, which is
  safe: cluster_settings is never reset, and git answers 503 until the
  shards open after the first read). Each request or run reads it once.
  public_url, lfs_max_object_bytes and index leave the options, and
  v2_request.max_prefixes is taken from the snapshot per request; the six
  leave NodeSettings. The LFS upload route's body limit becomes 64 GiB,
  the handler refusing 413 on a Content-Length past the current value
  (red 8a, with the batch's 413 too). Red 2 is proven on one node in
  ApiServiceTest (its fixture opens the directory on node 0 alone): a PUT
  of ls_refs.max_prefixes 2, the snapshot following on the directory's
  head, and the next ls-refs with 3 prefixes listing every ref; across
  nodes is red 1's, in ClusterSettingsTest. Gap stated in docs/api.md:
  https.idle_ms stays fixed at route registration (before the first
  read), so today it is git's default until Dannan's Exchange::set_idle
  or a per-exchange route idle lands. LDC ruled 2027-01-01 on the 8b
  finding (the upload route answers 411 to a PUT with no Content-Length,
  git_service.cpp:961-962, so no chunked body is read): 8b is "a chunked
  upload is 411 with the value lowered, and nothing reaches the store";
  8a carries the 413 against the current value, plus a stated length
  under the value whose body ends short, refused with nothing stored.
  Accepting chunked uploads is not this finding's work. The extent check in ilmarinend.cpp goes with the field, and
  slice 7's manifest form closes that window before the merge. Docs of the
  node file (install.md :66-82, :164, :228-231; deploy/haproxy.cfg:16)
  wait for slice 8. Nothing waits on another session before the reds:
  - idle_ms: Dannan puts Exchange::set_idle to Tom for 0.16.0; until then
    it is read at start, the gap stated at the call and in the design.
  - The piece cap: ruled (Decisions 01-01), design "The piece cap", reds
    10 to 12. docs/ states one extent size per cluster (Dagda's rule).
  Order of slices, each red first (built and seen failing on a node), then
  the code, then a filtered run:
  1. A move commit: valid_public_url from node/settings to a new
     directory/cluster_settings.h (the node file stops reading the key).
  2. Records and Directory: Setting {variant<u64, string>} as record kind
     13 at `settings/<name>` (records.h); directory/cluster_settings.h holds
     the six SettingSpecs (name, number or text, bounds, default, the
     bounds' text), find_setting, refusal(spec, value), ClusterValues (the
     six, defaults from node/settings.h:35-70) and values_of(map). Directory
     gains set_setting (throws invalid_argument for an unknown name or a
     refused value), clear_setting (remove), settings() (one list of
     `settings/`, most = 6 + 2, skipping settings/shards; an unknown name,
     a refused value or an incomplete page fails the read naming the key).
     Tests in directory_records_test.cpp and directory_test.cpp.
  3. node/cluster_settings.h: ClusterSettings, AwaitShards's machinery
     (await_shards.cpp, 190 lines) that never ends: current() (defaults
     before the first read), trouble(), a ready callback on the first
     finished read, stop() a barrier. Reds 1, 6, 7, 9.
  4. The node file refuses the six keys (red 3); the root wires it.
  5. The API routes (reds 4, 5), docs/api.md, openapi.json.
  6. The consumers read current() per request or run (red 2), the LFS 413
     (reds 8a, 8b), the route's body limit becomes 64 GiB.
  7. The LFS manifest form (reds 10 to 12), ilmarinend.cpp:445's check
     goes, a node under a 16 KiB extent is refused.
  8. The admin settings page.

## 2027-01-01: a deleted repository met by a retry is left alone

Design test 9's second half (the owed-maintenance design; LDC's ruling on
a3). Branch feature/deleted-retry, merged as develop 469e38d. A new test
of the design, not a red of a fault: the code already forgot a retry
whose test finds nothing owed, and the case passed first time.
- 3a56b95: MaintenanceTest.ADeletedRepositoryMetByARetryIsLeftAloneWithNoError
  (repo_maintenance_test.cpp), after ADeletedRepositoryIsOwedNothing.
Gate at 3a56b95: check 0 (352 header blocks, 351 formatted); release,
the whole suite, 1279 passed, 0 failed, 12 DISABLED_ (1278 + the new
case; log build/logs/retry-suite-3a56b95.log).

## 2027-01-01: the repo tests' loose checks made exact (B)

From the repo-tests review (build/audit-5-6/review-repo-tests-{a,b,c}.md),
LDC's rulings of 01-01. Branch feature/review-tests, merged as develop
d029ea8. Gate at 01ab96a: check 0 (352 header blocks, 351 formatted);
release, the whole suite, 1278 passed, 0 failed, 12 DISABLED_ (log
build/logs/b-gate-01ab96a.log).
- b55cd23: tools/ci.sh says why the CMake templates are outside the format
  check. a6cb320: a comment at each of the eight fixed-time waits (b4 and
  the T5 loops wait on Dagda's settle()).
- b9: red d30c243 (StoredRepositoryRunTest, 3 cases; alone 1 passed, 2
  failed as intended), mend 07cbb98 (answer_until_finished, used by run
  and reach_over, in one commit by LDC's ruling); whole suite at 07cbb98
  1278 passed (1275 + 3).
- b6 0b40a03, b7 e0a2791, b11 76dd137, b12 2fdd611: each refusal checked
  for its whole reason; the five suites at 2fdd611, 78 passed.
- b8 3f988e4 (exactly two handlers per stopped call), b5 ae66739 (each
  stored range asked once), b10 103c605 (the census's caller on its own
  io_context); the three suites at 103c605, 31 passed.
- a3 ca1d958: the owed-maintenance and jq designs the code cites, copied
  unchanged from the plan branch. a6 0cec37f: the stop case's comment as
  Dagda 0.8.6 reads (ensure_local takes no caller's deadline; each peer
  bounded at 30 s; run_paced's 60 s bounds each call). a1 4bf14e4: after
  the split's heal, the largest pack, no rolled source, one new pack per
  committed roll. b3 94467f3 and 01ab96a: the five LFS census cases count
  through Dagda's copy count.
- Every tightened check passed on the code as it was: no production
  change. Open with LDC: whether b7's second half is covered by
  LfsStoreTest.AnUploadIsStoredCommittedAndReadFromAnotherNode; a3's
  other half (owed-maintenance test 9, a deleted repository met by a
  retry, untested).

## 2027-01-01: the census deadline on one clock, a cursorless page refused (A)

From the repo-tests review's findings b1 and b2; LDC ruled on each and
accepted every run below. Branch feature/census-deadline, merged as
develop a0995d2.
- A1 (b1: a count answered after the census's deadline was recorded).
  Reds 4701b3d, then 04f4e7b (three local Asked structs shadowed
  -Werror=shadow): 63 passed, 4 failed, the four reds. c16069a: the
  deadline tests drain the fixture's ready handlers (run_ready()) in
  place of Dagda's wall-clock run_paced bound. b46b6ab, the first mend
  (a separate After timer and five stage `ended` guards): 67 passed.
  8493525: one clock by construction, LDC's ruling: the census takes no
  After; its deadline is Dannan's TimeWait on the pack store's time,
  started on the strand; the guards stay as discipline. Without the
  cancel: 66 passed, 1 failed, the intended red (a watcher outlived the
  census, repo_copy_census_test.cpp:439). 5a1d276, finish() cancels the
  wait: 67 passed. Filter CopyCensusTest.*:ApiServiceTest.*.
- A2 (b2: a listing page stopped by its deadline with no cursor was taken
  as the whole). a65895d moves page_of unchanged into repositories.h
  beside Listing. Red ec4b4e7 (RepositoriesPageOfTest, built on pure
  dagda::HeadListing pages): the refusal case red, the cursor case green,
  10 passed, 1 failed. 60ac93c: page_of refuses it, finished false, "the
  listing of <prefix> stopped with no cursor to go on from".
- Gate: the whole suite at 60ac93c, no filter, 1275 passed, 0 failed, 12
  DISABLED_ (1270 before, plus five new cases: A1's TheLastCountAnsweredAfterTheDeadlineLeavesTheCensusIncomplete,
  ACensusNoCountEverAnswersIsToldAtItsDeadline and
  ACensusThatEndedIsToldOnceAndItsDeadlinePassingChangesNothing, A2's
  two RepositoriesPageOfTest cases; A1's fourth red was the existing
  CountsAnsweredAfterTheDeadlineEndedTheCensusChangeNothing, tightened. No
  case left the count: the empty-After assertion was added in 4701b3d
  inside the existing ACensusNeedsItsCollaboratorsAndLimitsOfAtLeastOne and
  removed with its parameter in 8493525). The one file of the 351 outside
  the format check is the CMake template version.h.in, whose
  @VAR@ substitutions clang-format would break; nothing stated that (a
  finding, the comment goes in with B). The merge a0995d2 has
  60ac93c's tree; check 0 there (351 header blocks, 350 formatted), run in
  the worktree. A check first run by hand on a node read 350 files: the
  node's index is another branch's and lacked node_await_shards_test.cpp;
  that file was checked alone (header and format clean) and the check
  rerun in the worktree. Logs: build/logs/census-*.log, page-of-red-*.log.

## 2026-12-31: the copy census counts Git LFS objects (hand check 4)

LDC accepted the cases, with a fifth for paging. Its review of the results
follows Tom's code-query tool day.
- Reds bc47c9d: five CopyCensusTest cases (pieces listed with their counts;
  one object stored apart on two nodes; pieces two objects share listed
  once; every page of a long listing; LFS pieces within max_objects). Run
  red: 13 run, 8 passed, the 5 new failed.
- Fix 0f7f9ff: Repositories::lfs_objects pages the LFS objects as packs()
  pages packs. The census lists each live candidate's pieces as
  StoredKind::lfs_piece after the pack indexes, at the same head, skipping
  deleted_lfs, and counts them as it counts pack pieces. copy_census.h and
  docs/api.md say so.
- Test correction 8cc9b17: the two-node case first committed the writes one
  after the other on a connected cluster, and listed one candidate's pieces
  (21 of 22). It now writes on two sides of a split and asserts node 0
  holds both candidates before the census. Rerun: 22 of 22.
- Gate on 8cc9b17: check 0 (351 header blocks, 350 formatted), release
  1270 passed, 0 failed, 12 DISABLED_ (1265 before, plus the five). Merged
  as develop 4a9d5c3. Logs: build/logs/census-lfs-*.log.

## 2026-12-31: the admin contract test, and the API JSON finding's reds

LDC read every log and accepted or verified each.
- feature/admin-contract 6a1cbc6, merged as develop 7e3fc5c:
  - admin/test/node.ts starts one real ilmarinend as an operator would.
  - admin/test/contract.test.ts reads it with IlmarinenApi. /api/v1/user
    passes. Seven it.fails cases name the Dannan 0.16.0 pin.
  - tools/ci.sh admin builds ilmarinend first.
  - Red (markers off): 7 failed, 10 passed, each "did not answer JSON".
    Green (as committed): 10 passed, 7 expected fail. Both ran on the
    neptune rerun, each log opening with its host and commit.
  - Gate: check 0, release 1265 passed, 0 failed, 10 DISABLED_.
- The API JSON finding, feature/api-not-found 39b4546, merged as develop 2aaf1ae:
  - Two ApiServiceTest cases were watched red on 2cf4357. The core answered
    text/plain 12 times: "nothing is here" 6 times, "the method is not
    allowed here" 6 times. Status and Allow already pass.
  - Both cases are held as DISABLED_ until the pin.
  - Gate: check 0 (351 header blocks, 350 formatted), release 1265 passed,
    0 failed, 12 DISABLED_.

## 2026-12-30: the catch-up bound and the await retry, watched red

All on neptune, 2 cores, nice 19; LDC read the logs and accepted each.
- Catch-up bound: mutant 8bd1ff9, whole release suite, 1259 ran, 1249
  passed, 10 failed, 10 DISABLED_ (the new ServeTest case at 60597 ms
  and nine others); on feature/catch-up-bound 4cda6df those ten pass,
  the new case in 611 ms. Gate on 4cda6df (cold, jupiter): check 0, release
  1259 passed, 0 failed, 10 DISABLED_. Merged: develop fa6687a
  (await-retry), c1d1016 (catch-up-bound).
- Await retry: on 75d60a7 four AwaitShardsTest cases fail, and
  NodeSettings.TheShardCountsRetryIsBounded passes, because the commit
  carries the parsing whole. Mutant 5433a43, with the refusal removed,
  makes it fail at node_settings_test.cpp:157. On 2fe6db4: check 0, release
  1264 passed, 0 failed, 10 DISABLED_.
- Both mutant branches are deleted locally; neither was ever pushed.

## 2026-12-30: no real-clock waits, and fixtures in the daemon's stop order

feature/ioc-waits at b5505d6, merged as 2db747b and pushed.
- LastHolder waits through a TimeWait on its TimeSource, and its tests
  step a SteppedTime once, with no spin (e8c5779).
- The IoC check gained three patterns: real-clock wait, mutable static with
  template arguments, and mutable global (0bf4d3b). It was red on 0928c1d
  for last_holder.h:58 only.
- The DISABLED_ ref case reads each node once at the bound, and its failure
  names the deferred count (72fd726, c084e65).
- The first gate on c084e65 crashed in
  MaintenanceStopTest.ARunAskedForAfterAStopIsAnsweredAndCallsNothing.
  ASan found a heap-use-after-free: a fixture pool was destroyed before the
  base fixture's stores, which still held a queued lease join. b5505d6 makes
  the order structural, as LDC ruled. The pools and contexts the stores post
  to are declared before the nodes or kept; the destructors stop the packs,
  then the nodes, then join. This covers SimRepositories, PackStoreTest,
  MaintenanceStopTest, MaintenanceTest's Stepped holders and LfsStoreTest.
- Gates on neptune: ASan of MaintenanceStopTest.*, PackStoreTest.* and
  LfsStoreTest.*, 24 passed; check 0 (350 header blocks, 349 formatted);
  release suite 1258 passed, 0 failed, 10 disabled (1257 before, plus
  LastHolder's case).

## 2026-12-30: the rules gate's replication cases, merged to develop

feature/rule-cases at 968101e, merged as 3761672. It carries the index offer
mend and the ControlStore port, deadline answers that name their stage, the
TimeWait in the pack store, the IoC timer pattern, R1a's cut-off cases
(DISABLED_ until Dagda 0.9.0's bounded offer) and the node-away case split as
LDC ruled: what a node missed is paid once it returns (enabled, green), and
every node answering the ref of a push made while one was away
(DISABLED_, waiting on Dagda's G9). Release suite on the build node: 1257
passed, 0 failed, 10 disabled.

## 2026-12-28: the recovery plan, draft 3

Draft 2 of `2026-12-28-recovery-and-completion.md` was checked against its
sources and rewritten. No product code; no build or test was run, so there are
no gate counts. What the check changed most: `feature/cluster-model` cannot
merge before Dannan 0.16.0 is tagged, so work is divided by whether it needs
the new contracts; `feature/ilm-rest` and five others were already on `develop`
under other commits; the accepted index and pack-bounds designs were in no
step, and the scale gate needed them; the limits a user meets were missing;
Dagda's collection design exists. The findings, 36 of them, are in
`ACTIVE.md` at 340aabf.

## 2026-12-27: the reader of what the heads name, proven on a throwaway cluster

Two daemons of the installed 0.1.3 binary on loopback, 3 repositories, 9 pushes, and head files made
by Dagda's own `Replica`. The state directories were the same before and after a walk with the
service stopped (contents, times, modes). All 18 spaces whole on both nodes. A proposal never
accepted, two accepted heads and a truncated history gave exactly the ids expected (624, 938, 312);
a tree node removed from a copy of the store was named missing and the walk incomplete. Time and
memory on a store of live size are not measured.

Found by it: the first node alone held two directory tree nodes, of commits 2 and 3 of 9, since
superseded; the second has no record of them. Most likely it joined after those commits (not
traced). A single copy alone is no sign of a loss.

## 2026-12-27: what is out in Dagda ends at the stop, merged to develop

feature/stop-calls 3f33e23 merged as a41c371; its tree differs from the one tested only by the CI
workflow and CONTRIBUTING.md; `tools/ci.sh check` passed. `limit::CallsOut` ends each call of
`Directory` and `Repositories` at the stop and begins none after it; a commit cut so is answered as
not known, which a push reports as unconfirmed; the daemon stops both before the pack store.
Whole suite 1255 passed, 0 failed, 4 disabled (g++ Release); the 15 stop tests under ASan and
UBSan without a report. Every one was seen red.

The last, `DirectoryStopTest.WhatTheStoreAnsweredIsHeardOnceItHasGoneAndReachesNobody`, had ended
by signal 11 on the stop that does nothing. Under ASan (`stopasan`) that is a use after free: the
store's late answer runs the directory's next step, which reads Dagda's `Context` after
`Node::stop()` has freed it. It is the fault the stop mends, not another.

## 2026-12-27: the README's one limit, red and green (`readme1`)

feature/step-deadlines eb7ed05, g++ Release. Red, with a limit that gives every step the whole:
`ApiServiceTest.AReadmesRepositoryIsReadInOneLimit` fails at the meta's look-up, given 600000 ms
where 599200 were left. Green: 14 passed, 0 failed. It had failed on good code by the test's own
fault: a load's limit runs on the pack store's clock, which was not the recorder's. The daemon has
one clock. The whole suite was not run again since `shards1`; only tests and their fixtures changed.

## 2026-12-27: each reader of a pack piece has its own limit, on feature/cluster-model

`piece1`, g++ Release: the three `SharedPieceTest` tests red on 6532b70, one process each; on
2716ba1 those and their neighbours green (21), then the whole suite: 1304 passed, 0 failed, 4
disabled. The pack store's stop (0d396bc) is in that run too. Sanitizers not run on this branch.

## 2026-12-27: the CONTROL ids of every live node counted

Read only, one node at a time, 22:32Z (LDC's order): the record headers of every control store
pack to its end, and the loose files' names. Every header good, no pack moved, no remove record on
any node. Held means recorded; no contents were opened. 92706 ids in all: on four nodes 47456, on
three 44126, on two 47, on one 1077.

| Node | Held | Missing | Held here only |
|---|---|---|---|
| forge1 | 92367 | 339 | 890 |
| forge2 | 91682 | 1024 | 77 |
| forge3 | 91719 | 987 | 110 |
| forge4 | 47605 | 45101 | 0 |

- forge4: 44388 of its missing ids were first put before its own first put (2026-12-19 19:01Z). Of
  the 713 later ones 4 are on all three others and 698 on one node.
- forge1 lacks 147 the others all hold, all first put 2026-12-26 between 18:00Z and 20:00Z.
- The single-holder ids run from 2026-12-02 to the day itself, the largest 20 kB.

## 2026-12-27: the small node restarted, drained; the six control objects found

- forge3 out of its own proxy and the others' backup lists, no request open, restarted once at
  22:19Z on the same 0.1.3, healthy 23 s after, a push and a fetch proven straight to it and by its
  public address, then put back (Tom's yes in the console). Before: 179419 cancelled speculative
  waits, 443904 kB resident, 88288 kB in swap. After: 0, 139904 kB, 0. An hour on (23:20Z), read
  once: 0 cancelled, no class waiting, 240832 kB resident, 656 kB in swap, 27675902 bytes of the
  ledger not reclaimable, up from 18551463 at 22:29Z.
- The six CONTROL ids forge2 could not fetch on 2026-12-06 and 2026-12-10: the record headers of
  every control store pack read on each node, read only (Tom allowed it, through LDC). Each id has
  one put record on forge1, forge2 and forge3 and no removal; forge4 has none. Every pack read to its
  end, every header's checksum good (62, 63, 62 and 32 packs on forge2, 1, 3, 4). The bytes
  themselves were not opened. No loss.

## 2026-12-27: hosted CI runs the suite under ASan and UBSan

feature/hosted-asan ad89b58, merged to develop as 3ca0de1. Its own hosted run passed whole:
check, release, clang, coverage, admin, and the new asan job: 1238 passed, 2 skipped, 0 failed,
4 disabled, no report. The two skipped (`CliJq`, deep stacks) skip themselves only in an
instrumented build. Until this, no hosted job ran a sanitizer, though the rules counted on it.

## 2026-12-27: the shard's limit tests, red, green and whole suite (`shards1`)

feature/step-deadlines a509da1, g++ Release. Red, with a limit that gives every step the whole:
the three tests failed, a batch's look-ups and a creation's commit at the shard's step. The
README's failed at the directory's too, and its shard clause proved nothing (below). Green: 17
passed, 1 failed; whole suite 1254 passed, 1 failed, 4 disabled. The one is
`ApiServiceTest.AReadmesRepositoryIsReadInOneLimit`, the test's own fault: it held a load's
caught-up question, bounded at 5 s on purpose, to the request's whole remainder.

## 2026-12-27: the other stop tests seen red, one process each (`calls2`)

feature/stop-calls 3f33e23 with a stop that does nothing, g++ Release: the four
`RepositoriesStopTest` and `HttpGitServiceTest.ARequestHeldOnTheStoreLetsTheServiceGoAtTheStop`
failed as wanted (calls answered by the store after the stop, a call made after it not
answered, the service still held). `DirectoryStopTest.WhatTheStoreAnsweredIsHeard...` ended by
signal 11 again; run on another node it failed by its assertions and did not crash.

## 2026-12-27: the directory's and shards' stop, whole suite (`calls1`)

feature/stop-calls 3f33e23, g++ Release: the 15 stop tests passed; whole suite 1255 passed,
0 failed, 4 disabled (develop's 1240 and these 15). Red, with a stop that does nothing: 8 failed
as wanted (four `CallsOutTest`, four `DirectoryStopTest`), then signal 11 in
`WhatTheStoreAnsweredIsHeardOnceItHasGoneAndReachesNobody`; the tests after it were not reached.

## 2026-12-27: the stop of the directory's and shards' calls under ASan (`calls-asan`)

feature/stop-calls 3f33e23, g++, RelWithDebInfo, ASan and UBSan, Dannan 0.14.2 and Dagda 0.8.6
built instrumented from fresh clones: the 15 stop tests passed, no report from either
sanitizer. Among them, in both classes, the store's answer heard once the store has gone
(`WhatTheStoreAnsweredIsHeardOnceItHasGoneAndReachesNobody`). Only these tests ran, not the suite.

## 2026-12-27: the live line's fixes on develop, each step's deadline proven (`limits1`)

feature/live-fixes afe5fcd, merged to develop as af73d17 (the same tree), g++ Release: 1240
passed, 0 failed, 4 disabled, the IoC check among them; `tools/ci.sh check` passes. Every fix
of 0.1.3 is in, its version commits left out.
- The directory's register calls go through a port, `DirectoryRegisters`, with Dagda's adapter
  `DagdaDirectoryRegisters`, wired in the composition root.
- The first break run (`breaks`) had shown two of the three limit tests tried insensitive:
  they passed with the last step given a fresh whole limit, because an earlier step used the
  budget up first. The limit tests of the directory's calls now read the deadline each step
  was given, from a recorder in front of the store.
- Red, every step after a call's first given its whole limit: 28 of 28 failed, each naming a
  later step given too much or begun past the limit. Green: the same 28. The filter also caught
  `ABodySentAByteAtATimeIsRefusedAfterItsLimit` by its name; it is no part of this proof (a
  body trickling in is answered 408 at the body's own limit), and passes either way.
- Not run on this commit: clang, ASan, TSan, fuzz. Three tests that touch the shard's and the
  pack store's calls still use a moving clock; their recorder is on the plan.

## 2026-12-27: the pack store's stop on the cluster model (`index2`)

feature/cluster-model 0d396bc, against the trial prefix, g++ Release: the two named tests,
`PackStoreTest.AStopEndsWhatIsOutAndItsWorkNotBegunReachesNoStore` and
`...EveryCallAfterAStopIsAnsweredThatTheNodeIsStopping`, 2 passed, 0 failed. Not seen red
again here: the pick's red was seen on feature/live-fixes. The suites around it have not run
on this commit.

## 2026-12-27: an index is written only once its packs are read (`index1`)

feature/cluster-model 12b4158, against the trial prefix, g++ Release, warnings as errors:
1299 passed, 0 failed, 4 disabled. A build wrote its multi-pack index into the control store
before reading the packs, so one that then failed left an index there that nothing names. It
now reads the packs, then writes both indexes. `ABuildThatCannotReadItsPacksWritesNoIndex`
failed on the old `maintenance.cpp`, on all three nodes, for that reason. Two more tests hold
that an index only one node holds is not named. On develop the old order stands until this
branch merges.

## 2026-12-27: a stop waits for its requests before the store (`stop1`)

feature/live-fixes e648b39, `tools/ci.sh release`, g++ Release: 1240 passed, 0 failed, 4
disabled. The whole run before it (65d5826) ended on signal 11 after 607 passes, in
`HttpGitServiceTest.AFetchAsksForABuildOfTheIndexesOnlyOnceOneIsDue`: a handler run in the
store's closing drain let go of the git service, whose schedule stood on the test's own io
context, already destroyed. The daemon could meet the like: its stop never waited for a
request still open after the drain. The order now (LDC: reverse order of making): the
listener closed, the open requests cut, the pack store stopped, a wait of at most 10 s until
the last holder of the git and API services lets go, the store stopped, the pool joined, the
store destroyed. Past the bound it logs what still holds on, stops the store, looks once
more, and ends the process with a failure only if something is held still. Red with the store
stopped first and the service's token dropped: `SlowPushTest.ARequestCutAtTheStop...`,
`NodeLastHolder.TheStoreIsStoppedOnceTheServicesHaveGone` and
`...AServiceThatOnlyTheStoresStopLetsGoIsWaitedForAgain`. No test drives the daemon's own
`on_stop`: the rehearsal before the move does.

## 2026-12-27: the cluster model's whole suite, and a lost pack in a repack (`model5`)

feature/cluster-model ac51425, against the trial prefix, g++ Release, warnings as errors:
1291 passed, 0 failed, 4 disabled. A pack whose index is here and whose bytes are lost ended
every repack of its repository, unnamed. A run now leaves out, and names in a warning, a pack
it finds lost, keeps its record, and goes on with the others; a pack only out of reach ends
the run by name. The four `RepackLostPackTest` all failed on the old `maintenance.cpp`, for
that reason. Both of LDC's conditions for the branch (the crash traced, the whole suite on the
committed tree) are met. Today's adapter never answers "lost"; the new line's can.

## 2026-12-27: a serving answers once its reads are back (`serve1`), and the limit warnings (`warn1`)

Both g++ 14.2.0 Release, on branches not yet merged; named tests only, no whole suite.
`serve1`, feature/live-fixes 6c391db: on the old `serve.cpp` and `push.cpp` the three
`ServeReadsTest` and two `PushTest` failed (the second `finish` then crashed), and the test of
one who may force passed, as expected; on the tip 6 passed. Its whole suite was stopped by
hand, as it would have met the known crash of the stop's order. `warn1`, feature/limit-warnings
cc74f6d: 45 passed; with the code that never warns 24 failed, 21 passed.

## 2026-12-27: a push by one who may force reads nothing back, on 0.1.3's code (`live013`)

On 620282c, g++ Release, develop's pins of that line: 8 passed, 0 failed. `PushReadsBackTest`'s
two (one who may force reads nothing of the pack back; the control, one who may not, does) and
the six `PushTest`. LDC's condition for no 0.1.4 is met.

## 2026-12-27: the rewritten histories are on the forge

All four repositories, one at a time by LDC's order, each pusher's pack repacked first and
the next push held until our word that the index build had ended. The last was dagda's: 188
refs in one atomic push, 9.68 MiB, 16:34:48Z to 16:35:01Z; one index build 20 s after it, on
one node; all four nodes active and idle at 16:38Z; two slow-answer warnings, no error. The
control stores grew by about 3.0 MB each over dagda's push.

## 2026-12-27: the cluster model's branch, built and committed

feature/cluster-model a12b597, against the trial prefix, g++ Release, warnings as errors.
`model3`, the whole suite: 1272 passed, 8 failed, 4 disabled. `model4`, the suites the mends
touch: 108 passed, 0 failed; the whole suite was not run again. Three of the eight were the
product's: a lost pack was not named by an index build, a refused fetch or the README's 503.
Five were the tests'. Every new test was seen to fail on a deliberate break; the last broken
tree also crashed (signal 11) in the push-limit test after its check had failed. Traced since
(gdb, one run): with the refusal broken, the test finished one push three times, and an earlier
finish's end reset the spool a later one's check was reading. A push now refuses a second
`finish`, so the mended code cannot meet it.
A push limit that is not positive is refused as the caller's mistake, with its own test.

## 2026-12-27: the rewritten history is on the forge

One atomic push, 14:14:28Z to 14:14:31Z, each ref leased against what the forge held: 22
branches forced, one moved forward, the tag 0.1.3 new; nothing deleted, and the forge had no
ref that GitHub lacked. 21 of the 22 stood at the old ids recorded at the rewrite, the last
at an ancestor of its own. Tom's choice, through LDC: "GitHub now, forge after 0.1.3". The
pack was 3821 KB after `git repack -a -d -f`, against 3828 KB for the old history. All 38
refs read back equal; the index build ended 5 s after the push; a fresh mirror clone has 38
refs and 7698 objects, and git fsck is clean. Each node's control store grew by about 0.87 MB.

lir-develop-cluster went first (LDC's push, 14 refs): its index build ended 3 s after it, and
each store grew by about 1.03 MB.

## 2026-12-26: what a read costs by pack count

**What a read costs by pack count** (`packcost`, 2026-12-26, once, g++ Release, a
simulated cluster, packs of one object, no multi-pack index naming any): at 1, 1000,
4000 and 8000 packs a cached load takes 14, 23, 57 and 129 ms; a find in the oldest
pack 0.07, 26, 253 and 819 us; a fetch of 9 objects 0.8, 2.2, 13 and 27 ms. Nothing
here argues for the 4096 bound. A find is dear only while packs are unnamed, so (g)
watches the count of unnamed packs too. LDC has the figures.

## 2026-12-27: 0.1.3 tagged

Annotated tag 0.1.3 (dc59109) on 620282c, the commit installed, pushed to GitHub. It is not
on main: the live line and main parted before 0.1.0, and a trial merge had 64 conflicts. Tom
chose the tag alone, as for 0.1.2. The breach lines were read again first: pack_store.cpp
272, 317 and 375 are ours, heads/control_node_store.cpp:33 is Dagda's own file.

## 2026-12-27: 0.1.3 installed on the four live nodes

13:44Z to 13:52Z, one node at a time, binary and Dannan 0.14.2's library together, a
10-minute revert armed before each change and disarmed after its proof. Each node: healthy 4
to 9 s after its restart, the running daemon's binary and loaded library read by hash, 4/4
replicas, a push and a fetch by the real git, a fresh login, no restarts since. All four now
load Dannan 0.14.2; two had loaded 0.14.1.

Seen in the logs, neither new: slow-answer lines between nodes for some seconds after a
restart; and on forge3 "owed copies: compaction failed, the journal kept", which 0.1.2 logged
there too. It is known, harmless (the old journal is kept) and mended since Dagda 0.8.5.

## 2026-12-27: AthenaSIP clones whole from the live forge

Through forge1, the first node on 0.1.3: 52 refs, 11426 objects, fsck clean, 4 s. Every one
of GitHub's 51 branches and tags is there at the same id; the one more is a dependabot branch
GitHub no longer has. Its index build, which always failed on 0.1.2, ended well. The "68
branches and tags" noted earlier counted 17 peeled tags. forge1 was healthy about 9 s after
its restart, forge2 about 6 s, each back with 4/4 replicas, a push and a fetch proven.

## 2026-12-27: a full repack before the forced push mends the slow clone

`clone015`, once, on the same node and core count as `clone014` below; every ref right.

| Dagda, rewritten | `git gc` (`clone014`) | `git repack -a -d -f` (`clone015`) |
|---|---|---|
| pack to push (old history: 21498090 bytes) | 116668871 bytes | 8447123 bytes |
| data store growth | 90900330 bytes | 6562260 bytes |
| full clone, index ready | 15953 ms (2470 ms daemon CPU) | 6908 ms (970 ms) |
| old history's clone, same run | 6346 ms | 6313 ms |

git alone, no daemon: old history 6340 ms, rewritten and repacked 4823 ms. The poor pack
caused the growth and nearly all the extra time. Not measured: why the forge takes about
2.1 s more than git alone on the repacked history.

## 2026-12-27: a plain gc does not shrink a rewritten repository

`clone014`, once, one core of a build node, 0.1.3's code, Dagda. `git gc` reuses the deltas
already in a pack, and the rewrite's, from fast-import, are poor: 116671966 bytes before it,
116668871 after, 21498090 for the old history. The forced push grew the data store from
21497491 to 112397821 bytes. Clones with the index ready, every ref right: old history
6346 ms (470 ms daemon CPU), rewritten 15953 ms (2470 ms). This node was slower than
`clone013`'s, so the two runs' times are not compared. This repository's own rewrite shows
the same: 3.5 MB of packs before, 10 MB after. Whether a real repack mends the clone is
`clone015`'s question.

## 2026-12-27: 0.1.3's whole suite, release and sanitized

620282c, on a build node, g++. Each run: 588 tests from 91 suites, 587 passed, 0 failed, 1
skipped (`DirectoryTest.MembersAreListedInPages`).

| Build | exit | test time | sanitizer reports |
|---|---|---|---|
| release | 0 | 688 s | - |
| ASan and UBSan, Dannan and Dagda instrumented too | 0 | 875 s | 0 |

Not run: ThreadSanitizer, clang, fuzz. Not proven: a stop during an index build that is
mid-write, and the daemon's own order of stopping.

## 2026-12-27: why a clone after a forced rewrite is slow

`clone013`, once, on one throwaway node, 0.1.3's code, Dagda's 206 refs (20648 objects,
8397 of them new in the rewrite). Every clone had every ref right.

| Full clone | wall | daemon CPU |
|---|---|---|
| old history, index ready | 4157 ms | 460 ms |
| at once after the forced push, no index for it yet | 33111 ms | 46390 ms, the build's included |
| rewritten history, index ready | 11093 ms | 2770 ms |

The rewrite is outside the index until its build ends, so the clone walks history, and
shares the processor with that build. In `whole013` the clone began 6 s before the build
ended. Peak memory 509 MB, clone and build together. The data store grew by 88 MB for the
rewrite against 21 MB for the old history: the test's rewrite came from fast-import and was
never repacked, which is the likely reason the last row is slower than the first (not
measured apart).

## 2026-12-27: this repository's history rewritten on GitHub

Machine and node names, private addresses and home paths are out of every branch and
commit message, by `git filter-repo --preserve-commit-hashes` on a fresh mirror. 1297
commits before and after; a scan of every ref's changes and messages finds none left. 22
branches moved, each pushed with a lease on its old id; main, 0.1.0, 0.1.1, 0.1.2 and the
other 11 branches did not. GitHub's 37 branches and tags match the mirror. On develop only
this file, ACTIVE.md and one example address in `admin/test/stand.ts` differ. The admin's
step passed once from the rewritten develop: 9 tests. The C++ suite was not run again, as
no C++ file differs there. Without that flag filter-repo also rewrites ids quoted in
messages, which moved seven clean branches in a first, local try.

## 2026-12-27: 0.1.3's first sanitizer run failed, and its mend

`asan013` on e4146f7 stopped at test 186 of 588, by UBSan, in
HttpLfsTest.BoundsContentTypesAndTheLocksApi's teardown: a connection's timer looked at
the fixture's own time after it was destroyed. develop's mend (c694959) had not been
brought over, and three more fixtures' times had the same fault. 620282c puts them in a
first base, destroyed last. Test files only. Its whole run is `asan013b`.

## 2026-12-27: 0.1.3 takes whole repositories and forced rewrites

`whole013`, once, on one throwaway node; every ref right, fsck whole, no warning logged.

| | AthenaSIP, 56 refs | Dagda, 206 refs |
|---|---|---|
| old history pushed | 5814 ms | 8462 ms |
| rewritten, one forced push | 2806 ms | 16615 ms |
| full clone after it | 6263 ms | 39206 ms |
| an old clone's fetch | 2176 ms | 17296 ms |

Peak memory 365 MB. The same node took both, so Dagda's stores start from AthenaSIP's: data
140.5 MB and control 5.4 MB at the end. An old commit was still served by its id in both.

## 2026-12-27: 0.1.3's clone and fetch figures

`cost013`, once for each version on a throwaway node: 0.1.3 took all 56 of AthenaSIP's
branches and tags, one a push; the full clone passed fsck with every ref right, and all 39
branches could be fetched alone; no warning in its log; peak memory 160 MB. 0.1.2 refused
55 of the 56 pushes ("a chain past max_delta_depth"), so its AthenaSIP rows compare with
nothing. Figures: `2026-12-26-release-0.1.3.md`. An idle daemon's stop took 15 s in both,
the grace it serves on for before its listener closes. A first run measured nothing: the
script removed the binaries it was to run.

## 2026-12-27: 0.1.3's code whole, its suite green

The five branches (index tests, census, maintenance stop, pack store stop, whole-request
limits) merged into feature/index-due-settings, 1fa6e90. `tools/ci.sh check` passes.
`tools/ci.sh release` once (`suite013`; g++ 14.2.0, warnings as errors, Dannan 0.14.2,
Dagda 0.7.0): 587 passed, 0 failed, 1 skipped (DirectoryTest.MembersAreListedInPages, as
before: it waits for Dagda's clock in Registers::list). No sanitizer has run on the merged
whole, only on the census and pack store stop tests alone. The number is still 0.1.2.

## 2026-12-27: one limit over each whole request

feature/whole-deadlines, for 0.1.3: sign-in, access, a repository by its path, a user and
its name, the REST API's reads, writes and body, init, the wait for the shard count, the
LFS batch and download, and a push's and an LFS upload's slow finish. g++ Release,
warnings as errors, each new test in its own process. The whole suite is owed by 0.1.3.

- Mended code: every test of the files touched, 145 passed, 1 failed. The one, the LFS
  upload that stops, sent less than one 64 KiB piece: the test's fault. It sends whole pieces
  now: green, and red over the old code (cut off, not told 408) in `deadline3`.
- Over the old code, red each on its own fault: 16 (8 in `deadline1`, 7 in `deadline2`, 1 in
  `deadline3`).
  Three pass there as they should: the two in-time cases and the value's own test.
- A repository made is answered made when its owner cannot be read: red over a planted 503
  (503, wanted 201), as the old code's own limits never let that read run out.
- Nine reds of `deadline1` proved nothing (the tests' fixtures, and a name's spelling) and
  were not counted; their mended tests are in the counts above.

## 2026-12-27: the pack store ends what it has out when the daemon stops

feature/pack-store-stop, on the maintenance's stop, for 0.1.3. `stop2`; the whole suite is
owed by 0.1.3 itself.

- g++ Release, warnings as errors. A stop that does nothing: both tests red. A stop that
  lets queued work go on: the first red on its own assertions (an index written, a peer
  asked, after the stop); the second hung to its limit with no assertion failed, so it
  counts as red only on the first break. Its likely cause, Dagda 0.7.0's unbounded
  `ensure_local`, is read from the source, not traced. Mended: 30 passed.
- Under ASan. The pool destroyed before the store has stopped: a use after free, in a late
  answer's timer. In the daemon's order: 8 passed, no report.
- Not proven: a build stopped in the middle of a write (it waits on Dagda's bounded calls),
  and the daemon's own order of stopping, which has no test.

## 2026-12-26: a copy count answered after its census ended changes nothing

feature/census-late-answer 72c03bb, for 0.1.3. The fault that ended two live daemons.
Each test in its own process; the whole suite is owed by 0.1.3 itself.

- `census1`, g++ Release: both red (SIGSEGV) on the live source; mended, 8 passed.
- `census2`, under ASan: both red, SEGV at 0xd0 in the zero page; mended, both passed.
  No use-after-free was reported.

## 2026-12-26: the maintenance stops before its pool is joined

feature/maintenance-stop fbd7b37, for 0.1.3. `stop1`, g++ Release, warnings as errors,
each red test in its own process; the whole suite is owed by 0.1.3 itself.

- As in 0.1.2 (the run neither counted nor waited for): all five red, "the pool was
  joined with the run still out"; then two SIGSEGV, one abort, one hang to its limit.
- No useful bound, the run going on past a stop, the queue kept: all five red, each on
  its own assertion.
- Mended: `Maintenance*`, **21 passed**.

## 2026-12-26: 0.1.3's index tests, each red on its own fault, then green

feature/index-due-tests 3a8bfea, on cbcc19b: a stale pair of indexes never gives a
wrong answer to a push, a v0 want or a fetch, and equal pushes do not each write the
pair again. g++ Release, warnings as errors, filtered runs; the whole suite is owed
by 0.1.3 itself.

- `next2` (9b9cb73): green, 155 passed. On tree A all four red, but EqualPushes only
  because the planted fault stopped the builds; on tree B one red, then a crash hid
  the rest: the test left its build running on an io context that had gone.
- `next3` (3a8bfea, which waits for that build): tree B, each test in its own process,
  four red on their own assertions (EqualPushes: 705866 bytes against a bound of
  195420, on "a build for every push"); then the four green.

## 2026-12-26: 0.1.2, the control store's cap, live on all four nodes

The forge had refused pushes since 18:56Z: one node's control store was full at
4 GiB, two others within 4 MB of it. The cap was Dagda's default, which
`store_options` never set. It filled because nothing in it is ever removed and
the maintenance after each push writes the whole repository's two indexes again
(1760 builds on the full node in under three days).

- `storage.control.limit`, default `storage.data.limit`: cb05800, version 83f5ad2,
  on 22644a2, the commit that ran live (Dagda 0.7.0). g++ Release, warnings as
  errors: the test red (1 failed, 9 passed), then the whole suite, **543 passed**.
- Installed 20:21Z to 20:26Z, one node at a time, the binary only, each with an
  armed revert disarmed after a push and a fetch were proven through it.
- Tag 0.1.2 (object efea137a on 83f5ad26) is local until pushes are released. It
  is no successor to 0.1.1, which stands on Dagda 0.8.5; no package is made of it.
- It frees no bytes: the shrink is in ACTIVE.

## 2026-12-26: the plugin's API side, built and green

feature/plugin-api b3cc1f5, local: the manifest, health and allowed origins,
Lugh's sign-on for the plugin's routes, the changelog under 0.2.0.

- Against the trial set of Dannan, Dagda and Lugh, g++ Release: red first, 27 of
  66 failed as intended (2026-12-25); then the named tests with Lugh, 65 of 65;
  `check` 0; the whole suite with Lugh, **1183 passed, 4 disabled**. Without
  Lugh it builds and its 63 named tests pass; its whole suite was not run, nor
  clang or a sanitizer.
- A space that has only been founded reads finished, with no value, at
  generation 1: its genesis record's (Dagda's answer). Generation 1 with no
  value means empty and never written, not a write seen.
- The trial itself was stopped by Tom that day; nothing was mounted.

## 2026-12-25: pack bounds step 2, a pack resolved over tables

feature/pack-bounds d23cc2a, local. The scanner, the resolver and the received
pack go through the spool's tables, so a push's memory no longer grows with its
objects; the tables are removed on every way out.

- **The push fault, mended here.** A thin pack with Z a delta by id on Y, and Y
  one on X, when the repository holds Y: the old resolver could take Y as an
  outside base and append it to a pack that has it, and the push was refused
  ("pack index: the same id twice"). Shown on ebd8bb7 through `ReceivedPack`
  (13 of 14 passed, that one failed); by reading, in 0.1.1 and the live build
  too. Git's `unpack-objects` takes such a pack (2.47.3 and 2.56.1);
  `index-pack --stdin --fix-thin` refuses it in 2.47.3 and takes it in 2.56.1;
  with `--strict` both refuse. Tom, through LDC: no change to 0.1.x.
- g++ Release, warnings as errors: over stand-ins 21 tests failed as they
  should, 2 new ones passed (seen red in step 3's run); then the whole suite,
  1170 passed, 4 disabled, the million-object push left out. `check`, fuzzing
  of its own and the sanitizers not run.

## 2026-12-25: owed maintenance is never lost (386cde4), develop is 0.2.0 (d5cc707)

Law 2's gap 3, `2026-12-25-owed-maintenance.md`: `repo/maintenance_schedule`
reads what each repository is owed at a node's start, after its queue overflowed
and daily; a failure is tried again after 1, 2, 4 and 8 minutes, then parked and
shown by the peers check. The purge has the same retries. Pushed to both
remotes, with 5a8b045, 3a18f8e and fb3a947.

- g++ Release, warnings as errors: named tests 102 passed; `check` passed; the
  whole suite, once, 1167 passed, 0 failed, 4 disabled. No clang or sanitizer
  run on it. d5cc707 changes version text alone and had no run of its own.
- `PurgeTest.StopWaitsForAStepInFlight` hung in an earlier run: the fixture
  stepped the simulated world on a second thread while a stop waited. The bodies
  now run on the test's own thread (`test/fixtures/held.h`), and
  `StopTest.TheSeamRunsTheBodiesOnTheTestsOwnThread`, seen red by hand, pins it.

## 2026-12-25: pack bounds, step 1 (ebd8bb7, feature/pack-bounds)

`2026-12-25-pack-bounds.md`, step 1: `repo/spool_table` (fixed-width records
read and written by call), and `spool.reserve_bytes`, 1 GiB unless set.

- Named tests, Release, g++ with warnings as errors: red 33 passed, 12 failed;
  green 45 of 45. The three that had passed red were seen red by hand.
- The whole Release suite, once: 1150 passed, 4 disabled; `check` passed. Left
  out: `PushTest.APushOfMoreThanAMillionObjectsIsCommittedAndServedElsewhere`,
  red until step 3.
- No clang or sanitizer run on it.

## 2026-12-25: 0.1.2's gate, from 34ff020 to 8f68847

- **34ff020**: check; release (g++, warnings as errors) 1124 passed, 0 failed,
  4 disabled; asan 1123 passed, 1 skipped; hosted CI (51628248861) and CodeQL
  (51628248491) passed. **tsan did not finish, so no pass**: 200 tests passed,
  then it crashed in `CliJq.ARunThatWouldPassItsStackIsRefused`, 307,772 calls
  deep. ThreadSanitizer keeps 65,536 and does not check the end.
- **f4889a7**: a pack whose index would pass the 128 MiB a node takes from
  another is refused at a push, and a roll-up leaves out the packs that would
  take it there. Seven named tests, red then green. Its message overstates the
  fault: ACTIVE.md, "Resume here".
- **8f68847**: five deep `CliJq` tests skipped under tsan and two under asan,
  with smaller ones beside them (Decisions). Every `CliJq` test, once each:
  tsan 41 passed and 5 skipped, asan 44 passed and 2 skipped, of 46. Seen red
  in a release build with the checks broken by hand: both endless definitions
  by the wrong message, the smallest stack's by SIGSEGV (status 139).
- **The gate on 8f68847**, 1135 to run, 4 disabled: check; release (g++,
  warnings as errors) 1135 passed; asan 1133 passed, the 2 agreed skipped;
  hosted CI (51709397934: check, admin, and release, clang and coverage at 1135
  passed each) and CodeQL (51709398020) passed. The tests the sanitizers skip
  passed by name in release, clang and coverage. **tsan is no pass**: 988
  passed, the 5 agreed skipped, then a lock-order report in Dagda 0.8.6 stopped
  it in `RepackRunTest.AStartedCloneReadsThroughItsSnapshotAfterTheSourcesAre
  Withdrawn`; 142 without a result. Dagda has fixed it, red then green.
- **7899381**, the changelog corrected and nothing else: check passed.

## 2026-12-24: 0.1.2's gate, what it found before 34ff020

- **b89277b**, hosted CI red under g++ with warnings as errors, which the
  local gate had not run. Two faults: `__int128` in `cli/timefmt.cpp` (e2e4ee6:
  checked 64-bit sums), and an array written and never read in
  `cli_system_test.cpp` (485e8c5: the stack test reads its pages back). Since
  then every count includes release under g++ and names its compiler (LDC).
- **485e8c5**, 1122 passed, 1 failed, 4 disabled, locally and in all three
  hosted suites: the new date test expected two strings in quotes. 2b83391
  corrects them; ilm's code is the same. gh 2.102.0's `--jq` and `jq -r` 1.7.1
  print the word bare. gh wraps two dates past 64 bits, which ilm refuses on
  purpose (`docs/ilm.md`, 1bf9da2; LDC ruled that the refusal stays: a wrong
  date printed silently is no capability lost).
- **2b83391**, asan stopped in `CliJq.ARunThatWouldPassItsStackIsRefused`: a
  stack-buffer-overflow in libgcc's unwinder. A false report: past 64 MiB of
  stack in use the runtime leaves unwound frames marked, and warns so
  (google/sanitizers 189); the thread had about 601 MB and used 418 MB.
  Proved on 34ff020: the same refusal with 48 MiB for the filter passes under
  asan. The full-size test is skipped under asan alone, at compile time.
- **Red runs on 34ff020** (buildc, g++): with hours refused when their
  seconds overflow and the `whole < 0 && rest > 0` step cut out,
  `CliJq.DatesAreExactToTheEdgesOfTheirRange` failed on two rows; with one
  page overwritten, `CliThreadStack.TheBodyHasTheStackItAskedFor` failed one
  page short. Both passed once put back.

## 2026-12-24: `ilm`'s pager

633bd36, on local develop, not pushed. gh's rules, read from its trunk that
day; what it does is in `docs/ilm.md`, "Long output". ilm's own choices, with
their reasons:
- It starts at a command's first output, not before the request: one place
  does it for every command, and a failure before any output is told with no
  pager open.
- A value of spaces alone is no pager (gh's code indexes an empty list).
- A `node` check left early keeps its own exit code, so a check that did not
  pass is never hidden by 0.
- Ctrl-C while ilm waits on the pager is the pager's; during a request it
  stops ilm as ever.

Red first, builda, Release, against stubs: 21 new tests, 18 failed.
The other three (`HelpIsNotPaged`, `IsNotUsedOffATerminal`,
`IsNotStartedForNoOutput`) say when no pager is used, and were seen red by
hand on buildb, with the terminal and empty-text tests taken out and
the pager on for every command: 3 failed. Whole suite on the real code,
buildb, Release: 1122 passed, 0 failed, 4 disabled.

`tools/ci.sh check` and `clang` on 633bd36, buildb, from a fresh
clone: both exit 0; clang 1122 passed, 0 failed, 4 disabled.

## 2026-12-24: check and clang on local develop

c8f5374, not pushed, buildc, from a fresh clone (`build/scratch/gate.sh`).
`tools/ci.sh check` passed: 331 files for the header block, 330 by
clang-format. `tools/ci.sh clang` passed: 1101 passed, 0 failed, 4 disabled.
Its first run, at 739ec8b, refused a chained assignment to a volatile in
`cli_system_test.cpp` (-Wdeprecated-volatile), which c8f5374 splits in two.

## 2026-12-24: 0.1.2's branches are on local develop

739ec8b, not pushed: feature/deps (4c034fc), feature/admin-plugin (449e8bc)
and feature/ilm-rest (00a3e61) squashed onto eb6087b, then the changelog.
Whole suite once at 00a3e61, builda, Release: 1101 passed, 0 failed,
4 disabled. `CliConfiguration.EveryOrdinaryWayToWriteAFileIsWrittenAgain`,
which had passed in its red run, seen red by hand there: with `reads_back`
always refusing, 12 failed, 5 passed, itself among the 12; restored, 17
passed. `tools/ci.sh admin` was not run again: `admin/` is as at 478f52e.

## 2026-12-24: the Debian packages, `ilm`'s among them

In a throwaway debian:trixie container on buildd, arm64, against the apt
repository's Dannan 0.14.2 and Dagda 0.8.6 (`build/scratch/deb.sh`). Red at
9b2e8f9: `libdagda-dev (<< 0.8.6~)` unmet, and with that let through,
"no ilm package was built". Green at b5e29aa: `ilmarinen` and `ilm` built,
`ilm` depending on no Dagda package, lintian without an error or a warning.
In a second, clean container `ilm` installed and ran with no Dagda package
there. The package build left the tests out (`nocheck`); the suite ran apart
at the same commit, builda, Release: 1101 passed, 0 failed, 4
disabled. packages.yml's lintian exception is for 0.1.1 alone, and stays.
The amd64 packages are hosted CI's, at the tag.

## 2026-12-24: five more fuzz targets for `ilm`, and what they found

feature/ilm-rest, local: 679a270 (the mends and their tests), 89c120b (the
targets cli_configuration, forge_answer, git_credential, regexp, template),
b042ed2 (docs/ilm.md, README.md, LLMS.yaml), b5e29aa (debian/control builds
against Dagda 0.8.6; it still asked for 0.8.5, so no deb built).

Found in `ilm`, all mended:
- A list, map or null as a key in hosts.yml made every command that looks up
  an account fail with YAML's bare message. Such keys are passed over and
  kept. By reading: signing in under an entry that is not a map failed the
  same way or wrote over it; now refused by name.
- yaml-cpp writes an empty list as a key so that what follows is lost on
  reading: signing in said nothing and kept no account. The text is now read
  back before the file is replaced, which is else left as it was.
- A next page that is no URL was told as the user's mistake; now the forge's.
A fourth finding was the credential target's own check, mended.

builda, clang and ASan, 60 s each, no finding at the end: template
198,953 runs, regexp 177,980, forge_answer 57,842, git_credential 116,020,
cli_configuration 21,498. The mends' tests: red 4 failed, 328 passed, and for
the read-back 2 failed, 17 passed; a token leaked by hand was caught; green
334 passed, 0 failed (`Cli*:FuzzSmoke*:*Ioc*`).

## 2026-12-22: `ilm` needs no Dagda, and has manual pages

feature/ilm-rest, local. `ilm` loaded libdagda through
`api::parse_rfc3339`, whose object reached the store: moved to
`api/times.{h,cpp}` (3b0d48f), with `ci.sh ilm-alone` (3755fdc) red before and
green after, `build-deb.sh` refusing an `ilm` package that depends on Dagda
(9b2e8f9, its red still owed) and the `ilm` package (45a3974). The hidden
`ilm manuals <dir>` writes a page per command and topic at build time (41),
and `man/ilmarinend.8` is by hand (edb0ac6, f33584f, 2d9943a): red 5 of 5
failed, green 354 passed, 0 failed; `man --warnings` clean on all 42.
`--template` (4bfe986, 814c6d4, 193b55b): red 15 failed, 48 passed; green 349
passed, 0 failed. jq's steps 1 to 3, the same day: green 355, 356 and 357
passed, 0 failed.

## 2026-12-24: the Tir Admin plugin mounts in the built console

478f52e, run by the Tir Admin session once each in headless Chromium, Firefox
and WebKit, over our stand-in and its stand-in for Lugh: not against
`ilmarinend` or a real Lugh. No fault found. Every screen by click and by
reload, an unknown path, back, leaving and returning; the Overview at 390 px;
401, 403 and step-up. Not covered: the Find and state filters, sorting,
paging, Copy, a member that is not up, and the other screens narrow. The
module is 465 kB, 123 kB gzipped.

## 2026-12-24: jq's limits are settings, and a deep value is refused

feature/ilm-rest, local: 7303c69 (`jq.max_bytes`, `jq.max_depth`,
`jq.max_calls`, the measured stack, the jq fuzz target) and 53b2ec3
(`jq.max_value_depth`, default 100000). Whole suite once at 53b2ec3,
builda, Release: 1096 passed, 0 failed, 4 disabled. The jq fuzz
target's first run, same commit, clang and ASan, 60 s: 199,331 runs, no
finding.

Red first: 7303c69's code ended in a segmentation fault on a value wrapped
past the stack. The test for an error's deep value passed on the old code at
100000 levels, which are freed within 8 MiB; at 200000 it ends in a
segmentation fault without `Jq::run`'s rethrow and passes with it. The
measured bytes a level are in the jq design, "Limits".

## 2026-12-23: the admin screens as a page and as a Tir Admin plugin

478f52e on feature/admin-plugin, local. `admin/` is on route objects and
`tir-admin-ui` 0.1.7, without React Router's framework mode, @lugh/admin-ui
or `tools/fetch-admin-ui.sh`. One route table (`app/screens.tsx`), two roots:
the page (`app/main.tsx`) and the plugin (`app/plugin.tsx`), built to
`build/page` and `build/plugin` with `tir-admin.json`.

`tools/ci.sh admin` on a Pi, from a clean `npm ci`: typecheck clean, 9 passed,
0 failed. Against a plugin that draws nothing, 6 of the 9 failed; the
manifest's case and the page's two passed at once, their code being written
already. The case for taking the plugin away was then made to count what
follows the address, and fails without `router.dispose()`. The build also
passes on Node 20.19.2; the tests need 22.12 or later. `npm audit`: 0
vulnerabilities before and after. All direct dependencies are at their
latest but react-router (7.18.8; tir-admin-ui's range holds 7). The C++ suite
was not run: nothing it builds changed.

## 2026-12-23: jq's environment, error stream and halting (step 7)

feature/ilm-rest (wt-cli, not pushed): 8e0812e, env and $ENV, debug, stderr,
halt, halt_error, input_filename, builtins and modulemeta, over a new
Variables port handed in with the clock and the zone (Surroundings, before
Clocks). A halt's status is ilm's exit code; the forge's escapes are treated
on the error stream as in results; modules, input and inputs are refused by
name. The help no longer says that definitions, reduce and dates are refused.
Gate: against the unimplemented code 10 failed, 72 passed (CliJq, CliApi,
CliJsonOutput, CliSystem); then the whole suite on buildd, Release: 1085
passed, 0 failed, 4 disabled. Not cold: the node restarted itself during the
first build, and what that build wrote last was deleted and built again.

## 2026-12-23: jq's formats (step 6)

feature/ilm-rest (wt-cli, not pushed): 087d095, @urid, @base64d and format/1,
over Dannan's base64 and percent coders. Found against gojq v0.12.20's source
and mended: @html's quote; NUL and the errors of @csv, @tsv and @sh; an
unknown format fails when run, not when read; the results of a string with
several filters come in gojq's order; DEL in JSON; text that is not UTF-8.
Two older rows were wrong and now ask for gojq's answer (@html's &apos;,
@base32's refusal when run). Known and left: a filter that defines its own
format/1 has gojq call it for an unknown @name; ilm refuses the name.
Gate: against the old code 4 CliJq tests failed (the two new, two changed);
then the whole suite on buildb, Release, built on step 5's tree there
and not cold: 1076 passed, 0 failed, 4 disabled.

## 2026-12-23: forge repositories for Hearth and Epona

Tom's order through LDC: tomdionysus/hearth and tomdionysus/epona, made
empty with the administrator's token, public with `main` as default branch,
as the stack's repositories (dannan, dagda, lugh, lir, ilmarinen, manannan)
are. Nothing pushed, no token made: Hearth's session pushes on Tom's word,
and Epona has no session yet. Checked: both answer an anonymous ls-remote,
empty. Then, on Tom's yes asked directly (my permission check refused it
on LDC's relay), Hearth's repo:write token, in a 0600 file beside the
others; Hearth told the path only. LDC asked for hearth.git only: the forge
has no per-repository scope, so it covers tomdionysus like every session's.
Epona needs no token: LDC reports its session pushed develop the same day, on
Tom's word to it, with the credential already on the machine.

## 2026-12-23: jq's dates (step 5)

feature/ilm-rest (wt-cli, not pushed): 91befa7, gmtime, localtime, mktime,
strftime, strflocaltime, strptime, now, todate(iso8601) and
fromdate(iso8601) as gojq v0.12.20 defines them, timefmt-go and Go's time
arithmetic ported in cli/timefmt, the commands on a Clocks pair (wall clock
and TimeZone port) with SystemTimeZone the one adapter, the IoC check
refusing time(), localtime_r and kin outside it, the calendar in
cli/civil.h. Six findings against gojq's source and tests, all fixed: the
missed Clocks caller in api.cpp; string * number repetition, the negate,
abs and has wordings and `.5` literals, all step 1's; the 30-byte Preview;
two miscounted rows of the new tests. Runs: 1071 passed/2 failed, then
1073/1, a third lost when buildd went down; green on buildb, whole suite,
cold Release: 1074 passed, 0 failed, 4 disabled.

## 2026-12-23: jq's regular expressions (step 4)

feature/ilm-rest (wt-cli, not pushed): 14954d3, Go's regexp/syntax parser
ported, a Pike VM (linear, leftmost-first) and Unicode 17.0.0's \p tables
generated at build time from vendored data; 9fc3f5b, owned group names and
tools/unicode_tables.cpp listed in the IoC check as a composition root;
2e275cc, match, test, capture, scan, splits, split/2, sub and gsub as gojq's
builtin.jq over _match. The i flag is refused by name until Dannan 0.16.0's
fold_case. Red at e1848f1: 2 failed, 17 passed, 1 disabled. A first subset
run found 2 failures in the change (accepted by LDC as causes). Green, the
whole suite at 2e275cc, cold Release build on buildb: 1066 passed, 0
failed, 4 disabled (one waits for Dannan 0.16.0, three for the Dagda repin).

## 2026-12-21: `ilm`'s users, tokens and node checks; the skill; the README

feature/ilm-rest, not pushed. All on buildc, Release, filtered to `ilm`'s,
the API's, the skill's, the IoC and the OpenAPI tests, one run each; no full
suite, clang or sanitizer build has run on this branch.

- `ilm user`, `ilm token`, `ilm node`, `GET /users?name=`, the shared listing,
  the `--json` order and the skill's part of them (1e6c3ba, e61cd49, c4cc16e,
  05b5ec4, 3e6109c, d489fd5, 9b715ca): red 20 failed, 3 passed; green 285
  passed, 0 failed. The tree at 9b715ca is what ran; the six commits before it
  were not built one by one, and the skill's own test names commands that only
  the last one describes.
- `ilm token create --output`, and the refusal of a standard output others can
  read (50b6bb8): red 8 failed, 19 passed; green 294 passed, 0 failed.
- The README call (b8d3b85) red 16 failed, green 59 passed; `ilm repo view`
  showing it (6096b59) red 5 failed, green 260 passed; both merged and
  formatted (980a0a0), 276 passed. The skill's lines on it: 3141e04.
- The skill, `skills/ilm/SKILL.md` with `test/cli_skill_test.cpp`: 5 passed;
  Lir accepted it at e29fe9b.
- The repack's lost-node tests (`RepackLeaseTest.*`): the real tree 7 passed,
  1 disabled. A commit that never names the roll-up: 4 failed, both lost-node
  tests among them. Pieces only `persisted`: only
  `ARunWhoseNodeCannotReachTheOthersCommitsNothing` failed, by its check of
  the reason; the lost-node tests do not see that fault, and each one's
  comment says which test guards replication. Lir accepted this.

## 2026-12-21: `ilm`'s command line builds, and the lease test is in two

feature/ilm-cli, 81a730e, merged into local develop (eb6087b, the same tree).
buildc, Release, Dagda 0.8.6: check passed; the full suite 943 passed, 0
failed, 0 skipped, 4 disabled. No clang or sanitizer build has run on it.
Before that, one run each, filtered to `ilm`'s tests, the IoC check and the
enabled lease test:

- On stubs, and the IoC check before its fix: 133 passed, 73 failed.
- On a repack commit broken on purpose, which never names the roll-up: the
  enabled lease test red (`named.size()` 1 for 2; three objects unreadable on
  each node). Green on the real code.
- First whole run: 204 passed, 2 failed. Faults in the code: pages joined
  with a blank page's space, and `h:` taken as a host. Beside the first, an
  empty first page then a full one printed `[,3,4]`; its test was seen red on
  the old join.
- After the fixes: 206 passed, 0 failed, 1 disabled (E9, Dagda 0.9.0).
- Found by the first compile and run, and fixed: a loop over a temporary in
  `with_entries`; a signed-char comparison in `is_binary`; a bracket costing
  four of `--jq`'s 256 levels; `.a.` blaming its dot. Two mistakes were in
  the tests: 6 / 2 wanted as 2, and `.back()` of an empty list.

## 2026-12-21: The racing test settled, and the merges to local develop

- feature/ilm a5b33a3: `landed()` is bounded by 60 s of the world's time.
- feature/ilm 56e783f: `APushOnACutOffNodeIsAcceptedAndItsIndexReachesTheOthers`
  waits until nothing is owed before the cut; `OwedCopiesTest` forces the case
  it raced with. Each run once, Release, Dagda 0.8.6: the push test passed
  (7.8 s), `ArePaidWhenTheOthersAreBack` passed (7.7 s),
  `DISABLED_ArePaidThoughOneCheckIsNeverAnswered` red as predicted, 30,025 ms
  against 15,000.
- Merged: feature/ilm into feature/ioc-check (9891b1d), both into local
  develop (67ec232). On the result, buildc, Release, Dagda 0.8.6: check
  passed; 741 passed, 0 failed, 1 skipped, 3 disabled. No clang or sanitizer
  build has run on it.

## 2026-12-21: The 30 s wait, forced

Moved from ACTIVE.md, as it stood that day.

1. **One failure in feature/ilm's suite** (2026-12-21, buildc, Release,
   Dagda 0.8.6: 735 passed, 1 skipped, 1 failed):
   `MaintenanceTest.APushOnACutOffNodeIsAcceptedAndItsIndexReachesTheOthers`.
   After the heal the owed copies did not all land in the fixture's 60 s. It
   has passed since, in 30.6 s. There are two faults, and only the first is proven:
   - **The missed return, proven** (Dannan 0.14.2; feature/returned-peer in
     `build/wt-peer`, not for develop before the repin to Dannan 0.16.0; run
     once 2026-12-21, log `build/scratch/returned-peer.log`).
     `PeerBackWithinAPassTest` is red: node 2 went and came back and node 0's
     watcher was told nothing. Node 1 was told `left` then `joined`. By
     reading: `Node::observe_direct` (Dannan `node.cpp:1314`) compares with a
     stale `_told`, so the first peer back is told as neither, and the peer
     still absent then is told `left`, then `joined` on its return. Dannan
     mends it in 0.16.0.
   - **The 30 s wait, found** (the diagnostic, run once 2026-12-21, buildc;
     log `build/scratch/which-wait.log`, its source beside it). `make()`'s push
     still owed one DATA copy when the cut fell, so Dagda's owed pass had a
     `have_object` in flight across it, never answered. With `control_call` at
     11 s, `control_no_progress` 17 s, `prompt_retry` 23 s and `owed_retry` an
     hour, that call left at 1000302, the peers were back at 1007503, and the
     copies landed from 1011364: `control_call` after the call, not after the
     return. By reading (Dagda 0.8.6 `distributed_store.cpp`): `settle_owed`
     2116, `has_on` 3020 waits `control_call` (30 s by default), one check at a
     time on the one thread of `owed_loop` 2155, every DATA debt before any
     CONTROL one. Two such calls in turn would pass 60 s; that this is what the
     one failure was is inferred, not seen.
   - **Forced, red** (2026-12-21, buildc, each case run once, log
     `build/scratch/owed-copies.log`; `OwedCopiesTest`, df12d4c on
     feature/returned-peer, local): one check held, the owed copy lands 11,032
     ms after the return (`control_call` 11 s); none held, 33 ms. The peer whose
     check went unanswered was then sent the whole object (`put_object`, answered
     in 16 ms). Not exercised: a peer silent to the put as well. Dagda has the
     result and the seam; it mends both the owed pass and repair's claim walk in
     0.9.0 (Lir). The forcing test stays on its branch until that repin.
   - `landed()` is bounded by 60 s of the world's time, not the wall clock's
     (3779182, same branch): compiled, the suite not run with it. For develop.
   Next: Lir's answer: do the merges (2) wait for this run, now done, or for
   Dagda 0.9.0? Recommended: this run, with one full suite on the result.
   Dannan mended the missed return on its develop (a46273bb, 2026-12-21, for
   0.16.0, untagged, no date), our two-peer case among its tests. At the
   repin ReturnedPeerTest should go green, and a short silence is then told
   as `left` then `joined` where nothing was told before.

## 2026-12-21: develop pushed, and hosted CI green

398643b, the published 1a8be56 plus the clang mend of the memory spool's
fixture, pushed as develop to origin and forge on Tom's yes through Lir. Its
full suite first, on that commit (buildc, Release, Dannan 0.14.2, Dagda
0.8.6): 662 passed, 0 failed, 2 skipped, 2 disabled. Hosted CI on it: check,
clang, release, coverage, admin and CodeQL all passed.

## 2026-12-21: the IoC check and the Dannan Mutex, gated

feature/ioc-check 0260e85, with feature/ilm a954dbf merged in; not yet merged
to develop. The bare mutexes of `repo/pack_store.cpp`, `repositories.cpp`,
`serve.cpp` and `snapshot.cpp` are Dannan's, with annotated guards, and
`ilmarinen/test/node_ioc_check_test.cpp` holds the tree to the IoC rule: red
on the findings, green once each was fixed (2026-12-16). The gate, on buildc
with Dannan 0.14.2 and Dagda 0.8.6: check passed; clang's build with the
thread-safety pass (157 compile commands carry it) gave no warning, the four
files and the memory spool's mend (d0d0c3b) among them; Release suite 740
passed, 0 failed, 1 skipped (`RepackLeaseTest.
ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused`, waits on Dagda
0.9.0), 2 disabled. `MaintenanceTest.
APushOnACutOffNodeIsAcceptedAndItsIndexReachesTheOthers`, which failed in
feature/ilm's own suite, passed in 30.6 s; that is not its answer (ACTIVE.md).

## 2026-12-21: a load without its multi-pack index is whole

Lir's condition on skipping one: slower, never incomplete.
`WithItsMultiPackIndexWithheldALoadStillFindsEveryPackAndObject` (492d872):
two packs, every node, every object located where a load with the index
locates it. Run once each way on buildc (Release, Dagda 0.8.6): red on the
old loader, where the load failed, green on the new. It checks locations, not
the objects' bytes, and no timing. Accepted by Lir. feature/index-holders,
whose own suite was 670 passed, 2 skipped, is merged into local develop.

## 2026-12-21: a forge repository for Anghammarad's phone app

On Tom's yes, asked directly: tomdionysus/anghammarad-rn-mobile, private and
empty, and a `repo:write` token for its session beside the others. Checked:
the token's ls-remote answers, an anonymous one is refused. It is pushed to
as a second remote.

## 2026-12-21: indexes a majority holds, on feature/index-holders

Tom's answer through Lir, for 0.1.2. Maintenance's multi-pack and
reachability indexes need a majority of the agreed members before a commit
names them; a load skips a multi-pack index it cannot use, or read within
10 s; a push's index stays at one holder, with the residual case in
`docs/install.md` and `repo/pack_store.h`. The tests found an older fault,
mended with them: a load whose deadline passed while it was asking for the
packs' indexes never answered. On buildc, Release, against the released
Dagda 0.8.6: `MaintenanceTest.*` on the old code 20 run, 13 passed, 7 failed,
each for its reason; on the new, 20 passed. Check passed; the full suite 670
passed, 2 skipped, 0 failed. `APushOnACutOffNodeIsAcceptedAndItsIndexReachesTheOthers`
pins what already held and was never red. No sanitizer or clang build ran.

## 2026-12-19/20: forge4 joins the cluster as a fourth node

Tom's request; Lir's go for this task alone. The live build (opt-new12,
reporting 0.1.0) with Dannan 0.14.2's library, as forge2 has; the unit and
drop-ins as the others'; the cluster key piped, never printed; a new
custody sealed by systemd-creds; bootstrap through forge1. Armed reverts
for every live change, disarmed after the checks. Ready, all 16 shard spaces
caught up, metadata on 4 of 4. It dials out only: forge1 direct,
forge2 by a punched path, forge3 through forge1. The peers check
(0.1.1's) is absent from this build; instead all 120 repositories'
upload-pack advertisements agree on forge4, forge2 and forge3, and
mirror clones of dannan and dagda through it pass fsck. HAProxy on forge4
split by SNI (Macha behind it unchanged), the public certificate by certbot
dns-rfc2136 with its own TSIG key (ECDSA P-384 to ISRG Root X2, nothing RSA
served), and it is a backup at forge1, forge3 and forge2 (forge2
last, 2026-12-20, on Tom's yes; armed revert, all servers UP, git and Macha
200, revert cancelled). No build or suite ran:
no code changed. Findings: install.md makes no DATA directory; certbot's
deploy-hook directory does not run on a first issue; a cold first read of a
large index answered 503 past its deadline once over wifi.

## 2026-12-16: the pin moves to Dagda 0.8.6, merged to develop

Merged in 1a8be56 (local until feature/ilm's suite passes on it). Against
the released packages unpacked in Ilmarinen's own directory on the node, the
full suite: 655 passed, 2 skipped, 1 failed,
`PeerCheckTest.ANodeCutOffDoesNotPassAndPassesOnceItHasWhatItsPeersCommitted`.
0.8.6 has the caught-up question fetch the heads it learns a peer has (Dagda
681858d58), where 0.8.5 left a healed node behind with maintenance off,
which the test's middle step held. The test now says what is needed, that a
pass means the peers' commits are readable there: on 0.8.5 red as it must
be, 7 passed, that one failed; on 0.8.6, `PeerCheck*`, 8 passed, 0 failed.
The suite was not run again whole. The stop barrier's reds on 0.8.6: each of
three broken headers failed as it must, the real one passed 7 of 7.

## 2026-12-16: too many ref-prefixes list every ref, merged to develop

a067dee (tests), c7cd73f (code), merged in e403dc2. ls-refs refused a
request past 256 ref-prefixes, where git ignores them past its bound and
lists every ref. The bound is the request reader's
(`RequestLimits::max_prefixes`), the setting `ls_refs.max_prefixes`, default
65536 as git's. Red then green, filtered: 5 failed as they must, then 34
passed; the prefix guard alone, 1 failed as it must, then 5 passed. The
committed tree's full suite (b8a3271, `tools/ci.sh release`, -j2): 662
passed, 2 skipped (the same two as below), 0 failed.

## 2026-12-16: stop() is a barrier, merged to develop

57b0f9f (tests), 02622b9 (code), for Dagda 0.8.6, whose unwatch waits for a
notice in flight on another thread: the gate and the wait withdrew their
watches under the lock every notice takes, and on_stop destroyed the heads
port straight after `gate->stop()`. Every notice, timer and completion body
now goes through `node/stop_barrier.h`; the root resets the services it
built. Red: 18 failed, 4 passed as expected. Green: 35 passed, 0 failed.
The committed tree's full suite (b30766c, `tools/ci.sh release`, -j2): 656
passed, 2 skipped (the same two as below), 0 failed.

## 2026-12-16: the spool is swept at start, merged to develop

feature/spool-sweep up to 1c84567, with the IoC findings (a) to (d)
(6a00c78, 7b20e75). The sweep (e3a2e67) was red 4 of 4 on a stub, green 4
of 4. The committed tree's full suite, `tools/ci.sh release` at -j2: 634
passed, 2 skipped (DirectoryTest.MembersAreListedInPages and
RepackLeaseTest.ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused),
0 failed.

## 2026-12-14: forge accounts, and ilm designed

- On Tom's word here: two repo:write tokens for tomdionysus, Anghammarad's
  and Fintan's (0600 files, never printed), and the private, empty
  repository tomdionysus/fintan; Anghammarad pushed with its own.
- `ilm`, the forge's gh-conformant command line, designed for 0.2.0
  (`TODO/2026-12-14-ilm.md`); 2b's merged suite paused before any test.

## 2026-12-14: develop's repack merge confirmed

d587b81 (feature/repack merged to develop), the committed tree only,
`tools/ci.sh release` at -j4: 630 passed, 2 skipped
(DirectoryTest.MembersAreListedInPages and
RepackLeaseTest.ARunWhoseNodeWasDroppedPastTheWindowHasItsCommitRefused),
0 failed. The earlier 633/2/1 included the uncommitted IoC check file,
whose failing test lands with (e). A first run of the same tree was lost to
a node reboot at 173 passed; that was no result. feature/repack (tip
214d9db), merged in develop, is to be deleted from both remotes; that
waits on Tom's leave, which the session's permissions ask for.

## 2026-12-14: repack merged to develop: durable roll-up, drain and stop order

feature/repack (ids after the address rewrite). The roll-up drops
duplicate objects (Tom, (b)); its pieces are written at replicated and its
index held by a majority of the roster agreed at the run's start, or more
if asked (repack_index_holders; none refused; a five-node case). A node
stopped while maintenance waited on the store crashed on stop (0.1.0,
0.1.1): on_stop now drains maintenance at Dannan's on_drain, the store
still running (Maintenance::drain: no store call but each held lease's
release, done once each answers or times out), stop() is the flag-only
backstop, then store->stop(), the pool joined, the store gone. The
fixture's caught_up waits on the real CaughtUpGate (Dagda 0.8.5's
heads().caught_up does not turn true after a heal; 0.8.6 mends it).
Tests: the PackStore seam (one DISABLED_ until Dagda 0.9.0's bounded
offer), ANodeStoppedWithARunInFlightStopsCleanly (death test; red SIGSEGV,
then green), ANodeDrainedWithARunHoldingTheLeaseReleasesItForAnother (red
with a flag-only drain, then green), test 4 DISABLED_ until Dannan
0.16.0's hold. Gates: repack filter on buildc 50 run, 49 passed, 1
skipped; tools/ci.sh release on builde 633 passed, 2 skipped, 1 failed (the
uncommitted IoC check, red by design until (e)). Next: 2b, the push spool
sweep at start; then (e) and the IoC check; ls-refs; 0.1.2's gate.

## 2026-12-14: the IoC check's (d): the spool through a port, reads too

7b20e75, Lir's order and correction (reads go through the port as writes
do). repo/spool.h's `Spool` makes (SpoolFile), opens (SpoolInput, exact
thread-safe reads that throw naming the path), removes, lists and weighs
spool files; FileSpool (repo/spool_files.*) is the root's adapter,
MemorySpool (test/fixtures/memory_spool.h) the fake that fails a make, a
write or a read on demand. `PackStore::write_pieces` takes the reader, not
a path; Push, LfsUpload and the git service take `Spool&`. With it, (b)'s
two deadline tests (serve and LFS upload by the injected time).

`PushTest.ASpoolReadFailingWhileThePiecesAreWrittenEndsThePushWithThePathAndCommitsNothing`:
red on the old Push and pack_store (8 assertions: no read through the port,
"unpack ok", committed); green: "ng refs/heads/main unpacker error", the
path and "could not be read" in the refusal, nothing committed, no spool
file left. Spool-related tests 57 of 57; the uncommitted check down to
(e)'s 18 lines. Full suite on buildc, the check filtered out: 608
run (605 + 2 + 1), 607 passed, 1 skipped (DirectoryTest, as before).

## 2026-12-14: the IoC check's (a) to (c): clock, time and entropy injected

6a00c78, Lir's order. (a) `system_wall_clock()` and `process_environment()`
defaults removed from api/service.h, http/git_service.h and
node/settings.h; the root passes them. (b) LfsUpload, Push and serve's Pump
measure deadlines by the pack store's injected `time()`; serve() and
read_objects() take a `const TimeSource&`. (c) Spool names come from an
injected `repo::Entropy` (repo/spool.h): the root's draws on Dannan's
`identity::random_bytes` (Lir: fine, spool names are not key material),
the fixture's is a seeded counting one, draws > 0 asserted in the push and
LFS store tests. Dannan's `crypto::Entropy` is only in 0.15.0, past the
0.14.2 pin; repo::Entropy gives way to it when the pin moves. Suite on
buildc: 609 run (605 + the check's 4 cases; (c) added assertions,
not tests), 607 passed, 1 skipped, 1 failed: the uncommitted check, on (d)
and (e) only (27 lines).

## 2026-12-14: the gate's fresh ask backs off

By Lir's word: a converged read that fails fast while its space stays
caught up no longer re-asks at round-trip pace. After a counting notice
whose read fails, the gate waits before its fresh ask: the failed read's
own time (at least 1 ms), doubling on each failure in a row, never past
`gate.backoff_most_ms` (1000 to 3600000, default 30000); a finished read
starts it over. The wait is the time source's timer. Each failed read is
noted with its count in a row, as a WARN from the third.

Red on buildc, the timer swapped for an immediate ask: four
`FakeHeadsGateTest` tests failed ("ask 0 not armed"). Green: the 23 gate
and settings tests, then the suite once, 605 run, 604 passed, 1 skipped
(603 before, 2 added).

## 2026-12-14: the caught-up gate asks afresh, and notes every notice

Rehearsal run 2 left n3 not ready for twenty minutes with nothing in
flight. dagda-ee read why: Dagda's caught-up notice is edge-triggered, and
the gate retried a failed converged read only on the next notice, which
need never come. By Lir's go, the gate now sends a fresh caught-up query
(`Freshness::fresh`, bounded by the deadline) after a counting notice
whose read does not finish, and takes a finished answer as a notice. An
unfinished answer asks no more, and a notice that does not count waits
for the notice of its flip, so nothing spins. Each notice (caught_up,
peers compared, generation, peers behind with their generations,
unheard) and each read's result goes to the log as "gate: ...", and the
report gives each space's notice count and the time since the last. The
gate asks Dagda through a `GateHeads` port (`DagdaGateHeads` in the
root), so a fake store could post one notice and fail a read.

Red on buildc, built without the fresh ask:
`FakeHeadsGateTest.ANoticeThatCountsWhoseReadDoesNotFinishIsAskedAfreshAndComesReady`
waited for ever ("could not take its peers' heads: the deadline passed"),
and `AFreshQueryThatCannotBeAnsweredAsksNothingMore` failed too. Green:
the 12 gate tests, then the whole suite once, 603 run, 602 passed,
1 skipped (598 before, 5 added).

## 2026-12-13: no request's failure reaches the event loop; damage; B

The 0.1.2 request-path sweep (Lir's go). Dannan runs io.run() bare, so an
exception escaping a push continuation, a route handler or an async
completion ended the daemon. Now each ends its own request: a guard turns
an exception into a 500 with an ERROR naming the request, the repository
and the text, counted as " faults=N" on the counters line (a defect of
ours); stored bytes that are wrong (a pack index entry that is no entry,
an object of another size or id) are damage, counted apart as
" damage=N", with the pack and offset where known. Also: git's ng for a
ref past the bound, a retried push's duplicate pack dropped (pack names
are content hashes), and every route registered through
`http/route_guard.h`. B: `SnapshotLimits::max_packs` (4096) removed,
with no setting; git bounds no pack count.

Red: the request-path test let "a ref name git would refuse" escape the
loop; suite-guard-3 on the guard code counted the offset case as a fault
and the size case as an uncounted WARN; the B test failed on "the
repository has more than 4096 packs". Green on buildc (release,
-j2): the three `...EndsAloneAsDamage`, `NodeCounters.*` and the B test
singly, then the whole suite once, 598 run, 597 passed, 1 skipped
(588 + 1 before; nothing dropped). The caught-up gate fix waits on Lir.

## 2026-12-13: A, a push at receive-pack's bound fits one commit

The capability audit's first finding (Lir's go): a push of a pack and
receive-pack's 4096 commands was 4097 operations, one past the repository
commit's bound, and refused. b12c376: `operations_max` (`repo/shard.h`)
is 4096 + 1, and a static_assert in `push_command.cpp` ties it to
`protocol::PushLimits{}.max_commands`. Test first,
`PushTest.APushOfAPackAndTheMostCommandsTheProtocolTakesIsCommitted`:
red on buildc (the new test threw "repository commit: more
operations than the bound" out of the push; the other 6 passed), then the
whole release suite green, 588 passed, 1 skipped (587 + 1 before). The
red run showed the refusal escaping the push as an exception, which in
the daemon ends the process; that, the request-path test and the sweep
are 0.1.2 work in `ACTIVE.md`. Also checked in git's source (0ffa3e35c7):
receive-pack bounds no count of commands, shallows or push options, and
git's ref names have no length, so those bounds of Ilmarinen's are gaps
on the 0.2.0 list. Before that, `tools/ci.sh check` on develop 8b8452c
passed (220 files with the header block, 219 formatted; the other is the
CMake template version.h.in).

## 2026-12-13: the caught-up gate reports why it waits

The rehearsal rerun stopped at roll 3: n3 on 0.1.1 stayed not ready, and
its gate logged nothing (`ACTIVE.md`). By Lir's ruling, a gate that waits
in silence is Ilmarinen's defect whatever Dagda finds. 67af174: the gate
takes a timer and a report time (the open deadline, 60 s, in the daemon)
and, each report time while short, says how many spaces are short and,
for each by name, its generation and stage. Test first: the new report
test red against the stub (it said nothing), green with the fix; the
gate's other tests and a name-count refusal pass. Release, whole suite
on buildc, -j 2: 587 passed, 1 skipped
(`MembersAreListedInPages`), up from 585 by the two new tests. Check on
develop 8b8452c's committed tree, buildc, once: exit 0 (220 files
read for the header block, 219 by clang-format). Accepted by Lir; ships
with 0.1.2 only.

## 2026-12-13: The rehearsal's two runs, both stopped

Moved whole from ACTIVE.md, 2026-12-21; its "now" is of that day.

**Run 1 (12-13) stopped at replace 3 kept**: everything before passed
(rolls ~15.5 s out each; 4 of 6509 direct clones failed, each in its
node's own restart window, expected with no load balancer; claims
complete; slow and repair three copies in ~112 s). n3 with an emptied
DATA directory stays not_ready: Dagda refuses a blank disk it did not
mark, deliberately; the manual adoption is in docs/install.md
("Replacing a node's DATA disk"), and Dagda proposes a command to Lir.
Diff f (accepted by Lir): replace records "not healthy" and puts back
what it set aside; script 7d1d7f602402. **Rerun**: fresh cluster 1
from image to roll 1, then limit 25, replace 3 kept onwards (load,
claims, slow not repeated), then clusters 2 and 3. **The rerun
(12-13, 17:02Z) stopped at roll 3**: n3 on 0.1.1 opened its 16 shard
spaces, its peers check reads caught up, owed 0, claims complete,
yet `/health` stays 503 on `ilmarinen.repos`: the caught-up gate
(`ilmarinen/node/caught_up_gate.cpp`) neither fired nor logged a
waiting line. Run 1's identical roll 3 passed. Reported to Lir and
Dagda. Dagda's lead: the directory (generation 24) opened on n3 with
only its own acceptance (replicas 1/3), after history pushes between
the nodes went unanswered at 17:02:36 and were paused 30 s, so nothing
re-drives its first caught-up notice or converged read; Dagda is
writing a forced test (commit while pushes fail, restart, expect the
notice). Ilmarinen's side, by Lir: the gate now reports each short
space by name and stage at its report time (67af174, develop; ships
only when 0.1.2 is agreed). Dagda is done with cluster 1; it is down
(run 2's logs: `build/rehearsal/run2-1213/`). Lir (12-13): the rerun waits for
Dagda's caught-up fix in a released libdagda; the staged set is then
rebuilt against it and rehearsed on Lir's word. The live forge stays
on 0.1.0 until then. No repeat runs to catch the race. Run
1's logs: `build/rehearsal/run1-1213/`
(`build/rehearsal/rehearsal.sh`, gitignored). Lir approved it whole on
2026-12-11 (sha256 50461a146ff2, dry run 70 of 70, stand-ins only); two
later changes, accepted (now e1220189d16e: `up` makes the DATA
directory, `seed` waits until every node knows the new repositories),
have had a syntax check only. Diff e (seed at three pushes a
repository; count takes one count while pushes run, the 60 counts and
the "REMAINS UNPROVEN" line gone, the compaction under a count forced
in test_count.py) was applied on 12-11 before Lir's yes; Lir accepted it
after the fact on 12-13, with one wording change: the script is
3877fbbf4b8b. The count while writing claims only "every id there while
the store grows": it may fall between two pushes. count.py b36df3689acd,
test_count.py f806ed6bccb4: the compaction cases red against count.py
with its restart taken out (red.py never: 22 failures; list: 20) and
green whole (18 tests), 2026-12-13 (`build/control-count/run-red-1213.log`, accepted by Lir). Finding, left as it is: red.py gone fails nothing, since with the second listing in place the vanished-pack guard never fires first; it is redundant, not a gap. Any further change goes to Lir as a
diff.
It takes three throwaway clusters (the upgrade's and one per `bare`); a
`bare` that loses nothing on the live files is a finding, not a case to
repeat. `lost` makes the restored node's claims and needs `complete`
from all three; it shows `author-chain-broken` with and without the
mark (`repeat`). If the refill names a different number of objects after
the stores were emptied, it stops and keeps both answers. `full.py` has
not met a real node. Lir also wants, before it, where the refill
command, `feature/figures` and the `author-chain-broken` step stand:
all three are in 0.1.1.

## 2026-12-13: 0.1.1 tagged, packaged and staged; hosted CI checked

The gate of record (Lir): on `feature/upgrade-claims` 7e5b40a, one build
node, -j 2, every step cold: check clean; release, TSan, ASan and
`-fsigned-char` each 585 passed, 1 skipped (`MembersAreListedInPages`), no
sanitizer report; input read of 0.1.0..7e5b40a (one new input, `expect` on
`GET /api/v1/node/peers`, 1 to 1000). Again on 3971a08 (the same tree as
the squash outside TODO/): check exit 0, release 585 passed, 1 skipped.

Squashed onto develop as c85095c ("Version 0.1.1: claims walk, node
checks, refill, Dagda 0.8.5"), main fast-forwarded to it, annotated tag
0.1.1; develop, main, the tag, `feature/upgrade-claims` (3971a08) and
`feature/repo-store` (283f046) pushed to GitHub and the forge.
`feature/figures` (tip ede2519, inside `feature/upgrade-claims`) deleted
locally with its clean worktree.

Packages, from the tag with the suite inside, staged unsigned with NOTES
in `tomcully-apt/incoming/ilmarinen/0.1.1/`:
- arm64, on a build node from a fresh clone: 585 passed, 1 skipped;
  lintian's one warning `no-manual-page [usr/bin/ilmarinend]`, accepted
  for 0.1.1 (Lir). `ilmarinen_0.1.1_arm64.deb` 5fc0a539...8f4c92, dbgsym
  efbe2083...dfff5d.
- amd64, `.github/workflows/packages.yml` run 49126653688 (84871d3): 585
  passed, 1 skipped; lint with that warning let through for 0.1.1 alone.
  `ilmarinen_0.1.1_amd64.deb` 799a818b...c38f742, dbgsym
  b753f875...c144a3. Run 49124138768 failed at build-dep (apt took Dannan
  0.15.0; the pinned versions are now installed first, 63168b8); 49126535466
  was cancelled for the lint step.

Hosted CI, nothing enabled: `ci.yml` and `codeql.yml` disabled_manually
2026-12-10 18:32Z; last runs 48609811221 and 48593149349 failed (Dannan not
found by CMake). 0.1.1's `ci.yml` steps, each once cold on a build node:
release 585/1, clang 585/1, coverage 94.4% lines (10213 of 10814) and
97.0% functions, admin exit 0, check exit 0 (in the clean tag clone: the
synced tree's `.git` on the node is feature/ssh's, so `check` there listed
files develop lacks). `codeql.yml` is build-mode none and runs only on
GitHub. All to Lir.

The stray branches named HEAD on the forge: the git client. Pushing
`refs/remotes/origin/*:refs/heads/*` sends the symref origin/HEAD; with git
2.56.1 `^refs/remotes/origin/HEAD` does not stop it, `^refs/heads/HEAD`
does; shown against a local bare repository. GitHub accepts the branch as
the forge does (shown on both, then deleted). Tom: no forge change, no ref
log. Revocations: Ilmarinen touches none (develop indexed and searched).

## 2026-12-11: hosted CI's pins, and the restore guide

`feature/upgrade-claims` at 8a2c33c, pushed to the forge by name. The hosted
job names the runtime packages at the versions of the -dev ones; it has not
run, the workflow being disabled. The install guide says a restore without
the mark loses writes at every node. Documents and workflow only, so no gate.
The deploy steps check each state disk before the first node is stopped.

## 2026-12-11: the node's figures and the 503 log, under the sanitizers

`feature/figures` at ede2519, on build-1 with Dagda 0.8.2 and Dannan 0.14.1:
the nine suites it touches pass, 81 of 81 under TSan and 81 of 81 under ASan,
no report. Merged into `feature/upgrade-claims` as af0d005, which differs from
what was tested in `docs/install.md` only, and pushed to the forge by name.
Both are unproven on a serving node until the rehearsal's `full` step. The
install guide there now says why a restored node is marked and how a backup's
age counts.

## 2026-12-11: the refill tests pass 20 of 20 with the fixture fix

Under TSan on build-1, Dagda 0.8.2 and Dannan 0.14.1, 8930c26:
`RefillTest.TheDeadlineEndsItBetweenObjectsAndAnotherRunFinishes` and
`ApiServiceTest.ThisNodesStoresAreFilledAgainForAnAdministratorOnly`, 20
passes of 20 each, no report. Then the touched suites at 701370f: 74 of 74
under TSan and 74 of 74 under ASan, no report. `feature/upgrade-claims` was
then pushed to the forge by name, unmerged. Also done that day:
how long a backup stays good, in the upgrade plan and the install guide.

## 2026-12-11: why the refill tests failed

Under the sanitizers one test of 74 failed in each run, an object it had
removed being back at the node before the refill counted it. Two causes, each
shown under TSan on Dagda 0.8.2:

- **A copy still owed when the push answered.** Without a wait the
  RefillTest failed 3 of 20, each time with copies owed; with a wait for
  nothing owed, 0 of 20. The ApiServiceTest failed 2 of 20 either way.
- **A claim still being made behind a commit's answer.** The committing node
  claims the commit's objects everywhere, and a node asked to claim a CONTROL
  object its store lacks fetches it first. A temporary test held that claim,
  emptied node 0 and let it go: the object came back 20 times of 20. With the
  claim finished before node 0 was emptied: never, 20 of 20.

So the fixture's `landed` waits until every node has the objects, nothing is
owed, and `replication_pending()` is 0 at every exchange of every node. No
retry, no sleep, and nothing added to the product (Lir agreed). The temporary
tests were never committed; they are kept in the ignored `build/`
(`repo_refill_test.with-proof.txt`, run by `claims-proof.sh`).

## 2026-12-11: the CONTROL count's script

- `build/control-count/count.py` (gitignored): which ids a node's CONTROL
  store has a record of, by headers alone, writing nothing. 15 of 15 tests on
  a build node; of 13 broken copies the tests catch 12, and the last changes
  nothing, since a second check covers it. Not tried on a store a daemon
  wrote: none was left on the build nodes.
- Found by reading, the live code being the same there: an LFS upload is
  answered after one copy of every piece is on disk, as a push is (design
  4.4). The live build shows neither its owed counts nor Dagda's repair
  figures.

## 2026-12-11: the refill command

- `POST /api/v1/node/refill` (bc4d243, on `feature/upgrade-claims`, local):
  every CONTROL object and piece of data the directory and the shards name is
  fetched to the node's own stores when they do not hold it; what no node
  supplied is named. The API's new tests were red on stubs first. About 490
  lines of code and 570 of tests, against 350 and 350 estimated.
- `AnEmptiedNodeHoldsEveryObjectTheShardNamesAndASecondFillFetchesNothing`
  failed some runs, the test's fault: it waited for every DATA claim at one
  node, and Dagda claims a DATA object on the first two nodes, in placement
  order, that hold it. It now waits for the CONTROL claims, made after them,
  and requires each DATA object claimed on two nodes at least.
- Release build on Dagda 0.8.2: the touched suites 74 of 74; `RefillTest.*`
  25 rounds of 25. TSan and ASan, build-1, the 74 tests of the
  touched suites: no report, 73 passed and one failed in each (`ACTIVE.md`).

## 2026-12-11: Dagda confirms the CONTROL store's format

- Read from 0.8.4's code by Dagda: the record header is as read here, with
  four rules added, now in `2026-12-10-dagda-upgrade.md`. Dagda also accepts
  that the live stores were first written with the random author per space.
- `rehearsal.sh` mended: it called itself by a name the shell could not find
  when run with `sh`, so `restore` failed at its fsck. Never run on a cluster.
- It refuses a live node by name, address and installed files, and runs only
  on a build node. Dry run on the Mac with stand-in commands: 365 tries, all
  refused; `replace` and `restore` at each node changed that node alone.

## 2026-12-11: 0.1.0 served by apt; how the live stores were made

- The apt repository serves ilmarinen 0.1.0 for arm64 (its index read).
  `LLMS.yaml` has its `distribution` entry again, and `docs/install.md` says
  how to install from it.
- For Dagda and Lir, from records, git and code, no live node read: the live
  stores were made once, by Dagda 0.5.1-19; no register names an object; no
  block cache is on. The reasons are in `2026-12-10-dagda-upgrade.md`.
- Lir asked for forge repositories `macha-core-npm` and `macha-client`: both
  were there already, public, with main behind GitHub's. Nothing was made.

## 2026-12-11: the live copies counted; the replaced-disk case written

- A read-only copy census, on Lir's word, at site A, of the repositories
  copied in on 2026-12-03: 123 of 124, 1394 pieces, all at three copies.
- `rehearsal.sh` has `replace <n> kept|lost`. Reading it found a fault, mended:
  the limit's check overwrote the node's number, so it would always have
  emptied node 3. Syntax checked, not run.
- 0.1.1's restore runbook says a node that lost pieces is not counted on to
  refill (2d9475d, on `feature/upgrade-claims`, local).

## 2026-12-10: LLMS.yaml corrected on develop; one live copy count

- `LLMS.yaml` read against develop (Tom's order, through Lir) and corrected
  in one commit (14b0c4f): `checked_against` 0.1.0, and no `distribution`
  entry, as the apt repository does not serve the package yet. Its checker
  passes.
- One read-only copy census, at site A, of one repository (Lir's word): one
  pack piece, 3 copies wanted, 3 held, none absent, unanswered or owed; its 3
  CONTROL objects are not counted by Dagda. One small pack, so it says
  nothing of large pushes.
- The rehearsal's script has its speed limit and large-push check (`limit`,
  `slow`). Syntax checked, not run.

## 2026-12-10: 0.1.1's code checked on Dagda 0.8.2

On the local branch `feature/upgrade-claims`, not yet the gate, which runs on
Dagda 0.8.4.

- Tests first: against empty sources 18 of the 20 new tests failed as they
  should; the lone node's and the routes' 503 pass without the code. The claim
  walk's test could start before every node stood at one head; mended
  (dbbf583), it passed 150 times of 150.
- The whole suite, release, build-4: 564 passed, 1 skipped
  (`DirectoryTest.MembersAreListedInPages`), 0 failed.
- TSan, then ASan, build-1, on the suites the branch touches: 58 passed under
  each, no findings.
- Hosted CI's jobs, their commands taken from `ci.yml` and run in clean
  containers on build-4 (`build/hosted-ci.sh`): check passed; release and
  clang 564 passed and the same 1 skipped; coverage the same, functions 96.9%
  (1755 of 1812); admin failed at `npm ci`, as the branch was cut before
  `admin/.npmrc` (0f302ef), and passed once develop was merged in (bb5a6a0).

What the branch holds (8789684, develop merged in): `repo/control_claims`,
`node/peer_check`, their REST routes (administrators only), `openapi.json`,
`docs/api.md`, the restore steps in `docs/install.md`, hosted CI's new
workflows, and `LLMS.yaml` at the format's 0.7.0 (its checker passes).

- the walk that claims every index and tree node again after the roll,
  and proves it on each node. By space, not by repository: for each
  shard, the whole tree at its committed head gives every present pack's
  index, the multi-pack and reachability indexes, each under its
  candidate's dot, and the tree's own nodes (`TreeShape::collect_nodes`)
  under the latest dot the head's clock covers; the directory has tree
  nodes only. The head is found through `Node::spaces()`
  (`Spaces::find`, `Space::fields(view).root`), as Dagda's
  `heads/register_reachability.cpp:50` does. Then, per dot,
  `Claims::retain(control, ids, dot, writer, deadline,
  Scope::every_node)`; `Claims::retained`, which answers for its own
  node only, is asked on each node. The copy census is not reused: it
  goes by repository, drops the dots and sees no tree nodes;
- the test that a restored node has caught up, where an operator can
  read it (our own "ready" passes a node alone): `Heads::caught_up` at
  `Freshness::fresh` for the directory and every shard, with two peers
  compared, none behind and none unheard;
- the two owed counts (`DistributedStore::owed_count` and
  `control_owed_count`), readable on a live node.

Written since, not run: the rehearsal's script (`build/rehearsal/`). Dagda's
test that a tree space with no provider keeps what its head names passes in
0.8.4's gate (5fc3567e).

## 2026-12-10: 0.1.0 released

- The gate, in two parts (Lir agrees): check, release, clang, asan, tsan,
  coverage and fuzz on 0b9986b, admin on 0f302ef; the counts are below.
  From 0b9986b to the tag only documents, `LLMS.yaml` and `admin/.npmrc`
  differ, nothing the daemon or its package is compiled from.
- `LLMS.yaml` read whole, corrected and validated before the tag.
- The package built from a fresh clone of the tag on build-1 (nocheck, one
  core) against libdannan-dev 0.14.1 and libdagda-dev 0.8.2, and staged for
  Tom to sign; Lir has the sha256s. `ilmarinen_0.1.0_arm64.deb` is
  417540a29bf63aa9139394042d2cedbe33de5aef2d1c42f4c6d9a07abbb69aa2. Not
  installed anywhere.
- The history rewritten (Tom's yes here, 2026-12-10): site, node and lab
  names left every file and message. 368 commits compared, 0 wrong, nothing
  found by the search; outside `TODO/` every tree is identical; authors and
  dates kept. Force-pushed to GitHub and the forge, each branch guarded by
  its old tip: main, develop, feature/ssh, feature/repo-store, and on the
  forge its two dependabot branches. The old ids and a whole bundle of the
  old history stay on Tom's machine, never pushed. GitHub's two pull request
  refs keep old commits until its support removes them.
- Made on the forge with Tom's yes: tomdionysus/tir-admin (default branch
  develop), tomdionysus/LLMS.yaml (main) and tomdionysus/tir-admin-ui
  (develop), public and empty, each with its own token file; git answers for
  all three with and without the token.
- Branches deleted on Tom's yes here, their content first shown to be in
  develop. On both servers, feature/repo-store, tip
  283f046b776cb8828056142b5f2ecf327294fb73: its tree is the tree of
  d7026ff, the squash commit of 0.1.0's work in develop. On the forge only,
  dependabot checkout-7, tip
  ead2f80f4fc82f84ce0ceaf5e1272d9402f79844, and
  codecov-action-7, tip
  e0ff6a276cc69a6e4d9c5aa0292bac5bdf91cf80: merging
  either into develop changes nothing.

## 2026-12-10: the node that stayed behind after a split

- In the simulated cluster (Dagda 0.8.2, Dannan 0.14.1) a node cut off did
  not fetch, after the heal, what its peers had committed. The cause was our
  test fixture: `SimStoreOptions::maintenance` is false by default, and
  Dagda's maintenance is what runs the convergence. With it on, as
  `ilmarinend` has it, the node had caught up with both peers 171 ms after
  the heal, and 155 ms when asked while cut off (one run of each, on
  build-4). No test's bound was lengthened; nothing for Dagda to fix.
- On `feature/upgrade-claims` (859cd2b, local): the peer check's test made
  deterministic, and one case with maintenance on kept as a test.

## 2026-12-10: the 0.1.0 gate's fourth to eighth steps

- asan on main 0b9986b, cold, on build-1: 545 ran, 544 passed, 1 skipped
  (`DirectoryTest.MembersAreListedInPages`), no sanitizer report.
- tsan, the same commit and node, cold: 545 ran, 544 passed, the same 1
  skipped, no sanitizer report.
- coverage, the same commit and node, cold: 545 ran, 544 passed, the same 1
  skipped; lines 94.3% (9663 of 10250), functions 96.8% (1709 of 1765).
- fuzz, the same commit and node, cold: all 16 targets, 60 s each under ASan
  and UBSan, no findings.
- admin, the same commit and node, Node 24.23.0: failed at `npm ci`, the lock
  out of step with npm 11's reading of `file:` dependencies. Fixed by
  `admin/.npmrc` (0f302ef, `install-links=true`, npm 9's default); cold on
  0f302ef: 109 packages from the unchanged lock, typecheck and build clean.
- `LLMS.yaml` read whole against the release, as Tom's order of this day asks:
  25 paths and every link resolve, the API claims match `openapi.json`,
  the four projects named are public; two repeats cut; validated.

## 2026-12-10: LLMS.yaml finished for 0.1.0, and the live upgrade worked out

- `LLMS.yaml` says what is post-quantum (e09f69e): the HTTPS listener takes
  X25519MLKEM768 from a client that offers it, and X25519, P-256 and P-384
  alone, tried with `openssl s_client` against a live node; traffic between
  nodes is X25519 alone (Dannan's `net/channel.cpp:236`, `:380`). Validated
  against the released schema. No code changed, so no gate step was rerun.
- The Dagda 0.8.3 upgrade, from Dagda's five answers and their code, read
  here: the indexes and tree nodes are claimed again by a walk of ours;
  nothing frees them before it; a restored node stays away from clients
  until a fresh caught-up answer covers both peers. Nothing was run
  (`2026-12-10-dagda-upgrade.md`).

## 2026-12-10: the overflow fix, Dagda 0.8.2, the gate's first three steps

- The first 0.1.0 gate, on main 428fb60 (clang on d7026ff), build-3:
  check, release and clang passed; asan, tsan and coverage cold, each 543
  passed, 1 skipped (`DirectoryTest.MembersAreListedInPages`), no sanitizer
  report; coverage lines 94.3% (9660 of 10247), functions 96.8% (1709 of
  1765). fuzz failed on one finding, `api_body`: a token's `expires_at` of
  year 4054 overflowed int64 nanoseconds. Superseded by the gate below.
- 7b4e4bc, test first (the test and the seed watched failing): a time past
  2262-04-11T23:47:16Z is refused where it is read, 422 naming the member
  and the limit (Lir accepts 422 for the 400 of the note).
- 51200cb: 0.1.0 on Dagda 0.8.2; release, clang and coverage link the
  installed libdannan-dev and libdagda-dev. Cold release on build-1
  before the commit: 544 passed, 1 skipped; the repin broke nothing.
- main fast-forwarded to 0b9986b on both remotes. The gate on it, cold, on
  build-1: check passed (266 files); release and clang each 544
  passed, 1 skipped (the same test). asan started detached.
- On the forge, on Tom's answers here: `tomdionysus/ath` (public) and
  `<a private repository>` (private), each with a repo:write token in a
  0600 file, proved by ls-remote; both sessions report their first push.
- `LLMS.yaml` written and linked from `README.md`, for 0.1.0: valid against
  the released v1 schema, every path and cross-reference checked.

## 2026-12-08: Tom's answers; the kex on site B and site C

- Tom answered five questions (AskUserQuestion): a minor or patch release
  is tagged on main as soon as its full gate passes (CLAUDE.md says so);
  the reach index orders afresh each build (the design says so); no
  work-class scheduler until repack; `api` and the frontend's paths to be
  reserved as owner names; the kex change on site B and site C.
- sshd on site B, then site C: `KexAlgorithms mlkem768x25519-sha256`
  (`/etc/ssh/sshd_config.d/00-pq-kex.conf`), each behind a 10-minute
  armed revert (`kex-revert.timer`), reloaded, a fresh login proven, a
  curve25519 client refused, Macha's HTTPS answering 200; the revert
  then disarmed. All three sites are mlkem-only. Board note posted.

## 2026-12-07: stateful v0 negotiation; 0.1.0 clang step

- Forge tokens for Mimir, Louhi and Kvasir (Tom's word here, one
  AskUserQuestion each): repo:write for tomdionysus, each in a 0600 file
  beside the others, never printed, each proved by an ls-remote of its
  repository (all three there since the 2026-12-03 copy); each session
  told the remote, the credential helper and the push rules.
- The asan finding fixed (428fb60, the fixtures borrow the base fixture's
  sim time) and main fast-forwarded to it (Tom's word); asan runs cold on
  428fb60. The plan audited against its dependencies' code and plans
  (b875dac).
- Lugh mirrors to git.tomcully.com (Tom's word here, while paused): a ninth
  repo:write token, `lugh.token` (0600, never printed), proved by an
  ls-remote of tomdionysus/lugh (there since the 2026-12-03 copy); Lugh
  told to mirror, then pause again.
- The stray `HEAD` branches on the forge deleted (Tom's word here): of 128
  repositories listed, only lugh still had one, made by Lugh's push of
  `refs/remotes/origin/*` even with `^refs/remotes/origin/HEAD` given; its
  other refs unchanged. claim-board is not on the forge.
- The 0.1.0 gate on main d7026ff, build-1, cold: clang 543 passed,
  1 skipped (`DirectoryTest.MembersAreListedInPages`).
- On feature/ssh, test first: 15fefdb, stateful v0 negotiation as git's
  get_common_commits without --stateless-rpc. The needs are answered
  before a have is read; each round of haves is answered at its flush,
  have_obj, the last common have and a sent ready kept across rounds.
  `protocol::HavesReader` reads the rounds, bounded over all of them;
  `V0FetchCommand::round()` feeds it. UploadRequest and HavesReader 3 new,
  V0FetchCommandStateful 5 (watched failing first), 33 of 33 filtered on
  build-4; the upload request fuzz target reads both ways, 60 s and
  30 s clean.
- site B joins the cluster by connecting out (Tom): its backup line
  removed from site A's and site C's HAProxy, both backends up, git
  through both public addresses, Macha's names and <another hosted site> 200.

## 2026-12-07: SSH keys over the API and the keys command; 0.1.0 release step

- The 0.1.0 gate on main d7026ff, build-1, cold: release 543
  passed, 1 skipped (`DirectoryTest.MembersAreListedInPages`); counts sent
  to Lir.
- On feature/ssh, test first: bb87402, the key REST endpoints
  (`POST /api/v1/users/{id}/keys` for an administrator's admin token;
  `GET` and `DELETE .../keys/{64 hex}` for the key's user or an
  administrator; 409 for a key held, the comment not kept), with the
  OpenAPI document and `docs/api.md`; ApiModel and ApiService 36 of 36.
  5d055cf, `ilmarinen-ssh keys`'s answer (`ssh/authorized_keys.h`): one
  `restrict,command="<helper> serve SHA256:<fp>"` line for a held key,
  nothing otherwise, every other type refused before the `KeyDirectory`
  port is asked, the answer posted; SshAuthorizedKeys 5, all Ssh* 45 of 45
  on build-4.

## 2026-12-07: SSH's parsers, 0.1.0 on main, the site A kex, mirroring

- d7026ff: feature/repo-store squashed onto develop with the CHANGELOG and
  the docs for 0.1.0, and main made from it on the maintainer's word
  through Lir; the gate on main runs once, each step cold (check passed).
- On feature/ssh, test first: 3ba2785, the forced command's parser and the
  `ilmarinen-ssh/1` frames, each with a fuzz target (SshCommand 13,
  SshFrame 14); d733a3a, the public-key parser, ssh-ed25519 and
  ecdsa-sha2-nistp256 only, canonical base64, each blob checked to its
  type's exact fields, ssh-keygen fixtures under `test/fixtures/ssh-keys/`,
  with a fuzz target (SshPublicKey 13). On build-4: 42 of 42 (with
  FuzzSmoke 2).
- site A's sshd is mlkem768x25519-sha256 only (Tom's word): an armed
  revert, a reload, fresh logins as root and tom, a classical client
  refused, then the revert disarmed.
- Mirroring to git.tomcully.com is live: eight repo:write tokens for
  tomdionysus, one per session, each in a 0600 file, each session told.
- The plan cut to the current state (Lir for the maintainer): ACTIVE.md
  680 lines to 275.

## 2026-12-07: SSH's first pieces, the release rule, the sshd inventory

- d71cf76: `Push::whole()` tells a stream transport (SSH) that a push's body
  is complete without its end of stream: no commands, no pack expected, or
  the pack's checksum read (`ReceivedPack::checksummed()`). Watched red, then
  19 green (PushTest, ReceivedPack*) on build-4.
- 2f0e781: `tools/build-deb.sh` calls a deb a release, and `--stage` copies
  it, only at an exact x.y.z tag on main with a clean tree; anything else is
  a snapshot, said so in its changelog line (Lir, 2026-12-07: deb signing
  withdrawn, snapshots go to the nodes directly). Syntax-checked; not yet run.
- The sshd inventory for the maintainer's choice (c), mlkem768x25519-sha256
  only on port 22, sent to Lir (`build/ssh-inventory-2026-12-07.md`) and
  accepted with points a to e; held on F3 (an unknown address and logins).
- Lir told what 0.1.0 owes: the maintainer's word on merging and main, the
  scope, CHANGELOG.md, the docs against the code, the full matrix once.

## 2026-12-06: Dannan 0.14.1 and Dagda 0.7.1 repinned, opt-new12 deployed

- 62e8e03: Dannan 0.14.1 (a stale exchange's late respond, write, end or
  read does nothing), and the HTTP server built with its own logger, so a
  current exchange dropped unanswered WARNs. Release 542 on build-4,
  the reproduction passing; check clean. Staged as opt-new12 (ilmarinend
  b9a2026c) and deployed on site B, site A and site C, each with
  health, info/refs and a clone, 0 WARNs.
- The site C control on 0.14.0: 0 500s in 8,059 sequential clones through
  its own HAProxy (the first attempt was void: straight to :8443 without
  PROXY v2, every connection reset).
- 0793f20: Dagda 0.7.1 (0.7.0's library, a test fixed; the apt
  repository's release) and `debian/control` moved to Dannan 0.14.1 and Dagda
  0.7.1. Release 542 and check clean on build-3 (a first run failed
  the Boost check on a stale libdannan.so.0.13.0 in the warm tree, removed).
- Aonbharr's forge token made on Tom's word; Aonbharr mirrors to
  tomdionysus/aonbharr.
- The 0.14.1 proof: three runs under the full concurrent load (site A
  4,618, 6,217 and 2,949 clones; run 2 without site C's local loop, a
  quoting bug in the script, fixed) had 0 500s, 0 other failures and 0 WARNs
  on every node. Run 3 stopped on order when the bar was withdrawn.
- 0f4a0c5: `debian/rules` installs into debian/tmp, so
  `debian/ilmarinen.install` governs what ships (the first package build
  found nothing to install). `build/deb-in-container.sh` builds in a clean
  trixie container (`--userns=host`, the nodes' docker remaps users).

## 2026-12-06: item 8 (Git LFS) and step 5 (the name) proved on opt-new11

- LFS: `git lfs push --all` of miach (19 objects, 3.1 GB) to site A in
  290 s, through `build/first-cluster/lfs-proxy.py` (which now also tunnels
  the public origin, :443, that the nodes name in LFS hrefs; its 403 on
  that name was the first push's "Forbidden", not Ilmarinen's). Then an LFS
  clone from each site with `lfs-verify.sh`: all 19 objects identical to
  GitHub's and refs equal, site A 169 s, site C 1041 s, site B (ssh
  tunnel to its LAN :8443) 909 s.
- Step 5: certbot DNS-01 (rfc2136, ECDSA) renewal dry-runs pass on all
  three nodes; site B's first failed on a stale TXT answer at the CA, its
  rerun passed.
- The keep-alive 500: Dannan's fix is on `fix/exchange-serial-0.14` at
  4826417 (0.14.1, untagged), with Ilmarinen's reproduction as its test.
  Every Ilmarinen read of `head()` precedes its answer, so the remaining
  0.14.1 limit (head, client, scheme read the current request) does not
  apply. Packages wait for the tag (Lir).
- Gate: none run this session (no code change); suite as at d888d75.

## 2026-12-06: Boost only through Dannan, redeployed as opt-new11

- 18eaf2e: Ilmarinen takes Boost only through `dannan::dannan`, and
  `tools/ci.sh pinned-boost` refuses a build that reads `/usr/include/boost`.
  This is the cause fix for the differing library builds: Boost was found
  twice (Lir approved it as a cause fix).
- Gate, from an empty tree on build-4: release 540 passed, check clean.
  `pinned-boost` found 0 system Boost paths; the 1.92 paths were ilmarinend 7,
  libdannan 55 and libdagda 5. A second configure rebuilt nothing, and the
  bytes were unchanged.
- opt-new11 is ilmarinend 7f59b523, libdannan 2e971a42 and libdagda f72d75ba.
  It went out one node at a time, each behind an armed revert with
  `restart-proof.sh` running: site B, then site C (15:35Z), then site A
  (15:38Z). All reverts were disarmed, and all three nodes run identical bytes.
- The proof loops: site B all ok, site C all ok, site A 1 failure in 333
  clones. At 15:40:27Z the POST ls-refs got HTTP 500, which is Dannan's answer
  to an Exchange dropped unanswered. It is open as Next 1 in ACTIVE.md.

## 2026-12-06: operational checks 8 and 9, the split, on the cluster

- 08:40:20Z: on site A (site A) an nft table dropped ilmarinend's cluster
  traffic to and from site B and site C (7447 in; user ilmarinen out,
  except git's 8443), with a 30-minute revert armed and a board note. Macha,
  HAProxy and git were untouched. The cluster sessions dropped by 08:40:54Z.
- Check 8: a different commit was pushed to `main` on each side (A to
  site A, B to site C), and both were acknowledged. Each side advertised
  its own commit.
- Check 9: the rule was removed at 08:41:25Z and the revert disarmed; the
  sessions were back within 3 s. By 08:41:32Z all three nodes advertised
  `main` as the candidate the cluster's order puts first, and both candidates
  under `refs/ilmarinen/conflicts/refs/heads/main/{1,2}`. A client fetched
  both, merged them and pushed through site C with old value candidate 1.
  By 08:41:57Z all three advertised `main` whole (b965444, no conflict refs).
  A fresh clone from site A passed fsck.
- Afterwards: no rule and no timer were left; macha, haproxy and ilmarinen
  were active.

## 2026-12-06: the copy census (on `feature/repo-store`)

- `repo/copy_census.{h,cpp}`: `CopyCensus` lists what a repository's
  record names at one head (each present pack's index and pieces, the
  multi-pack and reach indexes, each once, bounded by `max_objects`) and
  asks Dagda's copy count (`Objects::copies`, an injected `CopyCounter`)
  of each piece, at most `in_flight` at once. The indexes are CONTROL
  objects Dagda does not count: listed as `uncounted`, never as held.
- `GET /api/v1/repos/{id}/copies`, administrators only (anonymous 401,
  others 404, 503 until the shard spaces are open or the census
  finishes); `copies_json`; openapi.json; wired in `tools/ilmarinend.cpp`.
- The tests were written after the code, not before. The first gate
  (537 passed, 3 failed) found that Dagda counts DATA only, which the
  census now follows.
- Found: a CONTROL object written by a lone node never reaches nodes that
  return (Dagda's gap, confirmed by Dagda; the maintainer decides its
  fix). Check 7 waits on it.

Gate (build-4): release 540 passed of 540, check clean.

## 2026-12-06: 4d, the repin to Dannan 0.14.0 and Dagda 0.7.0

- ee8734c: pins at Dannan 0.14.0 (data-lane reassembly pauses a reader the
  ledger cannot hold instead of dropping the control session; Boost
  1.92.0) and Dagda 0.7.0 (contract 7, unchanged). `ReaderLimits::
  pieces_in_flight` and its held/release mechanism removed, as Lir ordered,
  with `PackLayouts::piece_bytes`, its only user. The test that proved the
  piece bound was rewritten to prove the bound that remains (`in_flight`):
  count unchanged. `PackStoreOptions::pieces_in_flight`, the store's own
  bound, stays.
- b136c8e: the counters line carries `release_waiters` and
  `release_waits` (Dannan 0.14's readers paused on a full ledger), to watch
  on site C; the test failed on the old line first (531 passed, 1
  failed), then passed.
- Gates on build-4: release 532 passed, check clean, for each; the
  last from an empty build tree.
- Deployed: opt-new9 (ilmarinend 40236f96, libdannan.so.0.14 113abf9d,
  libdagda.so.0.7.0 bd0c4bf6) to all three 07:10-07:13Z, then opt-new10
  (ilmarinend 58d5b317, the same libraries, from the clean build)
  07:58-08:00Z, each behind an armed revert, ready within a second of
  catching up, Macha and HAProxy untouched, revert disarmed after checks.
  Docker clone, warm: site A 4-5 s (7.3 before), site B 24 s (34.3),
  site C 28-33 s (185.0); clones fsck clean.
- Incident: the first opt-new10 was staged with opt-new9's libraries while
  its binary was linked against libraries the red run had rebuilt
  (libdannan f72d75ba, libdagda 2e971a42, both different from the same
  tags' clean build); it crash-looped on site B (glibc mutex
  assertions, SIGSEGV) about 07:38Z and was reverted by hand within two
  minutes. Fixed in procedure: `build/first-cluster/stage.sh` copies the
  binary and the libraries `ldd` names from one build tree and compares
  hashes. Cause found later the same day: Boost found twice (`ACTIVE.md`,
  Next 2): a fresh tree compiles against Debian's 1.83, a reconfigured one
  against the stack's 1.92.

## 2026-12-06: the restart 503, fixed and proved

- Cause (site B, opt-new7): readiness turned ready when the shard spaces
  opened; a fetch was told caught up at a head not yet decoded and the
  meta read there failed, a 503 HAProxy (TCP mode) passed on; and a stop
  closed the listener with no not-ready window. Lir approved three cause
  fixes, test first, no timer but the drain's.
- (b) 386ef79: a snapshot load whose read at a caught-up head fails takes
  its peers' heads once and reads there. Its test
  (`ANodeBackFromAwayLoadsWhatItsPeersPushedMeanwhileAtTheFirstLoad`)
  passed before the fix as well: the simulation decodes the head before
  the load asks, so the test guards the behaviour but did not reproduce
  the race. A finding, not hidden.
- (a) f9d8a18: `node::CaughtUpGate`: ready only once every shard space and
  the directory's has caught up with its peers (or no peer holds it) and
  read converged once; a failed read retries on the next notice. Five
  tests, the lone node among them. One test first asked that a node cut
  off again just after ready still read every tree node; that is Dagda's
  owed copies, not readiness, and the test now reads while connected.
- (c) aa89779: `node::ServiceDrain` and `https.drain_grace_ms` (default
  15 s, HAProxy's (fall + 1) x inter, refused unless shorter than
  node.drain_ms); stepped-clock tests: readiness falls first, the listener
  closes only after the grace. Wired in 1a5c936.
- Gates on build-4: release 532 passed (from 523), check clean.
- Deployed as opt-new8 (ilmarinend 9bb53b67) to all three, and on each
  the `ilmarinen` backend gained `option redispatch`, `retries 2` and the
  comment tying the check to the grace (`/etc/haproxy/haproxy.cfg.before-
  redispatch` kept), each under an armed revert, checked (git, Macha,
  athenasip) and disarmed. site C's log level is back to info
  (`/etc/ilmarinen/config.yaml.debug` kept). systemd's stop timeout is
  90 s, above the 30 s drain.
- Proof (`build/first-cluster/restart-proof.sh`): site B restarted at
  06:50:10Z while clones and info/refs looped through each site for 180 s:
  730 clones and 961 info/refs, all ok, zero 503s, zero refused connects.
  site B: not ready 06:50:10, listener closed 06:50:25, caught up and
  ready 06:50:25.
- The opt-new7 verify: 120 of 120 through every site, site C included.

## 2026-12-06: the piece cache charged to the ledger

- 6ab6b33: PackStore's cached pieces were Dagda read buffers, each pinning
  a 16 MiB extent lease, which filled site A's retained memory (726 of
  768 MiB, nothing reclaimable) and cut five clones of the 4b verify. A
  cached piece is now a copy charged to `piece_cache_owner` (hosted_first
  + 16) as speculative and reclaimable memory, shed for a higher class
  (law 4, discipline 5); a piece refused by the ledger is served uncached.
  `ByteCache::erase` drops a key only while it holds the value named.
  Tests: `ByteCache.ErasesAKeyOnlyWhileItHoldsTheValueNamed`,
  `PackStoreTest.CachedPiecesAreChargedAtTheirSizeAndShedForForeground`.
  Gates on build-3: release 523 passed (from 521), check clean.
  Staged as opt-new7; deploy waits for site C's verify.

## 2026-12-06: the commit-graph walk, injected deadlines, the client probe

- The commit-graph walk (4499542; design 4.5 amended): the reachability
  index answers a walked commit's tree, parents and time with no read; a
  commit it lacks, or one whose parent or time it cannot vouch for, is
  read; the parents of every queued commit are asked together
  (`WalkLimits::batch`, 256), a generation per round trip. Both fetch
  paths pass the snapshot's ReachView. Gap, reported to Lir: a single
  first-parent line with no index yet still reads one commit per round
  trip. Five tests (`repo_walk_graph_test.cpp`).
- IoC (3808faf): PackStore and the snapshot load measure deadlines by
  Dannan's `TimeSource` (the root's `SteadyTimeSource`, the simulated
  world's time in the fixtures); `PackStore::make` removed; the deadline
  timer sleeps `wake_within` and looks again. `lfs_store`, `push` and
  `serve` still read the steady clock: IoC conformance, later.
- Gate on build-3: release 521 passed (516 before, plus five),
  check passed. Deployed as opt-new6 (ilmarinend 18c3e77b) to all three
  nodes with armed reverts, each cancelled after a clone, Macha and
  HAProxy checked.
- The git HTTPS client probe (`TODO/2026-12-06-git-clients.md`): Debian
  13's git (libcurl-gnutls, GnuTLS 3.8.9 without leancrypto) cannot reach
  an X25519MLKEM768-only listener and cannot be configured to; Debian's
  OpenSSL curl can.

## 2026-12-06: the counters line, and Ilmarinen's Dagda ids for v20

- The node's counters line (978783b, node/counters.h, Dannan's ask): once
  a minute the retained-memory ledger (used, peak, capacity, reclaimable,
  shed, cancelled, waits) and the client's dials, connections_created,
  canonical, retired, dial_failures, pings and reused, logger
  `ilmarinen.counters`, to tell Dannan 0.13's silent closes apart. Six
  tests. Gate on build-3: release 516 passed, check passed.
- Answered Lir on layout v20: the Dagda ids Ilmarinen stores, with
  file:line, and the cascade through content-addressed pack indexes
  (ACTIVE.md, "Dagda storage layout v20").
- `/health` lists only checks that are not ready (Dannan 0.13.1,
  server.cpp:409-411); an empty list on a ready node is right. Dannan
  agreed.

## 2026-12-04: the IoC audit, and the progress counted while a walk runs

- Progress (83614ca): the walk filled `listed` only at its end, so a large
  fetch showed 0 objects until then and HAProxy cut it at the 120 s
  no-progress deadline (srsRAN_4G, docker). `Walk::found()` counts what
  the walk has found so far; both fetch commands feed it to band-2
  progress. Gate on build-4: release 510 passed, check passed.
- 4b on 83aa61db: site A and site B 118 of 120 (srsRAN_4G and docker
  cut at 120 s); site C 57 of 120 in 44426 s.
- The user-level IoC rule rewritten from the originals (T.O.M.S, AthenaSIP
  and Blackraven, the Macha and Tenkai rulings); Ilmarinen audited against
  it, read-only, for Lir (ACTIVE.md, "IoC conformance").

## 2026-12-03: deployed, and the index built for a fetch that finds it behind

- The 678e376 build (ilmarinend 83aa61db) deployed to all three nodes on
  Dannan 0.13 and Dagda as installed, each with an armed revert: healthy
  within 2 s, a clone through each public :443, Macha and HAProxy up.
- Found on deploying: the index was built only after a push, so every
  repository stored before then, and one whose build a lost node never
  finished, walked until its next push. `Snapshot::indexes_behind` (packs
  present, no usable index covering them all); a fetch that finds it so
  calls `Maintenance::after_fetch`, never waiting (law 2). A build that
  ended short is not repeated for a fetch until a push asks, the set
  bounded by `waiting` (discipline 2). Design 4.5 amended.
- Three tests (repo_maintenance_test): when the snapshot's indexes are
  behind; a fetch has them built; a failed build is not repeated for a
  fetch until a push.
- Gate on build-4: release 509 passed (506 + 3), check passed.

## 2026-12-03: the fetch answered from the reachability index

- repo/reach_select.h, `ReachSelect`. A fetch whose wants all have
  bitmaps sends the union of their bitmaps less the haves'. A have without
  a bitmap is walked back over the commit-graph to bitmapped commits, and
  the passed commits' trees are read for what no bitmap covers. A have
  tree is read the same way. blob:none drops unwanted blobs. It is sans-IO
  through the fetch's ObjectReader, and bounded by `max_objects`. A
  shallow fetch, any other filter, or a want without a bitmap walks.
- PackSender takes a listed vector and a `client_has`, from the walk or
  the selection. FetchCommand and V0FetchCommand take the snapshot's view,
  which GitService passes.
- Found in the gate, before commit: the first form marked only the gap
  commits' root trees. It sent again every object introduced between a
  have and its nearest bitmap; the fixture's have c2 got blob1 and blob2
  back. Design 4.5 is amended to read those trees, as git's pack-bitmap.c
  does.
- The reach-history fixture moved out of the builder test unchanged (its
  own commit).
- Tests:
  - repo_reach_select_test: 8, exact against a plain walk's reach, reads
    only uncovered trees;
  - fetch: 3, including a pack whose have-side trees and blobs are
    unreadable, served only with the index;
  - v0: 1.
- Gate on build-4: release 506 passed (494 + 12), check passed.

## 2026-12-03: the snapshot loads the reachability index

- `PackStore::reach`: read, parsed and bound to the multi-pack index it
  names, cached within `reach_cache_bytes`, one read per id at once;
  ReachView may hold its multi-pack index. `Snapshot::reach` and
  `reach_why`: candidates at the snapshot's head, at most
  `reach_candidates`, each within `reach_load`, used only while every pack
  covered is present; one that cannot be used leaves the fetch walking.
- Three tests (repo_maintenance_test): every node's snapshot holds the
  built index, one view shared; an index covering a removed pack is not
  used; bytes that are no index leave the load finished.
- Gate on build-4: release 494 passed (491 + 3), check passed. The
  walk does not use it yet.

## 2026-12-03: the indexes stored and maintained (c07c482, daac461, 468340c)

- The `<repo>/reach` key and `SetReachIndex`, named beside
  `SetMultiPackIndex` in one commit; `Repositories::reach_index`;
  repo/reach_command.h, the builder fed through an ObjectReader (2 tests).
  Gate on build-1: release 485 passed (480 + 5), check passed.
- repo/maintenance.h: the build under the lease `repo/<id>/maint`, with
  re-reads after its commit and its release (design 4.5 amended), builds
  and takings bounded by `rounds`; `after_push` one at a time per node,
  bounded wait; wired into GitService's committed push and ilmarinend
  (6 tests).
- Found in the gate: a claim `lost` because this node had not yet heard
  the standing record (another's claim, or a release) was ended short; it
  is now read by what stands.
- Gate on build-4: release 491 passed (485 + 6), check passed. Not
  deployed. Fetches do not use the index yet.

## 2026-12-03: the reachability index, built (98fe7c0, 623f41d)

- `PackIndex::locate`: an id's entry number (git_pack_index_test, 1).
- repo/bitmap.h: the set and its one greedy run-length coding, checked
  without decoding (4 tests). repo/reach_index.h: "ILRX" v1, its parser
  bounded and refusing (4 tests), fuzz target `reach_index` (registered,
  in FuzzSmoke). repo/reach_view.h: the index bound to its multi-pack
  index (2 tests). repo/reach_builder.h: sans-IO builder (6 tests, every
  bitmap checked against a plain walk).
- Found in the gate: one test case was wrong (an empty set of 7 codes as
  one of 6, so it was a valid set); the case now sets a bit past the
  objects.
- Gate on build-1 at 623f41d: release 480 passed (463 + 17), check
  passed. Nothing stores or uses the index yet.

## 2026-12-03: the piece bound and progress (dcaa811, d8baa61, b2d30b7)

- ObjectReader holds ranges so its outstanding ones touch at most
  `ReaderLimits::pieces_in_flight` (2) distinct pieces: a fetch's memory is
  bounded by its reader, the node cap gone. Test
  TheRangesOutstandingTouchAtMostTheBoundOfPieces.
- git's progress on band 2 (repo/progress.h, 4 tests), unless the client
  sends `no-progress` or takes no side-band; v2's "packfile" sent as the
  walk starts unless shallow-info comes first; three command tests.
- node/init.h no longer says a shard commit is majority-acknowledged.
- Gate on build-1 at the tree of d8baa61: release 463 passed (455 +
  8), check passed.

## 2026-12-03: the fetch streamed, the stopgaps removed (on `feature/repo-store`)

Lir for Tom: "Remove the keepalive and fix the real problem. We're not
writing a toy", and strip the node cap on piece loads.

- The node cap on pieces loading and its 120 s per-piece bound removed
  (d37858d); the fetch keepalive removed (d4712a9). Tests removed with
  them: PiecesAreLoadedAFewAtATimeHoweverManyReadsAsk,
  NoPiecesLoadingAtOnceIsRefused,
  APackfileOpensBeforeTheWalkAndAQuietOneIsKeptAlive,
  AQuietWalkOnSideBandIsKeptAliveAfterTheNak.
- PackWriter copies a stored entry's stream in parts (1e60845).
- The design's streamed fetch, progress lines and reachability index
  (8319ce1, design 4.5).
- FetchPack streams in stored order (3e28d56): header at once, entries
  oldest pack first by offset, spans within a piece, two in flight; a delta
  whose base comes later is read again after it; the header prepass gone.
  New tests: the header before any read, stored-order spans within pieces
  answered out of order, a delta stored before its base.
- Dannan sent the reproduction of control traffic starved by reassembly;
  its fix ships in 0.14.0.
- Gate at 3e28d56 (build-4): release 455 passed, check passed.

## 2026-12-02: the first cluster, and no special nodes (on `feature/repo-store`)

Plan item 12, steps 1 to 3 (details of the nodes in `CLAUDE.local.md`).

- Installed on the three nodes under `/opt` from a build against Dagda
  fc97bdc; custody as a sealed systemd credential (065b2bb), the unit making
  the DATA directory (f344763). HAProxy SNI pass-through on each, behind an
  armed revert, every other service proved before it was cancelled.
- `init`, a user and a repository through the REST API; the real `git`
  cloned, pushed to each node, fetched from the others, with a node down
  and with a restarted node catching up. On that (majority) binary a node
  alone refused a push with a bare "unpacker error".
- Tom's rule (2026-12-02): no special nodes; every write is accepted, even
  by a node alone (fc4c1ac, 43a59ac). Shards are not majority spaces;
  pieces `persisted`; a push acknowledged by its node; a fetch asks a
  bounded caught-up question and otherwise serves what the node has. The
  store's refusal of a pack is logged (2186d13).
- SSH goes through each host's own sshd (b9e0e54, 4e82c40).
- Gates: release at 4e82c40 431 run, 429 passed, 2 skipped; at 2186d13
  (Dagda fc97bdc, the cut test unskipped) check passed, release 432 run, 431 passed, 1
  skipped (DirectoryTest.MembersAreListedInPages).

## 2026-12-02: the minimal REST API (on `feature/repo-store`)

Plan item 10 is done but for its OpenAPI test, which waits on Dannan
0.14.0's `check_openapi`. The Dagda pin moved to b2d6ca3 first (9bb4d40).

- `api/model.h`: the request bodies (a new user, token, repository) read as
  untrusted input: one JSON object of at most 64 KiB, every member known,
  typed and within the directory's bounds, refusals naming the member
  only; RFC 3339 times in one spelling; records as the API shows them.
  Fuzz target `api_body`.
- `api/service.h`: `POST /api/v1/users`, `GET /api/v1/users/{id}`,
  `POST /api/v1/users/{id}/tokens` (the text shown once),
  `DELETE /api/v1/users/{id}/tokens/{token}`, `POST /api/v1/repos`
  (founded in its shard, majority held, then named), `GET
  /api/v1/repos/{id}`, and `GET /api/v1/openapi.json`, the document written
  in `ilmarinen/api/openapi.json` and carried into the library as it is.
  Errors are `{"error": {"code", "message"}}`.
- `auth/`: Bearer tokens beside Basic; a fourth scope, `admin`, which
  administers through the API for an administrator and reaches no
  repository through git. `access::resolve` by repository id.
- `directory`: a user and its first token in one commit.
- `node/init.h`: init makes the administrator (`init.admin`, default
  `admin`) with one `admin` token, printed once on standard output; run
  again it makes none; a name held by anyone else is refused.
- `node/settings.h`: `init.admin`, `https.public_url` (clone URLs).
- `docs/api.md`; `docs/install.md` and `config/config.yaml` for init's
  token and the first accounts.

Gate on the branch: release 429 passed of 431 (2 skipped: Dagda's list
clock, and the push with node 2 of three cut off, pending Dagda's survey
fix), check clean. 23 new tests and one fuzz target.

## 2026-12-02: smart HTTP and the package's files (on `feature/repo-store`)

Plan item 9 is done (e5750ca); item 11's files are written (e48cd65).

- `auth/token.h`: personal access tokens, `ilm_<id hex>_<secret base64url>`,
  one spelling, the record holding the secret's SHA-256, checked in
  constant time, expiry inclusive; scopes `repo:read` and `repo:write`.
- `auth/authenticate.h`: HTTP Basic (RFC 7617, canonical base64, bounded),
  the token's password checked against the directory, the user active and
  holding its name; no field is anonymous, anything else is refused.
- `access/access.h`: one level rule (public read, owner, administrator,
  organisation owner and member, grant), capped by the token's scope, and
  `resolve` over the directory's reads.
- `http/body.h` and `http/outbox.h`: a body read piece by piece, gzip
  inflated to a limit; an answer streamed with a high-water mark that holds
  store reads while the client is behind.
- `http/git_service.h`: `info/refs`, `git-upload-pack` (v2 `ls-refs` and
  `fetch`, v0/v1 stateless rounds) and `git-receive-pack`, the
  `Git-Protocol` header, 401 with a Basic challenge, 403, 404, 415, 413,
  and 503 with `Retry-After` until the shard spaces open or while the node
  is behind. An error after a v2 pack has started goes on side-band 3.
- `node/settings.h`: `https.listen.*`, `https.tls.*` (Dannan's listener
  settings), `https.trusted_proxies`, `https.idle_ms`. `ilmarinend` serves
  on the `https` listener with Dannan's `/health`, TLS required at start,
  reloaded on SIGHUP, the server stopped on drain.
- Tests: tokens, Basic and the level rule as units; and end to end over an
  in-memory connection to Dannan's server on three simulated nodes: a v2
  clone and a v0 round, a gzipped request, a push reported and then
  fetched, private-repository refusals, bad tokens, 503 before the shard
  spaces open.
- Packaging (not yet built: `libdagda-dev` 0.6.0): `debian/` after Lir's,
  the hardened unit, `config/config.yaml`, `deploy/haproxy.cfg`,
  `tools/build-deb.sh`, `docs/install.md`. The installed Dagda is found by
  `ILMARINEN_DAGDA_VERSION`, not the fetched commit.

Gate on the branch: release 406 passed of 408 (2 skipped), check clean.

## 2026-12-02: the daemon (on `feature/repo-store`)

Plan item 8 is done.

- `directory`: `settings/shards`, the cluster's shard count K (1 to 1024),
  written once (`set_shards`, conditional on none) and read (`shards`).
- `node/settings.h`: ilmarinend's own settings (storage.data.* required,
  storage.spool.path, storage.blocking_threads, init.shards), the Dagda
  store's options as Lir's with DATA required, the pack store's pieces cut
  at the store's extent size, the program's reader, and the command word
  taken out of a command line as that reader finds it.
- `node/init.h`: `ilmarinend init` writes K once; again with the same K it
  succeeds, with another it is refused naming the cluster's. It writes
  nothing into the shards: a first "mark" commit into each was built and
  dropped, as a shard commit needs a majority of the nodes holding the
  space, and the others open it only once they read K (the tests showed it:
  "held by 1 of the 2 nodes a majority of 3 needs"). A shard is founded by
  its first repository's commit.
- `node/await_shards.h`: a node started before init waits for K on Dagda's
  change notice and caught-up notice for the directory, converging before
  each read on the latter. A node's first head moves no head it had, so
  the change notice alone never told of it (proved with a probe: the
  caught-up signal went false, then true, as the head arrived).
- `tools/ilmarinend.cpp`: the composition root on Lir's pattern: the Dagda
  node made in `prepare`, the spool made, an Asio blocking pool (the pack
  store takes an executor; each call is bounded), the directory, the wait
  for K, the K shard spaces, readiness `ilmarinen.repos`; the stop order
  wait, services, pool, store. `ilmarinend init` runs the helper again
  without the word, with a node.

Gate on the branch: release 384 passed of 386 (2 skipped), check clean.

## 2026-12-02: the store driver (on `feature/repo-store`)

Plan item 7 is done, one test skipped on Dagda's fix.

- `repo/pack_store.h`: a pack's bytes cut at the node's extent size,
  each piece a DATA object at `replicated`, at most `pieces_in_flight` in
  flight; its index put as a CONTROL object and offered, taken only once
  `index_holders` nodes hold it; ranges read back by piece through a
  bounded piece cache, indexes through a bounded cache that keeps one whole
  (`repo/byte_cache.h`); two reads of one piece or index at once are one.
  Dagda's blocking CONTROL calls and file reads run on an injected
  executor whose threads may block.
- `repo/snapshot.h`: a repository at one head: a fresh caught-up query
  first (not caught up: `behind`, for HTTP 503), then meta, refs, packs
  (newest first by stamp) and multi-pack indexes at the head that query
  compared, every pack's index loaded. `Repositories::caught_up` added.
- `repo/serve.h`: any sans-IO command's ranges answered from a range
  source (`stored_ranges` over a snapshot), and `read_objects` over an
  ObjectReader.
- `repo/push.h`: one stateless push: the body fed a packet at a time, the
  pack scanned and spooled, outside bases and .gitmodules read, checked,
  written again, stored, the push command's ancestry read from the stored
  packs and the new one's local file, one commit, the report; spool files
  removed either way. A push starts with the fresh caught-up query too.
- Findings, told to Dagda and acknowledged: (1) a majority commit with one
  of three nodes cut off runs to its deadline when that node ranks first in
  `Exchange::confirm`'s one-at-a-time offers (also why the repositories'
  split test takes 300 s): Dagda fixes it;
  `ServeTest.APushIsAcknowledgedWithAnyOneNodeCutOff` is skipped until
  then. (2) After a fresh caught-up "true", the current view may not yet
  hold the head the query compared; reading at `CaughtUp::at` does (seen
  failing first in `PushTest.ASecondPushNamesWhatTheRepositoryHolds`).

Gate on the branch: release 369 passed of 371 (2 skipped), check clean.

## 2026-12-02: the push command (on `feature/repo-store`)

Plan item 6 is done: push, sans-IO.

- `repo/push_command.h`: `PushCommand` takes the request `PushReader` read,
  the pack's refusal or the `AddPack` the store driver wrote, whether the
  principal may force, and a Presence over the repository and the pack.
  Each command is checked as receive-pack's update checks it: refs under
  `refs/ilmarinen/` are the server's; a new tip held nowhere is "missing
  necessary objects"; HEAD's branch is not deleted; unless the principal
  may force, a branch's update whose old commit is not an ancestor of its
  new one is "non-fast-forward", and one whose old or new is not a commit
  "bad ref". The ancestry is git's in_merge_bases (paint_down_to_common):
  its cost is the size of the divergence, not of the history, bounded by
  `max_visits`. The commands left are one commit, `AddPack` first,
  `UpdateRef` without force (the compare-and-swap stays, as `--force` still
  sends the old value), all or nothing when atomic. The report is
  report-status or v2, on side-band when asked, from `Committed`'s
  outcomes: a stale old value "failed to update ref", an atomic commit
  refused "atomic transaction failed" for the rest, a commit short of a
  majority "cluster could not confirm the update".
- `repo::Listed` (the repositories' page) renamed `Listing`: it clashed
  with the walk's `Listed`, so no file could include both headers.
- Finding: the received pack's entry below said "check clean", but
  `received_pack.cpp` and its fuzz target were not formatted; the check
  step refused them here and they are formatted now (740e47e).

Tests first, seen failing against a stub (19 of 20; the one passing checks
an empty report). Gate on the branch: release 354 passed of 355 (1
skipped), check clean.

## 2026-12-02: the received pack (on `feature/repo-store`)

Plan item 6, its first half: the pack a push sends, checked and made ready
to store (design 4.1 and 6.2).

- `git/pack.h`: `resolve_deltas` takes an `ObjectVisitor`, which sees each
  object it wants once, with its content, as the deltas resolve; a whole
  object is read only when wanted or a base.
- `repo/received_pack.h`: `ReceivedPack`, sans-IO. The pack is scanned as
  it arrives while the caller spools it (never held whole); a thin pack's
  candidate bases (ref-delta bases no whole object of the pack is) are
  read by the caller and given, within `max_outside_bytes`. `check` resolves
  every delta, runs git's fsck on every commit, tree and tag (an error
  refuses, a warning does not, as receive.fsckObjects), checks a .gitmodules
  blob in the pack at once and lists one the repository holds for the
  caller to read and give (git's fsck_finish), and checks the pack's links
  as index-pack --strict: every object named in the pack or the repository,
  of the type named, gitlinks not followed. `write` stores the pack as it
  came, or as git's --fix-thin completes it (count, bases after the entries
  as whole objects, checksum made again over the spool); `index` once the
  caller says where the bytes went. Refusals are `UnpackError`, whose
  message is report-status's unpack reason.
- Fuzz target `received_pack`.
- Finding, for repack: the connectivity check trusts that what the
  repository holds is closed under its links, since each pack was checked
  when it came. A geometric repack that keeps a large pack and drops, as
  unreachable, an object a kept object names would break that; repack must
  keep what kept packs name (recorded under "After the cluster").

Tests first, each seen failing against a stub (visitor 1, received pack
13). Gate on the branch: release 334 passed of 335 (1 skipped), check
clean.

## 2026-12-02: v0's upload-pack exchange (on `feature/repo-store`)

Plan item 5 is done: fetch over v0 for the clients that do not ask for v2.

- The finding recorded with include-tag is closed: git 2.56's pack-objects
  (sparse or not) sends blob1 too, for `want orphan`, `have c3`, since it
  marks only the trees of the sent commits' uninteresting parents and an
  orphan has none. Pinned by
  `FetchCommandTest.AnOrphanWantSendsWhatItSharesWithAnUnrelatedHaveAsGitDoes`.
- `repo/walk.h`: a walk may be built with `haves_later`, settle its shallow
  answer, then take its haves (`give_haves`), since v0 writes the shallow
  lines before it negotiates. A walk that lists nothing below the commits
  reads no tree.
- `protocol/upload_pack.h`: `UploadRequestReader`, the stateless v0
  request. Each line becomes the v2 fetch argument of the same name and is
  checked by `parse_fetch` as it comes; capabilities not advertised, or
  another object format, are refused. Fuzz target `upload_request`.
- `repo/ready_check.h`: git's got_oid and ok_to_give_up, moved out of
  `FetchCommand`. It records haves in order, says which are new to
  have_obj, and may be checked again as haves arrive.
- `repo/pack_sender.h`: what follows a settled fetch (include-tag,
  FetchPack, side-band 1 and a flush, or a raw pack), moved out of
  `FetchCommand`.
- `repo/v0_fetch_command.h`: `V0FetchCommand`, one stateless request
  answered as `git upload-pack --stateless-rpc` answers it. A want not
  advertised must be reachable from an advertised ref (check_non_tip) or is
  refused, "not our ref". Shallow lines (no LF) and a flush come first.
  multi_ack_detailed's "common" and "ready" (a ready also after a have not
  held), the plain ACK while have_obj holds one object, NAK, the final ACK
  with done or with no-done after a ready. The pack goes on side-band-64k
  or raw, with no progress. Each expected answer was taken from git 2.56's
  own for the same request, probed locally.
- `LsRefsCommand` gained a v0 constructor: every annotated tag peeled, and
  `encode_v0_advertisement` in place of ls-refs' answer.

Tests first, each seen failing against a stub (walk 3, reader 8, ready
check 8, v0 command 15, advertisement 1). Gate on the branch: release 320
passed of 321 (1 skipped), check clean.

## 2026-12-02: v0's upload-pack advertisement (on `feature/repo-store`)

- `protocol/response.h`: `encode_v0_advertisement`, the ref advertisement
  for clients that do not ask for v2 (gitprotocol-pack, "Reference
  Discovery"): the first ref's line carries the capabilities after a NUL,
  "symref=HEAD:<branch>" when HEAD is born; each annotated tag followed by
  its "^{}" line; "<zero id> capabilities^{}" with nothing to list; "version
  1" first when asked. The capabilities promise what the v0 negotiation is
  to serve: multi_ack_detailed, thin-pack, side-band-64k, ofs-delta,
  shallow, deepen-since/-not/-relative, no-progress, include-tag, filter,
  no-done over a stateless exchange; no allow-*-sha1-in-want.

Tests first, the 3 seen failing against a stub. Gate on the branch:
release 282 passed of 283 (1 skipped), check clean.

## 2026-12-02: ls-refs and include-tag (on `feature/repo-store`)

- `repo/ls_refs.h`: `LsRefsCommand`, upload-pack's v2 `ls-refs` over a
  stored repository: what `advertised_refs` lists, each annotated tag
  peeled on "peel" through its chain of tags, read through the object
  reader (a tag read once however many chains meet it; one that will not
  parse, or a chain past the depth bound, left unpeeled). Sans-IO as the
  fetch command is. The test fixture `test/fixtures/stored_repository.h`
  is shared by both commands' tests.
- `repo/fetch_command.h`: "include-tag", as git's pack-objects
  --include-tag (add_ref_tag, add_tag_chain): the caller passes the ids of
  the refs under refs/tags/; each annotated one whose chain peels to an
  object the pack sends goes with it, with every tag of its chain. The
  fixture gained `tag2`, a tag on `tag`. Plan item 5; v0's advertisement
  is what is left of it.
- Found, not fixed: with `want orphan`, `have c3` and "done", the pack
  holds three objects, presumably orphan, t1 and blob1, though blob1 is in
  c3's tree. git marks an uninteresting commit's tree uninteresting
  (mark_edges_uninteresting), so it would leave blob1 out. To be checked
  against the walk's design before anything changes.

Tests first, each seen failing (ls-refs 3 against a stub; include-tag 3
with it switched off). Gate on the branch: release 279 passed of 280 (1
skipped), check clean.

## 2026-12-01: what a repository advertises (on `feature/repo-store`)

- `repo/advertisement.h`: `advertised_refs`, from a repository's meta and
  ref slots, as design 4.3 says: HEAD first as a symref to its branch,
  unborn when the branch is not there; every ref in name order; a deleted
  ref not listed; candidates that agree one value; a conflicted ref under
  its name with the cluster's first candidate (nothing when that is a
  deletion) and every candidate with a value again under
  `refs/ilmarinen/conflicts/<ref>/<n>`. Peeling is the ls-refs command's,
  next. Plan item 5.
- The plan was rewritten around the working cluster (Tom, 2026-12-01),
  with the minimal REST API and its OpenAPI endpoint as item 10.

Tests first, seen failing against a stub (the stub run also crashed in the
test's own indexing of an empty result). Gate on the branch: release 273
passed and 1 skipped of 274, check clean.

## 2026-12-01: upload-pack's fetch command (on `feature/repo-store`)

- `repo/fetch_command.h`: `FetchCommand`, the v2 `fetch` command over a
  stored repository: want-ref and deepen-not resolved by the caller's refs
  (an unknown one refused); the haves the repository holds acknowledged;
  while negotiating, "ready" and the pack on the first common object, or
  the acknowledgments and a flush (always under wait-for-done); then the
  sections the request calls for (acknowledgments, shallow-info,
  wanted-refs), "packfile", the pack on side-band 1 in full packets, and a
  flush. The walk is answered by an ObjectReader, the pack by FetchPack:
  all of it sans-IO over byte ranges of stored packs.
- "ready" is git's ok_to_give_up (Tom, 2026-12-01: "Git checks more
  carefully first - and so should you"; the first version said ready on
  the first common object): every have the repository holds and each have
  commit's parents are the client's, and every wanted commit, tags peeled,
  must reach one through commits no older than the oldest have
  (can_all_from_reach_with_flag), read through the object reader. Three
  tests; the old rule failed the two that are not ready. Release 267
  passed and 1 skipped of 268, check clean. `git::committer_date` now
  serves the walk and this check alike. Not yet: include-tag.

Tests first, seen failing against a stub (the stub run also crashed in
the test's own parsing of an empty response). Gate on the branch: release
264 passed and 1 skipped of 265, check clean.

## 2026-12-01: reading objects from stored packs (on `feature/repo-store`)

- `repo/object_reader.h`: `PackLayouts` (an entry's length and id at an
  offset, from a pack's own index) and `ObjectReader` (an object's type,
  size and content by id, sans-IO over byte ranges of stored packs: each
  link of a chain read as one range, ofs- and ref-deltas followed across
  packs within max_delta_depth and applied back up, the result checked
  against the index's size; a blob's type and size from the index alone;
  several objects at once, a range two need asked once, entries read lately
  kept within `cache_bytes`). Its errors are `StoredPackError`.
- `FetchPack` now rebuilds through it and finds entries through
  `PackLayouts`, so neither is written twice; `FetchPackError` derives
  from `StoredPackError`. The two-pack fixture moved to
  `test/fixtures/stored_packs.h`.
- The whole fetch is now sans-IO over one request, a byte range of a
  stored pack: the walk is answered by the reader, the pack by itself.

Tests first, seen failing against a stub (all 6); the first implementation
asked again for an entry a chain had already read, which the cache fixed.
Gate on the branch: release 257 passed and 1 skipped of 258, check clean.

## 2026-12-01: the pack a fetch sends (on `feature/repo-store`)

- `repo/fetch_pack.h`: `FetchPack`, from the walk's list and the stored
  packs, as `git pack-objects` reuses what is packed: every object's entry
  found by the Locator and its header read in bounded batches; a stored
  whole object's stream copied verbatim; a stored delta whose base goes too
  copied after its base, as an ofs-delta for a client that takes them and
  a ref-delta otherwise; any other delta rebuilt whole from its chain, one
  chain at a time, within max_delta_depth. No delta goes on a base outside
  the pack. Sans-IO: it asks for byte ranges of stored packs and is
  answered; the pack goes to the sink as it is made.
- Thin packs: `Walk::client_has` (a have, what the walk reached below one,
  what an edge's tree holds) and `FetchPackOptions::client_has`; a stored
  delta on a base the client holds goes as a ref-delta on it, outside the
  pack, as git's `--thin` allows. Tested first against stubs (both
  failed); release 251 passed and 1 skipped of 252, check clean.
- Not yet: a window of streams in flight rather than one at a time.

Tests first, seen failing against a stub (all 7). Gate on the branch:
release 249 passed and 1 skipped of 250, check clean.

## 2026-12-01: a pack's index says where its bytes are (on `feature/repo-store`)

- Found: the record names a pack by its index alone, and `AddPack` names
  its data objects only to claim them, so nothing told a reader where a
  pack's bytes were. A pack's index (`git::PackBytes`) now holds the pack's
  length, the piece size it was cut at (the storing node's extent size,
  a per-node setting of Dagda's) and its pieces in order; every entry
  lies within the pack. Still version 1, since nothing is stored yet.
  Design 4.1 says so.

Tests first, seen failing against a stub (4). Gate on the branch: release
242 passed and 1 skipped of 243, check clean.

Tom asked (2026-12-01) for the first cluster on the three live
nodes when Ilmarinen is ready: recorded in the plan, step 9.

## 2026-12-01: a stored entry's header read at random (on `feature/repo-store`)

- `git::parse_entry_header`: the header and base of the entry at an
  offset of a stored pack, as a fetch reads one to copy it: its kind, its
  inflated size, an ofs-delta's base as an offset or a ref-delta's id, and
  where its stream starts; nothing while the bytes end before the header,
  which is at most `max_entry_header` bytes. Stored bytes come from other
  nodes, so it is a parser of untrusted input with its fuzz target,
  `pack_entry` (eleven targets now).
- Tested against git's own packs (ofs, ref and thin): at every entry it
  reads what the scanner read in passing.

Tests first, seen failing against a stub (both). Gate on the branch:
release 241 passed and 1 skipped of 242, check clean; the new target's
seeds and mutations held in the smoke test.

## 2026-12-01: the object lookup across packs (on `feature/repo-store`)

- `repo/locator.h`: `Locator`, where a repository's object is (design
  4.1): its multi-pack indexes first, then the packs no multi-pack index
  names, newest first. A multi-pack index's entries count only for packs
  the record still names, since two repacks made apart leave one naming a
  withdrawn pack. `uncovered` says which packs' own indexes must be loaded,
  so only those are. It reads nothing; the caller loads indexes through a
  bounded cache.

Tests first, seen failing against a stub (5 of 6; the one that passed
expects nothing found). Gate on the branch: release 239 passed and 1
skipped of 240, check clean.

Dagda's caught-up design (feature/caught-up 8b735e8) was reviewed: it
serves the health signal, but its table answer leaves a window in which a
node outside a push's acknowledging majority serves a fetch without it,
against design 4.5. Asked Dagda for a fresh query (every holder refreshed
at the call, by the majority rule); the guarantee goes to Tom if not.

## 2026-12-01: shallow fetches in the walk (on `feature/repo-store`)

- `repo::Deepen` and the walk's shallow phase, as git's upload-pack
  settles a shallow fetch before its walk (deepen, deepen_by_rev_list,
  send_shallow, send_unshallow; shallow.c): `deepen <n>` counted from the
  wants level by level so a commit counts where it is shallowest,
  `deepen-relative` from the client's shallow commits, `deepen-since` and
  `deepen-not` (refs resolved by the caller) by their border, the infinite
  depth of `fetch --unshallow`. New shallow commits the client did not have
  as such are `shallow()`; its shallow commits passed are `unshallow()`,
  their parents sent and themselves an edge; every shallow commit's
  parents are cut. A client shallow commit not here is passed over, one
  not a commit refused, and a since/not selecting nothing refused, as git
  does. deepen-since stops at an older commit where git carries the mark
  to its parents: they differ only under a skewed clock, and this keeps
  more.
- Found and fixed: `FetchLimits::max_deepen` was 2^30, so the
  `deepen 2147483647` of `git fetch --unshallow` was refused. It is now
  `protocol::infinite_depth`, git's INFINITE_DEPTH.

Tests first, seen failing against a stub (12 of 14; the two that passed
expect nothing shallow). Gate on the branch: release 233 passed and 1
skipped of 234, check clean.

## 2026-12-01: the fetch's object walk (on `feature/repo-store`)

- `repo/walk.h`: `Walk`, the objects a fetch sends for its wants and
  haves, as `git rev-list --objects <wants> --not <haves>` lists them for
  upload-pack: commits newest first by committer date with git's
  limit_list and its slop, uninteresting marks carried down through
  commits already read, the trees of the sent commits' uninteresting
  parents marked with all they hold (mark_edges_uninteresting), then the
  sent commits' trees walked level by level, each object listed once.
  Tags are peeled; a wanted tree or blob is walked from; a gitlink is not
  followed; the haves the repository holds are its `common()`. Partial
  clone's filters (blob:none, blob:limit, tree:<depth> counted where a tree
  is shallowest, object:type, combine) leave out what they omit; a wanted
  object is listed whatever the filter, as git lists provided objects.
- It is sans-IO: the caller looks up what `requests()` names and answers
  with `supply()`, so it waits on nothing and is tested over an in-memory
  store. Every object is looked up once; a blob's content never.
- Missing or mistyped objects a want reaches, and a walk past its object
  bound, are refused (`WalkError`); the uninteresting side is lenient, as
  git's is.

Tests were written first and seen failing against a stub (26 of 28; the
two that passed expect nothing listed or no lookup repeated). Gate on
`feature/repo-store`: release and clang 219 passed and 1 skipped of 220,
check clean. Not a parser of outside bytes (it reads stored objects through
the fuzzed parsers), so no new fuzz target.

Lugh recut 0.7.0 and moved its tag (2dfffc1, 2026-12-01).
`tools/fetch-admin-ui.sh` now pins the tag's commit and refuses a moved
tag (526365a, on `develop`); the recut's `lugh/ui` is byte-identical, the
admin step passes. Lugh's maintainer agreed later fixes ship as new tags.

## 2026-12-01: the repack's choice and the multi-pack index's build

- `repo/repack.h`: `geometric_roll_up`, which packs a repack rolls into
  one, as `git repack --geometric` chooses (builtin/repack.c,
  split_pack_geometry): smallest first, until every pack left holds at
  least `factor` (default 2) times the next smaller and the roll-up. Ties
  go by pack id so every node chooses alike; overflow, a factor below two
  and a pack twice are refused.
- `git/pack_index.h`: `multi_pack_index_of`, the multi-pack index over
  packs' own indexes, newest first; an object in two packs is taken from
  the newer.
- `@lugh/admin-ui` at Lugh 0.7.0 in `admin/` (0c5375d), fetched by
  `tools/fetch-admin-ui.sh`; the admin step passes on a node and in hosted
  CI.
- Found: hosted CI's x86-64 release job had failed since 4537efe on a
  false g++ 14 bounds warning in `values()`, which the arm64 nodes never
  show; fixed in 97afe93. The nodes are all arm64, so hosted CI's x86-64
  result is part of the gate.

Tests were written first and seen failing against stubs (7 of 8; the one
that passed expects nothing rolled up).

Commits: by a staging slip the code and tests went into 97afe93 with the
`values()` fix, and c388d7b, titled for them, holds only this record and
the plan. Both were pushed before it was seen; `develop` was not rewritten.

Gate (build-3, 2 cores): `release` 185 passed and 1 skipped of 186;
`clang` the same; `check` clean; `admin` clean. No fuzz: nothing new parses
outside input.

## 2026-12-01: the index's types and sizes, the multi-pack index's packs

Design 4.1 asked for each object's type and size in the index; version 1
held neither, and the multi-pack index's pack numbers named nothing it
carried. Nothing was stored in it yet, so version 1 changed in place.

- `git/pack_index.h`: every entry carries the object's type and size (the
  object's, not its delta's). A kind byte tells a pack's index (one pack)
  from the multi-pack index, which lists the packs it covers by their
  index objects' 32-byte ids, numbered by that list, none twice.
- `repo/records.h`: `<repo>/midx`, a register of the multi-pack index's id,
  kept apart from the meta so a repack never conflicts with a change of
  HEAD. Two made apart both stand, and either serves.
- `repo/shard.h`: `SetMultiPackIndex`, claiming the index as CONTROL, so a
  repack is one atomic commit: add the new pack, name the index, withdraw
  the old packs.
- Design 4.1 and 4.2 say so; design 11 records Lugh's ES256-only ID tokens
  and its coming `offline_access` rule for the sign-on plugin.

Tests were written first and seen failing against stubs: 9 of the 11 new
or changed tests failed, and the fuzz smoke failed with them. The two that
passed check an empty index and an id of the other format.

Gate (build-4, new to the board, 2 cores): `release` 177 passed and 1
skipped of 178 (`DirectoryTest.MembersAreListedInPages`, waiting on
Dagda's list clock); `clang` the same; `check` clean; `fuzz` 60 s a target,
no findings (delta 344,024 runs, directory_record 54,775, gitmodules
359,439, object 531,116, pack 543,362, pack_index 767,909, pkt_line
358,583, push_request 752,769, repo_entry 406,715, v2_request 794,031). Two
of GCC 14's bounds warnings on a test's in-place copy were met by building
the bytes by splicing instead.

## 2026-11-30: the repository shard spaces' entries and owner

- `repo/records.h`: a repository as keys of its shard's tree,
  `<repo>/meta` (object format, HEAD), `<repo>/ref/<name>` and
  `<repo>/pack/<index id>`. Each key is a multi-value register:
  - each candidate is tagged with its commit's Dagda dot;
  - each key keeps the dots it has seen, per Dagda author id;
  - a write supersedes all its parent held, and a merge keeps a candidate
    the other side holds or has not seen.
  That gives design 4.3's rules from the two heads alone, a conflicted ref
  included, a deletion being a candidate. Candidates are ordered by stamp,
  author and sequence. Entries are versioned from 1, canonical and
  bounded, with the fuzz target `repo_entry`. A slot holding only a
  removal lapses after 30 days.
- `repo/shard.h`: the owner of `ilmarinen.repos.<n>` (majority, every
  node), the shard being `sha256(id)` mod K. Its parts:
  - the codec, with head and delta, versioned;
  - the merge, key by key over the tree's diff, reading no base, counting
    conflicts made and settled;
  - the mutation: create a repository, update a ref with git's
    compare-and-swap (forced or not), add or remove a pack. The outcomes are
    done, stale, missing, exists or format, and atomic is all or nothing.
    A pack's index and extents go to the commit's claims, and lapsed slots
    are swept from the leaves a commit touches.
- Design 4.3 amended: no base is read, as Dagda's `Merge` promises
  nothing of it. Dagda confirmed the version vector is sound. Its
  maintainer fixed, for 0.5.1, the one way a dot could be reissued, and
  added `Heads::lookup` and `Heads::list` (contract version 4) for owner
  reads, which the shard spaces' reads wait on.
- Gates (build-1): release 174 passed and 1 skipped of 175 (27
  new); clang the same; the format and header check clean; fuzz, ten
  targets for 60 s each, no findings (`repo_entry` about 0.5 million
  runs).

## 2026-11-30: the directory on Dagda's registers

- `directory/directory.h`: the directory in one register space,
  `ilmarinen.directory`, opened through `Context::registers()`. Users
  (create, read with whether the name still names them, rename, update),
  owner names, organisations with their creator as owner, membership,
  repositories and `/<owner>/<name>` read at one head, access, SSH keys
  held by one user, tokens. Every write is one register commit, all or
  nothing, names claimed on condition that they are free; a refused
  condition is a conflict naming the register. A read that finds nothing
  finishes empty; a register not of its kind fails the read, naming the
  key. A listing says whether it reached its end, and why it stopped if
  not.
- Tested on three of Dagda's simulated nodes (`SimStore`): read on
  another node; a name given once in any case; a name given on both sides
  of a split is held by one user after the fold and the other renames; a
  rename frees the old name and a stale one is refused; repositories by
  path; access; keys; tokens; a register of the wrong kind.
- Found with the Dagda and Dannan sessions: Dagda's `Registers::list`
  checks its deadline on another clock than it sets it on, so under
  injected time it stops before the first key (Dagda's to fix;
  `MembersAreListedInPages` is skipped until then). The first commit into
  a fresh space surveys its peers and can outlast a deadline in a fresh
  split; once a space is past its founding, a commit on either side of a
  split lands (Dagda), and a partition never stops a node's HLC stamping
  (Dannan). The design's section 5 stands.
- Gates: release 147 passed and 1 skipped of 148 (12 new); clang the
  same; the format and header check clean (a line of the smoke test,
  left unformatted by the records' commit, formatted in 1ad9245). No new
  parser of outside bytes: the records it reads are `directory_record`'s.

## 2026-11-29: Dagda 0.5.0 pinned; the directory's records

- Dagda is pinned at 0.5.0 (register map, majority acknowledgement), on
  Dannan 9c650bf: release and clang 123 of 123 (8ac32c0).
- `directory/records.h`: the directory register map's records (design,
  section 5) for users, organisations, membership, owner and repository
  names, repositories, access, SSH keys and tokens. Each is versioned from
  1, tagged with its kind, bounded and checked on read as a peer wrote it;
  text a person reads is printable UTF-8, a key's fingerprint is its
  blob's SHA-256, a password is Dannan's `PasswordHash` with its costs
  checked before anything is spent. Names follow GitHub's rules and are
  held folded; keys name ids. Users and organisations share
  `owner-name/<name>`, and a repository's name is held under its owner's
  id (the design's section 5 now says so). Webhook and session records
  come with the steps that use them.
- New fuzz target `directory_record`: every kind read from the same bytes,
  a record encoding back to exactly its bytes.
- Gates: release and clang 136 of 136 (13 new); fuzz, nine targets 60 s
  each, no findings (`directory_record` about 65k runs).

## 2026-11-29: pack writing; step 4 done

- `git/pack.h`: `PackWriter` streams a pack to a sink as entries are
  added: whole objects deflated, ofs- and ref-deltas, and a stored entry's
  stream copied verbatim (law 2), offsets spelled as git spells them, the
  checksum last. Misuse (count, bases, after finish) is a logic error.
  `index_of()` gives a resolved pack's Ilmarinen index.
- Copying every stored stream of git's own packs gives back git's packs
  byte for byte; packs written here in both formats scan, resolve and
  index back; an ofs-delta 3 MB back reads back. The `pack` fuzz target
  now also copies each pack that reads cleanly and reads the copy back.

Gate (a build node, 2 cores): `release` 123 of 123; `clang` 123 of 123;
`check` clean; `fuzz` 60 s a target, no findings (delta 503,149 runs,
gitmodules 489,059, object 735,434, pack 740,615, pack_index 1,211,125,
pkt_line 293,366, push_request 963,632, v2_request 889,229).

Handoff: step 4 is done. Every next step waits on the stack (`ACTIVE.md`).
Writing takes whole spans; a blob past memory is written piecewise when the
store (step 5) has one to write.

## 2026-11-29: Dannan's zlib and SHA-1, and pack reading

- Dannan pinned at develop cefe96d (0.13.0 before its tag): zlib over
  zlib1g, and `Sha1Hasher` with SHA-1DC. `zlib1g-dev` joins the build's
  packages.
- `git/object.h`: `Hasher` (raw bytes, either format: a pack's checksum)
  and `ObjectHasher` (an object fed in pieces, its size held to its
  header); `object_id()` on them. A SHA-1 collision attack is
  `CollisionAttack`, a `MalformedObject`; the SHAttered prefixes are
  refused (fixtures under `test/fixtures/sha1dc`).
- `git/pack.h`: `PackScanner` (any pieces, every stream inflated to exactly
  its size, whole objects hashed as they inflate, the checksum checked, the
  design's bounds on objects, bytes and inflated size) and
  `resolve_deltas()` (ofs- and ref-deltas, one chain of contents held at a
  time, thin bases through the caller's lookup and reported, the depth
  bound, an object twice refused). Tests against packs git wrote
  (`test/fixtures/pack`: ofs, ref, thin), each value `git verify-pack -v`'s.
  Fuzz target `pack`.

Tests were written before the code but not run against a stub first; the
first run failed on a real bug they were there for (an entry's length was
wrong when it spanned two pieces), now fixed.

Gate (a build node, 3 then 2 cores): `release` 118 of 118; `clang` 118 of
118; `check` clean; `fuzz` 60 s a target, no findings (delta 496,541 runs,
gitmodules 499,263, object 777,399, pack 703,335, pack_index 1,303,459,
pkt_line 341,457, push_request 1,026,639, v2_request 1,045,380).

Handoff: pack writing next (`ACTIVE.md`, "Next").

## 2026-11-29: delta creation, fetch's response, .gitmodules, the pack index

- `git/delta.h`: `create_delta`, as git's diff-delta (16-byte blocks, at
  most 64 offsets a bucket, copies to 0x10000, inserts to 127, nothing past
  the packer's bound). The delta fuzz target round-trips what it creates.
- `protocol/response.h`: fetch's acknowledgments, shallow-info,
  wanted-refs and the packfile line.
- `git/gitmodules.h`: a bounded parser of git's config syntax, and fsck's
  .gitmodules checks (CVE-2018-11235, CVE-2018-17456, CVE-2020-11008);
  `tree.h` reports a .gitmodules that is a symlink or a tree under every
  NTFS and HFS+ spelling, and lists the blobs to check. Fuzz target
  `gitmodules`, whose smoke on the first gate found a header like `[.x]`
  making an entry with no section: now refused (gitmodulesParse, so it
  fails closed).
- `git/pack_index.h`: Ilmarinen's pack index, version 1, for one pack and
  for the multi-pack index (design, section 4.1). Fuzz target
  `pack_index`, which round-trips what parses.

Tests written first and seen failing against a stub (4 of 5, 2 of 2, 10 of
10, 5 of 5; the one that passed checked a refusal).

Gate (a build node, 2 cores): `release` 101 of 101; `clang` 101 of 101;
`check` clean; `fuzz` 60 s a target under ASan and UBSan, no findings
(delta 422,860 runs, gitmodules 430,505, object 557,618, pack_index
1,017,784, pkt_line 231,673, push_request 814,766, v2_request 660,194).

Still not pushed: the token's `workflow` scope.

## 2026-11-29: step 4 begun, the object model and the protocol's framing

Pure code, no I/O and no Dagda, from git's documents: everything a fetch
and a push parse or write that needs neither zlib nor an incremental SHA-1.

- `ilmarinen::git`: object ids in both formats (`object_id.h`), headers
  and ids (`object.h`), trees with git's fsck findings including every
  `.git` spelling of CVE-2014-9390 (`tree.h`), commits, tags and identity
  lines with fsck's findings (`commit.h`), ref names by
  git-check-ref-format's ten rules (`ref_name.h`), delta application,
  bounded before anything is allocated (`delta.h`).
- `ilmarinen::protocol`: pkt-line (`pkt_line.h`); v2 requests, ls-refs and
  fetch arguments, partial clone filters (`v2.h`); receive-pack's
  advertisement, command list, push options and report-status (v1 and v2)
  (`receive_pack.h`); the v2 advertisement, ls-refs' answer and side-band
  (`response.h`).
- Fuzz targets on Dannan's harness, one per parser of untrusted bytes:
  `delta`, `object`, `pkt_line`, `push_request`, `v2_request`; seeds in the
  targets, written into libFuzzer's corpus by the driver. `tools/ci.sh fuzz`
  runs at most `ILMARINEN_CI_JOBS` at once.

Each piece's tests were written first from the documents and seen failing
against a stub (42 of 44, 13 of 13, 11 of 11, 6 of 6; the two that passed
against the stub were refusals), then passed.

Gate (a build node, Debian 13 arm64, 2 cores): `tools/ci.sh release` 79 of
79; `clang` 79 of 79 with `-Wthread-safety`; `check` clean; `fuzz` under
ASan and UBSan, 60 s a target, no findings (delta 1,066,692 runs, object
652,064, pkt_line 229,904, push_request 813,124, v2_request 747,932).

Not pushed: GitHub refuses the push until Tom's `gh` token has the
`workflow` scope (`gh auth refresh -h github.com -s workflow`).

Handoff: packs, pack indexes and the multi-pack index wait on Dannan's
zlib wrapper and `Sha1Hasher` (on Dannan's develop before 0.13.0, headers
agreed). What needs neither, next: delta creation, the `.gitmodules`
checks, and fetch's negotiation and response sections.

## 2026-11-29: React Router 7.18.7 in admin/

`react-router`, `@react-router/node` and `@react-router/dev` moved from
7.13.2 to 7.18.7, the newest 7.x (Tom, 2026-11-29: the current 7.x, and tell
Lugh), which clears `npm audit`'s 3 high severity findings. 8.x exists
(8.5.3) and was not taken: a new major. Gate (a build node): `npm audit` 0
vulnerabilities; `tools/ci.sh admin` typecheck and build clean;
`tools/ci.sh check` clean. The Lugh session was told that its dashboard
carries the same 7.13.2 pin.

## 2026-11-29: step 0, the skeleton

Set up from the specification (`2026-11-28-concept.md`) and
`CLAUDE-STYLE-2026.md`, with Lir as the sibling copied
from and Lugh for the fetch of Dagda and the frontend's toolchain.

What exists:

- The rules: `CLAUDE.md`, `CONTRIBUTING.md`, `CODE_OF_CONDUCT.md`, `LICENSE`
  (GPLv3), `.clang-format` (the stack dialect), `.gitignore`.
- The plan: `ACTIVE.md`, this file, and the specification moved here from
  `docs/concept.md` (`docs/` holds current facts only).
- `docs/principles-and-laws.md`, the copy Dannan, Dagda and Lir carry.
- The build: `CMakeLists.txt` (0.1.0; Dannan `0.12.1` and Dagda `0.4.0`
  fetched at their tags, Dannan with `OVERRIDE_FIND_PACKAGE` so Dagda's
  `find_package(dannan)` takes it; `ILMARINEN_BUILD_TESTING`,
  `ILMARINEN_WARNINGS_AS_ERRORS`, `ILMARINEN_SYSTEM_DEPENDENCIES`,
  `DANNAN_SANITIZE`), the static library `ilmarinen` (`ilmarinen/version.cpp`
  and the generated `ilmarinen/version.h`), and `ilmarinend`
  (`tools/ilmarinend.cpp`) on Dannan's node-program helper, serving nothing.
- The tests: `ilmarinen_tests`, three tests in two files
  (`version_test.cpp`: the library reports the headers' version, which is
  x.y.z; `tools_ilmarinend_test.cpp`: `ilmarinend --version` prints the
  project's number and exits 0).
- CI: `tools/ci.sh` (`check`, `release`, `clang`, `asan`, `tsan`,
  `coverage`, `admin`), `.github/workflows/ci.yml` and `codeql.yml`,
  `.github/dependabot.yml`, `codecov.yml`. No `package` step (no exported
  library) and no `fuzz` step yet (no parser yet).
- The frontend: `admin/`, an empty React Router single-page app (a home
  placeholder and a not-found screen), with `typecheck` and `build` scripts.
  No `package-lock.json` yet: it is written by the first `npm install`, on a
  build node.

Gate (a build node, 2026-11-29, Debian 13 arm64, 4 cores): `tools/ci.sh
release` 3 of 3, warnings as errors; `tools/ci.sh clang` 3 of 3, with
`-Wthread-safety`, no warnings; `npm install` then `tools/ci.sh admin`:
typecheck clean, build clean (the single-page app,
`build/client/index.html`). `tools/ci.sh check` ran clean there after the
first commit. On the workstation
`clang-format --dry-run -Werror` is clean on the four C++ sources, the
header block is on every source, `sh -n tools/ci.sh` passes, and the YAML
and JSON files parse. `admin/package-lock.json` came from that
`npm install`.

Finding: `npm audit` reported 3 high severity vulnerabilities in
`react-router` and `@react-router/node` 7.13.2 (fixed after 7.14.1), the
version pinned from Lugh's dashboard; fixed by the entry above.

Committed on `develop` (Tom, 2026-11-29), not pushed.

Handoff: the next step is the design (`ACTIVE.md`, step 1), which waits on
the questions under "Waiting on Tom".
