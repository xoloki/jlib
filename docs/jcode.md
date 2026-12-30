# jcode

A map. Every type named here is documented at its declaration, and where the two disagree the header is right.

- `jlib/apps/harness/jcode.hh`, `jcode.cc`, and `jlib/apps/jcode_main.cc`
- `docs/jicuna.md` — the server it talks to

A coding harness over jicuna: read the files, lay out a request that fits, send it down a connection that stays open, stream the reply, read the edits out of it, and put them on disk after saying what will happen.

**It asks before it writes**, unless `--yes`, and before a few things even then: reading what may hold a secret, and editing `AGENTS.md` or `CLAUDE.md`. Nothing in `.git` is read or written at all. The rules are in `harness/rules.hh` and are described in [juanaco.md](juanaco.md#what-a-model-may-do) (#519). A harness that writes without asking is fine when version control is watching and reckless when it is not, and jcode cannot tell which it is in. `--dry-run` decides everything and writes nothing.

## Two edit formats, because they fail differently

This is the part worth understanding, and the reason both exist (#348):

| | `whole` | `hunks` |
|---|---|---|
| shape | filename, fence, the entire file, fence | filename, then search/replace blocks |
| needs tool calling | no | no |
| how it goes wrong | **by omission, into the file** | **by not matching, into a refusal** |

**`hunks` is the default, measured** (#480). With the build loop on, against Qwen2.5-Coder-7B through jicuna, `tools/edit-formats` found hunks 9 of 10 correct in under two minutes a case, at about 150 tokens a reply. A whole-file attempt took six to ten minutes and 1,500 to 2,300 tokens, and a build loop multiplies that by its retries, so whole format is not usable in one. `--format whole` is a flag away, and it is still the one aider was verified against. The library's own defaults, `system_prompt()` and `lay_out()`, stay `whole`: they are API, and every caller in the tree says which it wants.

A whole-file reply that quietly drops a function writes a file missing a function, and nothing notices until something fails to build. A hunk whose `search` text is not in the file cannot be applied, so it is refused and said out loud. A block with nothing in SEARCH makes a file that is not there (#565). What was refused goes back to the model with the reason, as one of the `--attempts` (#572). `search` is the text **as it is now, exactly** — not a pattern and not a paraphrase — and `apply()` refuses a hunk it cannot find *and one it finds twice*, rather than guessing which was meant.

**Measured, the omission is not a quietly dropped function — it can be the whole file** (#464). Asked for whole files, Qwen2.5-Coder-7B sometimes returned only the part it changed, often in a fence with no filename; given the only name there was, jcode wrote it over the file and said `written`. Ten edits in `tools/edit-formats`: `sampler.cc` went from 203 lines to 8, `openai.cc` from 1074 to 22, and `listener.cc` lost its licence and `#include`s, two of the three around a change that was itself correct. So a whole-file block **replaces the part of the file it accounts for**, which for a well-formed whole file is all of it, exactly as before, and for one function is that function. It is placed by the lines that occur once in the file and once in the block — patience diff's idea, because a unique line says where it is and `}` says nothing — and its other lines are lined up between and beyond those. Replayed through it, the recorded replies become a correct edit at lines 964–989 of `openai.cc`, another at lines 37–297 of `listener.cc`, and a refusal for `sampler.cc`, whose first line the model had rewritten; the six correct whole-file edits are unchanged.

A block that cannot be placed with certainty is refused, with the reason: its first or last line is not in the file, so where it begins or ends is not known; it leaves out a run of the file between two parts it shows, which is two snippets pasted together; or it is shorter than the file and has no line in common with it that occurs once in each. **What that costs, said out loud**: a fragment that deletes lines inside the code it shows has the seam's shape and is refused — a whole file or a hunk can delete, and a fragment cannot — and a whole file that changes one of a run of identical lines at its very end, such as one of three closing braces, keeps the file's own last one as well. The comment at `place()` in `jcode.cc` has the rules and the cases that taught each. Every write question says what it touches — `write jlib/ai/openai.cc? lines 964-989 of 1074` for a placed block, `203 to 154 lines` for a whole file — and so does every line saying a write landed, which matters most under `--yes`, where nobody was asked. Hunks are untouched by any of it: their deletions are explicit.

**And every file jcode wrote whole lost its empty lines**, from #365 until #464 found it. The search/replace parser holds each line back in case it names the file the next block is for, knew whether it held one by whether the line was empty, and so never let an empty line go; a blank line holding spaces survived. The measurement judged edits by their non-blank lines and could not see it: every whole-file edit it called correct had also stripped the file — `sampler.cc` of all 51 of its blank lines. Hunk edits kept every line.

The two are alternatives rather than layers: a reply is in one form or the other, and an edit carries whichever arrived.

## Lenient about the envelope, with every guess on the record

Models get the wrapper wrong constantly — they bold the filename, end it with a colon, make it a heading, wrap it in backticks, or paste the `path/to` prefix out of the prompt's own example. A harness that refuses a reply over any of that is useless, so each is absorbed.

**They also copy the prompt's example, whole** (#465). Shown `path/to/filename.cc`, Qwen2.5-Coder-7B wrote it verbatim in nine hunk replies of ten — for a header too — and `path/to/quant.hh` for `jlib/ai/quant.hh` in the tenth, and every one was refused for its name, five of them correct edits. So the example shows the file itself when exactly one is sent. With several it keeps `path/to/filename.cc`, deliberately: a model copying the first file's name onto the second file's edit would put a whole file over the wrong one, where a name no file has costs only a refusal. Behind that, `clean()` maps the example's name to the file sent when only one was, drops the example's directory from in front of a real name, and takes a name that is the end of exactly one path sent — `quant.hh` or `ai/quant.hh` for `jlib/ai/quant.hh`, never `i/quant.hh`. Any other directory is left alone: `src/quant.hh` may be the file the model means to create, and taking its basename, which jcode used to do, would have written to the one that exists.

**And a code fence inside a search block** (#478). A model that writes code in fences everywhere else sometimes fences the text inside a hunk too, and measured, that refused a correct edit whose search matched the file exactly once inside the fence. When the search text as written matches nothing and its first and last lines are a fence, `apply()` tries what is inside — and the replacement's inside, if it is fenced too — under the rule every search follows, so twice is still refused. Only then: a fence can be real text, in a Markdown file or a doc comment, and the text as written always wins.

**Each absorption is a guess, and each is recorded against the edit it produced.** `edit::guesses` carries them and a caller is expected to print them, because a guess nobody can see is how the wrong file gets written and nobody learns why. Anything not on the list is refused rather than guessed at.

## A fence that contradicts its file is an illustration

Found the hard way (#364): forty-one lines of C became one line of `make`, because the last fenced block in a reply was an illustration and the harness took it for the edit.

So a fence whose own language contradicts the file it would be written to —
```` ```sh ```` against a `.c` file — is not an edit (#366). The model said
both things and one of them is wrong; it is not jcode's job to decide which,
and it *is* jcode's job not to write a shell snippet over a source file.

**Narrow on purpose**: only a recognised language against a recognised
extension can disagree. An unknown info string, or none, says nothing and
stays lenient, because models fence source with no info string all the time.

## Tool calling, and the two loops around it

`toolbox()` registers four, all bounded by `--root`, which no path may
escape:

| tool | does |
|---|---|
| `read_file` | a file the model asked to see, or only lines `first` to `last` of it; one too long for an answer says which lines it showed and how to go on (#510) |
| `search` | finds a string in the tree: in a git project what git does not ignore, and elsewhere everything but `.git` (#510) |
| `list_files` | the project's files, or a directory's, or those that match a pattern. A big tree is an outline: directories with how many files are in each, the small ones opened (#544) |
| `build` | runs the project's build in its root and answers with its output, in a sandbox where there is one (#520); see [juanaco.md](juanaco.md#where-a-build-runs) |

juanaco has two more: `run`, for [commands](juanaco.md#running-commands) (#543), and `fetch`, for [pages from the web](juanaco.md#reading-pages) (#518). jcode offers neither: it is run where nobody may be watching.

**`build` is not registered at all without `--build`.** A default jcode can
run nothing, which is the #242 constraint made concrete rather than promised.

**Two loops, bounding different runaways.** `--rounds` (default 8) bounds tool
calls *within* one exchange; `--attempts` (default 3) bounds write-build-retry
cycles. A model calling `read_file` forever and a model rewriting the same
file forever are different failures and one number cannot bound both. At `--rounds`, or when a model has asked for the same thing three times and been told the same, or when the conversation has come to `--context`, it is told that there are no more tools and answers with what it has (#552); see [juanaco.md](juanaco.md#how-far-a-prompt-may-go).

**An edit can arrive in any reply of the inner loop, not only the last** (#469). A reply that asks for a tool is not the last one, and its text used to be kept in the conversation and never read for edits. Measured: asked for hunks, the model sent a correct one for `openai.cc` together with a `search` call, its next and final reply was the line "No matches found for the search query", and the edit was dropped. `gather()` parses every reply now, under the rule `parse()` already keeps inside one: one block per file wins, and it is the last, with the earlier one reported as superseded. Prose revokes nothing, so a final reply saying no change is needed leaves an earlier block standing; the person deciding is told instead, on the question and on the line saying it was written: `write jlib/ai/openai.cc? lines 964-989 of 1074, from reply 1 of 2, which also asked for a tool`. One exception leans toward writing less: in a reply that went on to ask for a tool, a block with no filename of its own is refused, because a model about to look something up quotes the code it is asking about, and with one file sent that quote would be given the file's name.

The outer loop is what makes this a harness rather than a patch generator:
write the edits, run the named build, feed its failure back, try again
(#341).

## The write is not a tool, deliberately

The single most important decision in jcode. A `write_file` the model could
call would make the loop considerably simpler, and it is exactly what #242
forbids: it moves the decision inside the loop where nobody sees it.

So the write stays outside — announced and confirmed — and only its *result*
goes back to the model. Every edit is still subject to `--yes` and
`--dry-run`.

## Why the markup is named here

`system_prompt()` takes the tool list, and the prompt states the markup
explicitly rather than trusting the model's own:

    <tool_call>
    {"name": "the tool", "arguments": {"...": "..."}}
    </tool_call>

Measured against Qwen2.5-Coder-7B at Q4_K_M: with no system turn it answers
`<function_call>` inside a fenced xml block; with one it answers bare JSON and
no markers at all. **Its own template asked for `<tool_call>` in both cases.**

Bare JSON is the one thing this reader cannot accept, and the reason is
jcode-specific: it sends whole files, so a reply containing a `.json` file
would be read as a call and swallowed out of the content. Naming the markup
is the half of the contract this end controls — the same arrangement as the
filename-and-fence rules, for the same reason.

## What it is not

jcode does not choose its own files: the layout decides what fits in the
request, and a file nobody named is a file the model never sees.

It does not link `ai::engine`. It speaks the OpenAI wire format to jicuna,
which is what lets it point at a hosted model instead without knowing the
difference — and is why `--url` is a flag rather than a default that could
reach past the machine.
