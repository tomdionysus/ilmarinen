# ilm, the command line

`ilm` works with a forge from a terminal, as `gh` does with GitHub: the same
grammar, flags, output and exit codes wherever the forge has what the command
is for. `ilm help reference` prints every command with its flags, and
`ilm <command> --help` one of them; this page is what they do not say.

## Installing

`ilm` is its own Debian package, and needs no node and no store:

```sh
sudo apt install ilm
```

It brings a manual page for each command (`man ilm`) and a Claude skill for
using `ilm`, in `/usr/share/ilm/skills/ilm`; link that directory into
`~/.claude/skills` to use it.

## Signing in

```sh
ilm auth login --with-token --hostname forge.example.com < token.txt
ilm auth setup-git --hostname forge.example.com
```

The token is one an administrator or `ilm token create` has made. It is read
from standard input, checked with the forge, and stored for that host. The
second command makes `ilm` git's credential helper for that host. A token is
sent only to the host it is for, over HTTPS; plain HTTP is accepted only for a
full URL on this machine.

`ILM_TOKEN` takes the place of the stored token for the default host alone.
`ilm help environment` lists every variable, and `ilm help exit-codes` what a
script may tell from the exit code.

## Commands

| Group | What it works on |
|---|---|
| `auth` | Accounts on each forge, and git's credentials |
| `repo` | Repositories |
| `token` | Access tokens |
| `user` | Users, for an administrator |
| `node` | The cluster's nodes, for an administrator |
| `api` | Any call of the [REST API](api.md) |
| `config` | Settings |

## Settings

`config.yml` holds the settings and `hosts.yml` the accounts and their tokens.
Both are in `ILM_CONFIG_DIR`, else `$XDG_CONFIG_HOME/ilm`, else
`~/.config/ilm`, readable by their owner alone; the tokens are plain text in
`hosts.yml`. What `ilm` does not know in either file it keeps, though not
comments; a file it could not write again without loss it leaves as it was, and
says so. `ilm config list` prints each setting, and
`ilm config set <key> <value>` changes one.

| Setting | Default | What it is |
|---|---|---|
| `git_protocol` | `https` | The protocol for git: `https` or `ssh` |
| `editor` | none | Kept, as `gh` keeps it; no command uses it yet |
| `prompt` | `enabled` | Whether a command may ask questions on a terminal |
| `pager` | none | The program that shows long output; see below |
| `api.max_body` | 67108864 | The longest answer taken from a forge, in bytes |
| `jq.max_bytes` | 16777216 | The longest filter, and the longest string one makes by repeating another, in bytes |
| `jq.max_depth` | 10000 | Levels of nesting in a filter |
| `jq.max_calls` | 10000 | Definitions called one inside another |
| `jq.max_value_depth` | 100000 | Levels of nesting in a value a filter makes |

## Long output

On a terminal, `api`, `repo list`, `repo view`, `token list`, `user list` and
the `node` checks print through a pager when one is named: by `ILM_PAGER`,
else the `pager` setting, else `PAGER`. An empty `ILM_PAGER`, or `cat`, turns
it off, and so does `ilm api --silent`. The name may carry arguments, quoted as
in a shell, though no shell runs it. `LESS` is set to `FRX` and `LV` to `-c`
where they are not set.

Leaving the pager early is no failure: the exit code is 0, except that a `node`
check that did not pass is still 1. A pager that cannot start is told of on
standard error, and the output is printed without it.

## JSON, filters and templates

`--json` prints chosen fields, `--jq` runs a jq filter over them and
`--template` a Go template. `ilm help formatting` lists what each may use.

Filters behave as `gh`'s do, whose jq is gojq. The differences:

- An integer past 64 bits loses its last digits.
- A date whose seconds do not fit 64 bits is refused (`number is out of
  range`). `gh` wraps round and prints a wrong one.
- The `i` flag of a regular expression is refused where the pattern would
  need case folded.
- `jq.max_bytes`, `jq.max_depth` and `jq.max_calls` stop a filter that would
  otherwise use memory without end. Together they may still ask for more stack
  than there is, and the filter is refused then too.
- `jq.max_value_depth` is there because the JSON library underneath
  (Boost.JSON, by way of Dannan) uses stack for each level of a value it
  copies, compares or frees. Raising it raises the stack asked for by 2 KiB a
  level.

Each refusal names its setting.
