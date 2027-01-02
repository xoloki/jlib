# juanaco

jcode with a transcript that stays put: a single pane, the task summarised at the top, a prompt pinned below, and the reply — with its tool calls, its build output and its edits — arriving into the transcript between them.

It was built in six phases under #444 (#445–#450). This document was written first, as the design the arc was filed from, and revised once the program existed; the places where the two disagreed are recorded below rather than smoothed over, because they are the useful part. Every type named here is documented at its declaration, and where this and a header disagree, the header is right.

- `jlib/apps/juanaco.cc` — the program: its arguments and its loop
- `jlib/apps/harness/` — what it is made of (#513), listed at the top of that file. `screen.cc` is the only one that includes curses
- `jlib/apps/harness/jcode.hh` — the library underneath, and the write policy both front ends share
- `docs/jcode.md` — the same loop, written to a stream
- `docs/jalpaca.md` — the same relationship, one layer down
- `docs/jicuna.md` — what it talks to

## Why it is a second program and not a flag on jcode

Because jcode is the tested one. `app_jcode_test` covers the pieces and `app_jcode_run_test` drives the whole program against a scripted endpoint and asserts what lands on disk — both down a pipe, and **a curses program cannot be driven down a pipe** usefully: measured for #445, down a pipe `initscr()` succeeds, reports terminfo's default 24 by 80 rather than a real size, and `getch()` returns ERR, so it starts and cannot be typed at.

So #445 built a pty harness before any of this existed, and juanaco has been driven by `make check` from its first phase. This is jalpaca's argument, unchanged: the loop is deliberately the same loop over the same pieces, and what differs is where the characters go.

## What it reuses, which is almost everything

`jcode.hh` is a library rather than a monolith, and its injection points are exactly what a terminal interface needs. They exist so the loop can be tested with no model, no server and no disk; that is what makes them reusable for presentation.

| seam | juanaco supplies |
| --- | --- |
| `exchange` | SSE against jicuna, each delta pushed to the transcript as it arrives |
| `builder` | the build's output, first twelve lines, into the transcript |
| `writer` | `jcode::deliver`, with a dialog for its voice |

`converse()`, `until_built()`, `lay_out()`, `parse()` and `apply()` are untouched and stay covered by jcode's tests.

### The writer is shared, not copied — and this is where the design moved

The design said juanaco would *reproduce jcode_main's control flow exactly and change only the presentation*, on the grounds that **the interface is a skin, not a second policy**: if it decided for itself which edits were worth asking about, the two could drift in what they write to a disk, and only one of them is covered by `app_jcode_run_test`.

That reason argues for sharing rather than copying, and the build proved it. #447 took a copy of jcode_main's writer, and **by #449 the copy had already drifted** — it named an unnamed refusal differently and had no dry-run branch. Nobody chose either difference. So the policy is one function now, `jcode::deliver()`, and both programs call it; they inject only a `teller` (one line of what is happening) and an `asker` (one edit known to apply).

## Streaming without changing a tested typedef

`exchange` returns a *complete* `ai::openai::answer`, which reads like a prohibition on token-by-token rendering. It is not one. juanaco's implementation reads the SSE chunks as they arrive, parses each with `ai::openai::delta::parse()`, pushes every fragment to the transcript as a side effect, and returns the assembled answer. The signature never changes, so nothing jcode's tests cover moves.

A reply accumulates into **one** transcript entry rather than one per fragment, because the transcript is re-wrapped from text on every draw — sixty entries of four characters wrap to sixty rows.

Lines break between words (#502), and the spaces at a break are dropped. A word longer than a row is cut where it falls rather than moved down first, and a break needs a word before it: neither an entry's tag nor a line's indentation counts, so an indented line of code never leaves a blank row behind it. Only the drawing breaks lines. The entry keeps its text as it came, so a resize wraps it afresh.

**Token counts on a stream need asking for.** The protocol puts no usage block in a chunk, so for five phases the streaming path — the default — could not say what a reply cost or how full the context was. #450 asks with `stream_options.include_usage`, which makes the server send one last chunk with an *empty* `choices` array and a `usage` object; jicuna sends it only to a client that asked, because a client that did not may not survive that shape — `delta::parse` itself refused it until it learned to read it.

## The layout, as built

    top line             the prompt that what is on the screen answers, or what --task says
    transcript           your prompts, the reply, tool calls, build output, edits, notes
    prompt               wrapped, up to five rows; replaced by the write question while one is up
    status line          tokens in / out, dollars, ctx used/ceiling, rounds, attempts, state and clock;
                         at the right, the model, the edit format, the build, and
                         ask, edits or auto in a colour of its own

Each transcript entry carries a tag: `>` for what you typed, nothing for the model, `::` for a tool call, `|` for build output, `**` for an edit, `--` for juanaco talking about itself. Each has a colour or a shade as well (#507), with the model's own words in the terminal's colour. Which, is [for you to choose](#colours). The colour repeats what the tag says and never replaces it. It was lost when the pad went (below), and came back when a line of the transcript became text and a look for each byte of it.

Notes are the faintest, because they are most of the screen and say the least. A prompt is the same in the transcript as on the top line (#527), and bold, so one that is scrolled up to is seen to be about to take its place there. A write question is bold and in a colour that little else has, being the one line that waits for somebody. In `classic` the colours are the bright half of the terminal's own palette where it has sixteen or more (#517), so a theme still decides what each looks like, and the plain ones where it has eight.

**The top line is the prompt's alone**, and what it is asked with is at the bottom right. At the end it is the latest one, and scrolled back it is the one that the top row of the view answers (#527), so that somebody reading back can see what was asked. Above the first prompt it is empty, since nothing had been asked. It has the `> ` a prompt has everywhere else; what `--task` says is a title, which has none and stays. When the bottom line cannot hold everything, the rounds and attempts go first, being what `/mode` says, then the edit format, then the model. How much is asked about stays (#660): a window with no room for all of the counts loses some of those first.

**A prompt wider than the screen wraps** (#516), between words where it can, to as many as five rows, with the caret's always in view. Until then it was cut at the edge and typed blind. Nothing is dropped at a break, as it is in the transcript, because the caret has to have somewhere to be.

**A reply's Markdown is drawn, as far as bold, inline code, headings, fenced blocks and tables** (#507, #527). `harness/markup.hh` reads it, and its rule is that code is not Markdown: replies are full of C++, not all of it marked as code, and `char **argv` without its stars is wrong code that looks right. So anything in doubt is left as written. Nothing in a fence, a code span or a search/replace block is read, `**` counts only as a pair on one line held against what it encloses, and single stars and underscores never count. What a reply has not finished saying is drawn as it stands: half of a `**bold**` is two stars until the rest arrives.

**A heading loses its hashes** and is bold and in a colour or a shade of its own, or bold and underlined where the terminal has none for it, with a blank line above it if the model left none. One hash is a comment as often as a title, so it is a heading only with a blank line on either side, and while a reply arrives it stays as written until that line has.

**A table is laid out to the screen** (#527): each column as wide as its widest cell, and when that is too much, the narrow ones keep their width and the wide ones share what is left, their cells wrapping inside the column. Once any cell wraps there is a rule between rows, to show which line belongs to which. It takes a line with bars in it and under it a line of dashes with as many columns, so `a || b` and a shell pipe are not tables, and a bar in backticks or after a backslash is part of its cell. When some column would have less than eight characters the table is drawn as it was typed. The lines are box-drawing characters in a UTF-8 locale and ASCII in any other. Widths are counted in columns, since a tick or a Chinese character takes two; the ranges are the common ones and not all of Unicode's, so a rare one can put its row out by a column.

Only the drawing changes. The entry keeps the reply as it came, which is what the model is sent back and what the edits are parsed from. Nothing but a reply is read this way, so a prompt with stars in it shows them.

### Colours

**There are four sets, each for a dark background and for a light one** (#531):

| `colors =` | |
| --- | --- |
| `pro` | greys, and a colour for what matters: a file that was written, a question that waits, and what is done without one |
| `warm` | red to yellow |
| `cool` | violet to green |
| `classic` | what there was before there was a choice, in the terminal's own palette where it can be |

`colors = warm light` is one of them, and what is left out is `pro` and `dark`. juanaco cannot tell what the background is. **All of them can be read**: in each but `classic dark`, whose colours are the terminal's to choose, every text is at 4.5 to 1 or more, on black and on a dark grey, or on white and on cream, and a test holds them to that.

**One thing by itself goes over the set**, in whatever order they are written:

```
colors = cool
color-heading = 208
color-note = bright-blue
color-mode-auto = black on orange
```

There are `prompt`, `heading`, `code`, `tool`, `build`, `edit`, `note`, which is the bottom line as well, `question`, and `mode-ask`, `mode-edits` and `mode-auto`. A colour is `red` or `bright-red` and the like, `grey`, `orange`, a number from 0 to 255, or `default`, which is the terminal's own. `black on 208` says what is behind it too, and one colour for a mode is that of its block. `preset` is what the set has.

**`/colors` shows all of them, each in its own**, and tries others at once: `/colors warm light`, `/colors heading 208`. That lasts until you leave, and it says which line keeps it. juanaco does not write to your config.

- **A colour that the terminal does not have is the nearest that it has**, a grey for a grey, since one config is used in several terminals. With fewer than 256, the three modes are as in `classic`, or two of them would be alike.
- **BYPASS is red whatever is chosen.**
- **There are no flags for these**, which would be a dozen more in `--help`.

There is no colour where the terminal has none, or when `NO_COLOR` is set, or with `color = off`; the setting overrules the variable. Inline code then keeps its backticks, which would otherwise be all that said it was code. Bold is not a colour, and stays.

**The transcript is a list of typed entries rendered on demand**, as designed — and that turned out to be load-bearing for a reason the design did not foresee. The first version drew it into a curses pad, blitted with `prefresh`; the `refresh()` that followed pushed `stdscr` over the top, whose copy of those rows was blank, so the transcript was painted and wiped on every draw and **nothing but the header, the prompt and the status line was ever visible**. Keeping the text is what made the fix simple rather than a refresh-ordering puzzle: the visible slice goes straight into the one window everything else is in.

The status line's last word says what is true, not what is likely:

| word | means |
| --- | --- |
| `idle` | nothing in flight |
| `waiting 12s` | sent, and nothing back yet |
| `running make -j4 check 198s` | a command or the build (#624), and how long that has taken; `running a command` where the line has several |
| `streaming 14s` | tokens arriving |
| `asking 3s` | the worker is blocked on a write question — on you |
| `cancelling 1s` | Escape was pressed and the work has not stopped yet |
| `reading 2048 of 4096 12s` | the server is reading the prompt, and says how far it has got (#451) |

**`waiting`, not `prefill`, unless the server says.** From the client's side a server that is prefilling and one that has died are the same thing, and the table at the end says how long that silence lasts. Since #451 jicuna says how far it has got, as an SSE comment every 256 tokens, and then the status line reads `reading 2048 of 4096`: the one number juanaco could not make up, from the only party that knows it. A server that says nothing still gets `waiting`, and never an estimate. **`asking`, not `streaming`**, came from a live run that showed `streaming 7s` beside a dialog — busy, when it was in fact waiting for the person reading it.

## Where the work runs

The harness blocks: `exchange` makes a synchronous HTTP request, `builder` runs a compiler, `apply` touches disk. So `until_built()` runs on a `sys::relay` thread — jlib's established answer for a long external action, and what jicuna already does for generation — reporting back through a pipe while the curses loop reads keys with a 50 ms `timeout()` and drains events between them. `net::http` being synchronous is right here rather than a limitation: the async machinery exists for things that are not a single connection in their own thread, and this is one.

The model list is fetched on **a second relay**, at startup and on `/model`. It started on the request's, which meant a prompt typed while the list was in flight was refused, as one was then, for a question nobody had asked.

### What runs backwards

Every event flows worker to UI, and two things go the other way. One is what is [sent while the model is at work](#sent-while-the-model-is-at-work), in an `outbox` that both threads take from. The other is the answer to a question. The worker asks, **blocks**, and is answered by a keystroke only the UI thread can collect. That is `confirmer` — a mutex, a condition variable and one slot, not a second relay, because a relay is a descriptor and a queue and this carries a single value that is only ever outstanding once.

```mermaid
sequenceDiagram
    participant U as UI thread
    participant W as worker, on a relay
    participant S as jicuna
    U->>W: a request, copied into a job
    W->>S: POST chat completions, streaming
    S-->>W: chunks, then usage, then DONE
    W-->>U: each fragment, through the relay
    W->>W: deliver runs the dry run first
    W-->>U: a write question, then the worker blocks
    U->>U: the question owns the keyboard
    U->>W: yes, no or stop, through the confirmer
    W->>W: apply writes what was agreed to
    W-->>U: what was written, and the tally
```

The design named three ways this hangs a program, and each has an answer and a pty test:

- **Escape at the dialog** is `abandon()` — stop, to this question and every later one, without waiting. Stop is not no: no leaves this file and goes on asking; stop leaves every remaining file unasked, *and ends the attempt*, so an edit agreed to before the Escape is not built and sent round again.
- **A resize mid-dialog** is handled by where the question lives: in the state `draw()` repaints from, so `KEY_RESIZE` redraws it with everything else.
- **Leaving while the worker is blocked** abandons first. Otherwise the worker would sit out the exit's two-second grace and be `_Exit`ed past — the wrong way to leave something that was only waiting for an answer.

Two more hazards were found by thinking about the keyboard rather than in the design. While a question is up **it owns the keyboard**: a `y` meant for it must not land in the prompt, and whatever was being typed is kept and comes back intact. And **a double tap must not answer a question nobody saw**: both bytes of `yy` arrive in one read and the next question appears microseconds later, so `flushinp()` discards typeahead after every answer and when a question appears.

## Escape

It stops a reply. Returning false from the body sink abandons the response and closes the socket, and a closed socket is what jicuna notices — in `peer_gone()` between tokens and, since #402, during prefill — so Escape frees the server's model rather than merely stopping the rendering. What had arrived stays in the transcript.

**What was sent and waits goes back into the prompt**, since it may not be meant any more, or only be what the reply was stopped for. Enter sends it.

**What the design said next was wrong until #461.** It said Escape stops a reply *without ending the conversation, because the turns so far are the context for the next prompt* — and every prompt was laid out afresh, so there was no conversation to keep. Now there is, and an Escape keeps every round the model finished; the round it cut off stays in the transcript and is not sent.

## A conversation, and the files as they are now

Each prompt carries the ones before it (#461). The design question was real: replaying earlier turns means replaying them against files the edits have since changed. juanaco answers it the way aider does, with one addition:

- **The files are laid out fresh every prompt**, as they are on disk now, next to the new request — so the model always sees its own edits, written.
- **The earlier turns go between the system prompt and that request**, in order, so a follow-up knows what it was asked and what it answered.
- **What would be a stale copy is not replayed.** An earlier request goes without the files that were in front of it. An edit block in an earlier reply becomes a line that says there was one and whether it was written, which on a whole-file reply is also most of its size. An earlier tool result becomes a line saying how long it was: a file read two prompts ago is not the file now, and reading it again is a call away. A refusal stays as it was.
- **And the model is told that it was there** (#550): `[the result was here, 39728 bytes, and you had read it when you wrote what follows; ...]`, and once in the system turn what such lines mean. They said "not repeated: call again" at first, and that was all a model had to go by. Resumed the day after, one concluded that it had never seen the files, and took back two answers that were right. One that came after the last thing the model said, because the prompt was stopped there, says that instead. A session saved with the old words is given the new ones when it is opened. The prose is all kept.
- **Files get the budget first**, then the newest earlier prompts, up to half of it, each whole or not at all; the oldest go first, and the transcript and `/files` say how many. A model answering from a stale memory of a file is worse than one that has forgotten the conversation.

`/new` starts a fresh conversation. A prompt the model never answered — cancelled before its first round finished — is not kept, because it would sit in front of the next one as a second question; the transcript already shows it. The pieces are `jcode::remember()` and `jcode::fit()`, and `until_built()` now hands back the conversation as it ended; jcode's own CLI is one prompt and does not use them.

**It lands at once** (#556), whatever the request is waiting for: the thread that has the keyboard ends the connection, by a `sys::cutoff`. It used to be noticed when the server sent something, which in the silence before the first token could take a minute. Against jicuna that frees the model as well, since it sees that nobody is there. `/quit` with a request in flight leaves as quickly. What nothing can end is the looking up of a name.

## Sent while the model is at work

**A prompt that is sent while a reply is coming waits, and goes with the model's next round** (#679). It was refused, and had to be sent again by somebody who watched for the end, when what one thinks of meanwhile is often about just what is being done: "leave the tests alone". It is above the prompt until it goes, and then in the transcript, where it was said:

```
waits: leave the tests alone   (Up takes it back)
> 
```

- **It goes after the results of a round**, and what was sent before stays as it was, so that a provider's cache still has it. For the model it is a turn of the user's own, and not a line in a result, where it could as well be from a file. It says that it was sent meanwhile and that the request still stands, or a model would take it for a new one.
- **With no further round it is the next prompt**, and so it is where the model had been told to answer with what it had, or where there is no room for it. Several go together, in their order.
- **Up in an empty prompt takes the last one back**, to be changed or not sent.
- **Escape gives all of them back**, and so does a request that fails: what is meant for a reply that nobody will see is not sent by itself. What is sent after the Escape goes.
- **A question keeps the keyboard**, and nothing that waits is an answer to it.
- **It is saved with the session**, and `--resume` puts it in the prompt.

Commands are not prompts, and act at once as before. `/new`, `/compact`, `/undo` and a skill still ask you to wait for the end.

## How far a prompt may go

**There is no limit on rounds** (#552). There was one, 8, for a model that asks for tools for ever, and what it did in practice was to stop a good one that was about to answer: eight rounds of reading, everything read sent again in each, and no reply. Somebody is watching juanaco, and has Escape. `rounds` sets one, `none` takes it away again, and jcode, which runs where nobody is watching, still has 8.

**A model that goes round in a circle is stopped**: the same calls with the same results, for the third time, whatever was between them. It learns nothing from the third that it did not from the second. The same call with another result is not that, since asking again is how one waits.

**`context` is what a prompt may come to**, all of it (#501): the files, the instructions, the conversation, and what the model reads, with an eighth kept for the answer. It goes by the server's own count where there is one. **What is being worked on comes before what was** (#600):

- **Earlier prompts have at most half of it**, the newest of them. The rest is for the prompt itself: given all that there was, a long session began each one with no room to read a file.
- **When there is not enough, more of the oldest go, on the way**, before a call is refused.
- **Of a result that is too long still, the model gets both ends**, and that it ran, how long it was and how much room there is. It can ask for some of the lines.
- **With next to no room a call is not run, and the model is told that.** It was once run and then said to have failed, and a model whose build had passed wrote that nothing had been done.

The bottom line has `ctx` against `context`, or against what the model takes where that is less, and juanaco says so when three quarters of it are used. `/new` begins a fresh conversation, and `/compact` a shorter one.

### A long conversation

**`/compact` has the model write a note that the work can go on from** (#600): what you want and what you have said that still holds, what was decided and why, how things are, what is still to be done. The conversation is then that note and the last two prompts, word for word. The note is on the screen as it is written, so that you can say what is wrong with it.

- **It happens by itself** when the oldest prompts would be left out for the next one. What you typed is sent when the note is there. With `compact = off` they are left out, and juanaco says how many.
- **All of what there was is kept**, as a session of its own: juanaco says which, and `--resume` opens it.
- **It is a round over all of the conversation**, and is paid for as that. Each one after it is shorter.
- **Escape stops it.** The conversation is as it was then, and what you typed is back in the prompt.
- What was read that may be a secret, and what you agreed to for the session, hold as before.

It is a note, and something is lost in one. What has to hold for good belongs in `AGENTS.md`, which goes with every prompt that has room for it.

**However it is stopped, it answers.** The last results go to it with a line that says why there will be no more tools, and to answer with what it has. A note here says the same. If it asks for a tool all the same, that is the end.

**Each tool call is shown as it is made**, between what was said before it and after, so that a long prompt can be followed. They were listed together at the end until there was no limit, and then the screen could say nothing for minutes.

**What a prompt came to is the last thing said of it**, over all of its rounds: `-- 9 rounds, 171,204 in, 1,932 out, $0.36`. The dollars are there when `price` names the model: `price = claude-sonnet-5-5 2 10`, for a million tokens in and out. juanaco has no prices of its own, because a table would be wrong before long and nobody would know. The bottom line has the total since it was started, with a `+` when some of it was by a model with no price.

It used to compare an estimate with the first round alone, so nine rounds looked like one. The estimate is in `/stats` now, and has the conversation in it, which it left out while the server's count did not.

## Keys and commands

| key | what it does |
| --- | --- |
| Enter | sends — or, while a request is in flight, [has it wait](#sent-while-the-model-is-at-work) for the model's next round |
| Shift-Enter, or Ctrl-J | a newline in the prompt rather than a send |
| Tab | finishes a command, or a model, file or mode after one, and then lists what it can be |
| Shift-Tab | goes from asking, to edits unasked, to `auto`; see [below](#asking-less) |
| Ctrl-U | clears the prompt |
| Ctrl-W | deletes the word before the caret, back to a space |
| Ctrl-K | deletes to the end of the line, and at the end of one, joins the next to it |
| Ctrl-Y | puts back what Ctrl-U, Ctrl-W or Ctrl-K took |
| Ctrl-Left and Ctrl-Right, or with Option (Alt) | move by a word |
| Ctrl-A or Home, Ctrl-E | the start and the end of the line |
| Delete, or Ctrl-D with something typed | deletes the character at the caret |
| Up, Down | bring back what was sent before, and come forward again; the first Up in an empty prompt takes back one that still waits |
| the wheel, or a trackpad | scrolls the transcript |
| Ctrl-B, Page Up | reads back a page |
| Ctrl-F, Page Down | comes forward a page |
| End | returns to the end |
| Escape | stops a reply, and gives back what waits for it; at a write question, stops asking |
| `y` / `n` | at a write question |
| Ctrl-C, Ctrl-D on an empty prompt, `/quit` | leaves |

**Ctrl-U is load-bearing, not a convenience.** The prompt can have something in it that nobody has just typed, such as what Escape gave back, and without a way to clear it, `/quit` typed next became `and so is this/quit`, which is not a command, and Ctrl-C was the only way out.

**The editing keys are a shell's** (#525). A line is what was typed as one, up to a line break, and not a row it was wrapped into. Deleting several times running is one deletion to Ctrl-Y, in the order it was in. End is not the end of the line, because it returns to the end of the transcript; Ctrl-E is.

**A paste goes into the prompt whole, and none of it is a key** (#569). A line break in one is the same byte as Enter, so the first line used to be sent and the rest came after it, and a `y` in one could have answered a question. A terminal says where a paste begins and ends when it is asked to. Nothing is sent until Enter, and one that comes while a question is up is in the prompt when that is answered.

**Shift-Enter in Apple's Terminal is not to be told from Enter by what is sent** (#571). macOS says which keys are held to any program that asks, so juanaco asks when an Enter comes, there and nowhere else. Other terminals send one of two codes for it, some only when set to, and Option-Enter does the same where Option is Meta.

What Apple's Terminal sends was recorded for this. Option with an arrow arrives as Escape and a letter. Option with Backspace arrives as a plain Backspace, so it deletes a character; where a terminal does say so, it deletes a word. Control with an arrow does not arrive there, macOS having taken it, and is the usual one on Linux; both are taken everywhere.

**Escape acts at once.** curses waits to see whether one is the start of another key, a whole second unless told, and that is how long stopping a reply took: 1005ms, and 65 now. A key that starts with an Escape comes in one piece, so 50ms is long enough to tell. `ESCDELAY` in the environment is left as it is, for a connection slow enough to need it.

**Tab fills in as much as is certain** (#541): `/model claude-fa` becomes `/model claude-fable-5` where all that begin so agree that far, and Tab again lists them. `/add` goes a directory at a time, by what git has or would take, and `/drop` has the files that are offered. The only one that fits gets a space after it. In a prompt that is not a command it does nothing.

**Up brings back the prompt sent before**, and again the one before that (#514), to send again or change first. Down comes forward, and past the newest is whatever was being typed, as it was left. Commands are there too, and the same line twice running is there once. In a prompt of several rows, whether typed as lines or wrapped, Up and Down move a row at a time first, and only from the first or the last go to what was sent. Changing a line brought back does not change what was sent: the change lasts until something is. Clearing one with Ctrl-U keeps the place, as a shell does. A resumed session starts with its own prompts, though not its commands, which it does not keep.

**Reading back** (#512) turns a screen less two rows, so the last lines read are still there to go on from. Ctrl-B and Ctrl-F are `less`'s, and are there because a Page key may not be: a laptop has them under fn, as fn-Up and fn-Down, and a terminal may keep one, or its shifted one, for itself. Either is taken when it comes. The terminal's own scrollback cannot help, since juanaco draws on the alternate screen.

While somebody is reading back, what arrives goes on below without moving the view, and the rule under the transcript says how many rows are there. Sending anything returns to the end, and so does a write question when it is asked; the pages still turn while it waits, to read what it is about. A reader's place is kept as an entry and how far into its text, not as a count of rows, because the rows are made afresh at every width: a resize leaves the same words at the top. In a table it is the row of the table, and how many lines down that row, so a resize in the middle of a very tall row stays in the row and moves some lines within it.

**The wheel scrolls the transcript because juanaco asks the terminal for it**, and that has a price: **selecting text by dragging then needs a key held**, fn in Apple's Terminal, and often Shift or Option in others. Left unasked, a terminal turns the wheel into arrow keys on the alternate screen, and Up and Down are for what was sent before. Nor can the two be told apart by speed. Measured on Apple's Terminal, a scroll sends an arrow every 17ms at its fastest and one at a time up to 120ms apart as it dies away, and a held key repeats every 83. `mouse = off` leaves the mouse to the terminal: dragging selects again, and the wheel goes through what was sent.

A prompt that starts with a slash is written `//like-this`, IRC's convention, because a coding harness meets a leading slash the first time someone pastes an absolute path.

**A command is a slash and a word, on one line**, so `/usr/bin/make: No such file` is a prompt, and so is anything of several lines. The second slash is only for a prompt that would be a command.

| command | what it answers |
| --- | --- |
| `/model` | what the server lists, each with its context, the one in use marked; `/model NAME` chooses, and a name the server does not list is refused on the spot |
| `/stats` | tokens in and out across the session and what they cost, what the estimate of the last prompt was worth, **context used against the model's ceiling**, the layout budget, and the last request's rounds, attempts and seconds |
| `/files` | what the last request put in front of the model, what `lay_out()` left out and why, against which budget — and how many earlier prompts went with it |
| `/rules` | what the model may read, edit and run, and what this session has agreed to |
| `/compact` | has the model put the conversation together in a note, and goes on from that; see [below](#a-long-conversation) |
| `/skills`, `/NAME` | the [skills](#skills) there are, and to load one, with what is typed after it |
| `/monitors` | what is [watched](#what-is-watched) while this runs, and how each does; `/monitors stop NAME`, `start NAME` |
| `/undo [N]`, `/redo` | put back what the last prompt changed, or the last N; and take that back; see [below](#undo) |
| `/new` | a fresh conversation: earlier prompts are no longer sent, and what follows is saved as a session of its own |
| `/sessions` | this project's saved sessions, newest first |
| `/add NAME...` | offers these files too, from the next request, each with about what it costs |
| `/drop NAME...` | stops offering these |
| `/colors [SET]`, `/colors NAME COLOUR` | what each thing is drawn in, and others to try; see [above](#colours) |
| `/mode` | edit format (`whole` or `hunks`), build on or off, rounds, attempts |
| `/help`, `/quit` | |

`/files` answers the question you most want answered when a model edits the wrong thing: what did it actually see? `lay_out()` always decided that and recorded why; nothing showed it after its one transcript line scrolled away.

`/stats` answers two questions rather than one. #437 measured a conversation's key-value cache at 1.53x the model's file size by 2048 tokens, and on a 16 GB machine with a 4.4 GB coder model that is a limit reached in ordinary use — and the symptom is paging rather than an error, because **a load that does not fit succeeds**. The second question is speed: decode falls from 20.1 to 9.6 tok/s between 256 and 4096 tokens of context, so the same number explains why a long session feels slower than a fresh one.

**The ceiling comes from the server now.** The OpenAI model list carries names and nothing a client could size a request by, so jcode's `--context` was always *told, not asked*. #450 adds `context_length` to jicuna's `/v1/models` — the GGUF's own key, read with the same function a load uses, so the ceiling reported is the ceiling enforced. A client that does not know the field ignores it. jicuna reads it for every model at startup, about 10 ms a file, so the list never touches a disk. With several models offered and none chosen, juanaco shows `?` rather than guess which one the server will pick.

Three bugs in these commands were found while making them real, and each was invisible from the outside. **`/model NAME` had never switched anything**: it set the field the top line drew from, and every request was built from `--model`. **`/stats`' token totals reset at every prompt**: the worker sent a running total and the UI assigned it. And the doc and a message both promised a conversation that did not exist (above).

**`/add` and `/drop` change the files between prompts** (#494), which before meant quitting, naming them again, and losing the conversation with the process. They refuse what an edit would refuse, each with its reason: a name that does not exist, a directory, and anything outside `--root`, whether by `..`, an absolute path or a symlink pointing out. The check is jcode's `under()`, the function the read tool already asks, and the rule apply() enforces for a write (with the parent directory resolved instead, because a file being written may not exist yet), so a file `/add` takes is one an edit can land in. It resolves with `realpath` against the resolved root rather than inspecting the string, so the three ways out are one question.

A name is kept as its path under the root, so `./util.cc` and `util.cc` are one file and the second `/add` says it is already there. `/drop` matches the name as offered first, and then the same file by another path, so a file deleted from disk can still be dropped by the name it was added under. While a reply is coming, both say they apply from the next request, because the one in flight was laid out when it was sent. Names are split on whitespace, as every command's arguments are, so a file with a space in its name cannot be added; there is no globbing, because there is no shell.

## Settings

**Everything juanaco is told can be in a file, and a flag beats it** (#489). The file is `$XDG_CONFIG_HOME/juanaco/config`, or `~/.config/juanaco/config` when that is unset, which is where #484 decided configuration goes: in `$HOME`, never in the project. A relative `XDG_CONFIG_HOME` is ignored, as the basedir spec says, because it would name a different file in every directory juanaco starts from.

```
# every session
url = http://127.0.0.1:8099/v1
model = coder
context = 16384

# only under this directory
[~/src/jlib]
build = make -C build -j8
loop = on
```

### The first start

**With no config, juanaco asks a few questions and writes one** (#663), before there is a screen; `juanaco --setup` has them again. Whose model it is to be: Anthropic's, one on this machine, which is looked for at the ports of jicuna, llama.cpp, Ollama, LM Studio and vLLM, or one at another address. The key, if the server wants one. Which model, of those that the server lists. Then one short request shows whether all of that works, with a tool in it, since there are models that take none; what that costs is said first. Last, whether the terminal is dark or light.

- **Nothing is kept until all of it has been seen**, and agreed to: not the config, and not the key, which goes to [the keychain](#a-key-for-an-endpoint-that-wants-one) or is a program's to print. `q`, Ctrl-D and Ctrl-C leave at any question, and then nothing is written.
- **It loosens nothing.** `yes` and `allow` are in the file as comments, for whoever wants them, and so is `price`: what a model costs is not what a server says, and a wrong price is worse than none.
- **All else is left at its default, and is not in the file**: a default that was copied there is one that no later version can mend.
- **`context` is what the server says that the model takes, and at most 200,000**, since all of it is sent again with every round.
- **A config that is there is never written over.** `--setup` shows what it would have written, and that is all.
- **A server may say anything**, so a model is listed only if its name is plain letters with no space: one with a line break in it would be another setting.

It asks only at a terminal, and not where `--url` has said whom to ask. Whoever wants neither the questions nor a config can have an empty file there.

### All of them

| setting | flag | default |
| --- | --- | --- |
| `url` | `--url` | `http://127.0.0.1:8080/v1` |
| `model` | `--model` | the server's |
| `context` | `--context` | 8192; everything a prompt comes to, see [below](#how-far-a-prompt-may-go) |
| `tokens` | `--tokens` | 0, the server's; to Anthropic, the most that the model can |
| `protocol` | `--protocol` | `by-url`: `anthropic` to `api.anthropic.com`, `openai` to all others, see [below](#anthropics-own-protocol-and-what-it-keeps) |
| `warm` | `--warm` | 30: for how many minutes after a prompt that is [kept for the next one](#keeping-it-for-longer), or 0 |
| `warm-every` | `--warm-every` | 270: how often in seconds it is read for that, less than the 300 that the server keeps it |
| `cache` | `--cache`, `--no-cache` | on: what is sent is kept for the next request, where the protocol has that |
| `timeout` | `--timeout` | 600 |
| `build` | `--build` | none |
| `loop` | `--loop`, `--no-loop` | off; `/mode build` |
| `fetch` | `--fetch` | `on`: the model may [read pages](#reading-pages) from the web; `ask`, `off` |
| `lend` | `--lend` | none; `gh GH_TOKEN`, once for each program, see [below](#lending-a-token) |
| `monitor` | `--monitor` | none; a name and a command, once for each, see [below](#what-is-watched) |
| `monitors` | `--monitors`, `--no-monitors` | on: they are run |
| `monitor-rounds` | `--monitor-rounds` | 50: how many rounds they may have with nobody typing in between |
| `compact` | `--compact`, `--no-compact` | on: a long conversation is [put together in a note](#a-long-conversation) by itself |
| `skills` | `--skills`, `--no-skills` | on: there are [skills](#skills), where there are any |
| `skill-dir` | `--skill-dir` | none; another directory of them, once for each |
| `commands` | `--commands`, `--no-commands` | on: the model may [run commands](#running-commands) |
| `sandbox` | `--sandbox`, `--no-sandbox` | on, see [below](#where-a-build-runs) |
| `sandbox-read`, `sandbox-write` | the same | none; a path, once for each |
| `network` | `--network` | `loopback`; `none` or `all` |
| `format` | `--format` | `hunks`; `/mode whole` |
| `rounds` | `--rounds` | none, which is no limit; `/mode rounds` |
| `price` | `--price` | none; `MODEL IN OUT`, or `MODEL IN OUT WRITE READ` with what a cache costs, once for each model |
| `attempts` | `--attempts` | 3; `/mode attempts` |
| `yes` | `--yes`, `--auto`, `--ask` | off; `on` is edits, and `auto` [more](#asking-less) |
| `allow`, `ask`, `deny` | none | see [the rules](#what-a-model-may-do) |
| `unattended` | none | off; only in a project's section, see [below](#writing-and-building-with-nobody-asked) |
| `stream` | `--stream`, `--no-stream` | on |
| `color` | `--color`, `--no-color` | on, unless `NO_COLOR` is set |
| `colors` | none | `pro dark`; a [set of colours](#colours) |
| `color-heading` and ten more | none | what the set has; [one colour](#colours) |
| `mouse` | `--mouse`, `--no-mouse` | on: the wheel scrolls the transcript |
| `instructions` | `--instructions` | `AGENTS.md`, else `CLAUDE.md`; empty for none |
| `key` | none | `none`; `keychain` is the one that [juanaco keeps](#a-key-for-an-endpoint-that-wants-one) on macOS |
| `key-command` | `--key-command` | none: no `Authorization` is sent |
| `header` | `--header` | none; `Name: value`, once for each field |

**A setting's name is its flag's, without the dashes**, so one table documents both, and one function applies both: a flag is turned into the setting of the same name and applied after the file. That is also why `--context 16k` is refused now. It went through `atoll` before and became 16, which is a working context of sixteen tokens and no error.

**Every boolean flag has its opposite.** `--ask` undoes `yes = on`, and `--stream` undoes `stream = off`. A flag that cannot undo the file is not overriding it.

**`loop` is new, and is the gap the file made visible.** `--build` names a command and has never turned it on; that was `/mode build on`, typed every session. A file that held the command and not the switch would have moved half of one setting.

**A section is a project directory**, `[~/src/jlib]`, and applies when `--root` is that directory or under it. Several can apply, and they are applied from the least specific to the most, so the most specific wins whatever order the file has them in. They exist because the setting most worth not typing, the build command, means nothing outside its project. Both sides are compared as the filesystem names them, after `realpath`, so a symlink in either path does not change the answer, and `/a/bc` is not under `/a/b`. A section for a directory that does not exist matches nothing: a project that moved should not stop juanaco starting anywhere else.

**What is not a setting:** `--root`, because it picks the sections, `--resume` and `--sessions`, and `--task` and the file names, because they are what this one session is about. And [`--bypass`](#no-sandbox-and-no-questions), which is refused in the file: it is not to be on for having been left on.

**Wrong is said before curses starts**, for the reason a usage error is: once curses has the screen, a message is painted over and lost when it gives the screen back. A name that is not a setting, a value that does not parse, no rounds or no attempts (#511), a section that does not close, and a line that is not `name = value` are each refused with the file and line, and juanaco exits 1. A misspelt setting silently ignored is the usual way a config file fails, and here it cannot. A missing file is not an error, because most people never write one; a file that is there and cannot be read is.

**Only a whole line is a comment.** A `#` after a value is part of it, because a build command can contain one.

**The opening notes say which file was read and which sections applied, in order**, so a setting that came from somewhere is never a mystery:

```
-- settings from /Users/you/.config/juanaco/config
-- for this project: [~/src], then [~/src/jlib]
```

## What a model may do

**Every read, search, edit and build goes through one gate** (#519), `harness/rules.hh`, which answers allow, ask or deny. jcode has the same gate, with no config to add to it. With nothing configured:

| | |
| --- | --- |
| read, search or list what is in the project | allowed |
| read what usually holds a secret: `.env`, `*.pem`, `*.key`, `id_rsa` and its kind, `.netrc`, `.npmrc`, `.ssh/` and a few more | asked about |
| edit | asked about; with `yes` or `auto`, allowed |
| edit `AGENTS.md`, `CLAUDE.md`, or the file `instructions` names | asked about, `yes` or not |
| read or edit anything in `.git/`, or juanaco's own config and sessions | denied, whatever else is said |
| run the build that `build` names | allowed, where it is confined; asked about each time where it cannot be |
| run a command that only reads | allowed, where a sandbox holds it to that; asked about each time where none does |
| read a page from the web | asked about once for each site; with `auto`, allowed unless its address is long |
| run one that writes | asked about; with `auto`, allowed where a sandbox holds it to the project |
| run one [outside of the sandbox](#outside-of-the-sandbox) | asked about, with `auto` too |

The files you name yourself, on the command line or with `/add`, are yours to send and are not asked about.

**This is not a sandbox.** It decides what juanaco does for a model. A build does whatever the tree tells it to, and with `yes` and `loop` both on a model can write a program and have it run, which no rule here sees. What bounds that is [where a build runs](#where-a-build-runs).

### Rules of your own

```
deny  = read private/
ask   = edit configure.ac

[~/src/jlib]
allow = edit docs/
ask   = run make*install*
```

A rule is `read`, `edit`, `run`, `outside` or `fetch`, and then a pattern. A search is a read of each file it finds something in. A list of files (#544) leaves out what is denied and has what would be asked about: that there is a `.env` is not its secret.

- **With no `/`, a pattern is a name, wherever it is**: `*.pem`. With one it is a path from the root: `docs/api.md`, and `./Makefile` is only the one at the top. Ending in `/` it is a directory and all that is in it.
- **`*` and `?` stay within a name, and `**` goes through directories.** Nothing else is special, so `[id].tsx` is a file called that. For `run` the pattern is the whole command, and `*` is anything; see [below](#running-commands) for a line that is several.
- **Deny beats ask, and ask beats allow**, in whatever order they are written, and a section adds to what is above it. So another rule can only be read one way, and a section cannot quietly undo a `deny`.
- **Asking is also what happens to an edit that no rule matches**, so `ask` is for exceptions: to `yes`, or to a wider `allow`.
- **A rule that holds back is read widely, and one that lets through is not.** `ask` and `deny` ignore case, since a Mac's filesystem does, and cover everything in a directory that they match. `allow` is what it says and no more.
- **What may hold a secret, and the instructions, take an `allow` that means them**: one that names the file with no star in it, `allow = read .env`, or the very pattern, `allow = read *.pem`. `allow = read **` was not written with `.env` in mind.
- **One that could never match is refused** with its line, before curses: `deny = read ~/.ssh/` is outside any project, and would look like something kept back.

They are in the file and not flags: `--ask` was taken, and what holds a model back is not a thing to leave out one morning.

**`/rules` shows them all**, yours with the line each is on, in the order they count, and what this session has agreed to and read.

### Answering

| key | |
| --- | --- |
| `y` | yes, this once |
| `a` | yes, and for this file not again |
| `n` | no, and go on |
| Escape | no, to it and to the rest of the prompt |

**`a` is for the one file, and to the same end**: an edit of `src/a.cc`, or a read of `.env`, and not both. It lasts until `/new` or until you leave, and `--resume` does not bring it back, as it does not bring back `--yes`. It does not open the file to a search. What is denied is still denied.

### After a secret has been read

**A build is asked about, whatever was allowed before**, once the model has read something that may be a secret: `run make? .env was read in this session`. Two things that are each fine are not when they come in that order. It is asked once, and again when the model has changed a file since, which is something new to run, or has read another secret.

A secret counts as read however it came: agreed to, let through by an `allow`, shown by a search that may, or offered by you with `/add`. It is part of the conversation, so it is saved with the session, by name, and comes back with `--resume`; `/new` leaves it behind. This is one question at the moment it is most worth asking, and not a proof: a model could be told the same secret another way.

### Asking less

**Shift-Tab goes round three** (#570), and the right of the bottom line says which it is, in a block of its own colour (#660): grey for `ask`, yellow for `edits` and orange for `auto`, unless [other colours](#colours) were chosen. Red is for [`BYPASS`](#no-sandbox-and-no-questions) and for none of them. With no colour it is reversed.

| | an edit | a command that writes | the build |
| --- | --- | --- | --- |
| `ask` | asked about | asked about | not |
| `edits`, which is `--yes` | not | asked about | not |
| `auto` | not | not | not |

**It counts at once**, in the middle of a prompt and between two calls of one reply. It does not answer a question that is up. It is not kept with a session: coming back to one starts from what the config or the flags say.

**`auto` is for what can be undone**, and with [a snapshot](#undo) that is all that happens in the project, `git reset --hard` with it. What cannot be is to destroy something elsewhere and to tell somebody something, so these are asked about as before, and the question says that it was this:

- a path outside of the project. To read one too: a home directory is full of what nobody would know for a secret
- a command or a build after a secret was read
- what a rule of yours, or of ours, asks about: `AGENTS.md`, `.env`
- **every command where there is no sandbox**, where `auto` is no more than `edits`

**Where there can be no snapshot**, a git command by which something can be lost is asked about too, or that makes history: `commit`, `reset`, `restore`, `stash`, `git checkout FILE`, and any with a force option. `git add`, `git switch` and to make a branch are not, where they are all that the line does.

### Undo

**`/undo` puts back what the last prompt changed**, and `/undo 3` the last three that changed something (#577). It says which files first, and asks. `/redo` takes that back, until something else is changed.

**Before the first change of a prompt all of the project is copied**, in whatever mode: `.git`, builds, and what git ignores, which is what git cannot bring back. On macOS a copy shares what is in the files with the project until one of the two changes, so one of jlib with its builds, 558 MB in 3,000 files, takes a twentieth of a second and next to no room. They are beside the sessions, where no command can write, and the last ten are kept, for `--resume` too.

- **What you have changed since is yours.** What there was when the prompt ended is written down as well, and a file that is not as it was then is left alone, and named. With a commit made since, or something staged, all that git has is left.
- **What you change while a prompt runs looks like the model's.** It is in the list, so read that before you say yes.
- **The model is told**, by a line after what it had said, or it would go on as if it were there.
- **A file that is put back has the time of now**, so that `make` builds again what was built from the other one.
- **Nothing is put back through a link** that goes out of the project, were a model to leave one where a directory was. `/undo` is juanaco's own doing, and is in no sandbox.

It does not reach what is outside of the project. And there are none on Linux so far, nor where the project is on another disk than your home directory: `/undo` says so, and `auto` asks about more.

### Writing and building with nobody asked

**`yes` and a build that runs are asked about together, once**, before the first prompt that has both, whether they were there from the start or `/mode build on` came later. Between them a model can write a program and run it, which neither says by itself. No is not leaving: it goes on with each write asked about. Escape sends nothing and puts the prompt back.

For a project where that is what you want, say so by name in its section, and nowhere else:

```
[~/src/jlib]
yes = on
loop = on
unattended = on
```

It is refused above the sections and there is no flag for it, because there it would be an answer about projects you were not thinking of. jcode does not ask: its `--yes` and `--build` are both on the one command that they are about.

### Where a build runs

**In the operating system's own sandbox** (#520), `harness/sandbox.hh`, on macOS. jcode's does as well. **A command that a model runs goes the same way**, in the project's root and with the same `$TMPDIR`. A model that has a shell is told what the build is and has no tool of its own for it; with `commands = off`, and in jcode, there is one. The build after an edit, `loop`, is juanaco's to run and there either way.

**With a shell and a model that knows its way about, neither `build` nor `loop` is needed.** It finds out from the project how that is built, and builds what it has changed. Of 71 prompts here with Opus 5.6, the loop ran some dozen times and never found anything, three of them after a change to nothing but documentation. They are for a small model on this machine, which may well say that it is done with what does not compile, and for where there is no shell. `allow = run make -C build*` is for not being asked about any of them, where that is still asked.

| | |
| --- | --- |
| the project | read and written, but for `.git`, which is only read by a build: a hook in it is a program that git would run later, outside |
| `/tmp`, and a `$TMPDIR` of juanaco's own in it | read and written |
| what macOS keeps for your programs, your own temporary and cache directories | nothing: `git`, `cc` and `make` find out there which program they are, and would run what a build had put there |
| compilers, headers and all else outside of your home directory | read |
| the rest of your home directory | nothing, not even what is there |
| this machine | connected to and listened on, for tests that have a server |
| other machines | not reached, and no name is looked up, which can carry something out by itself |
| the Keychain, and opening or starting anything outside of the sandbox | refused |
| the GPU | none: it is reached through the same services |

**A program that has to have the user's own directories does not work in there.** They were open until somebody looked at what is in them: whoever can write to that one file chooses what you run the next time you type `git`, outside of any sandbox. `sandbox-write` can open one that a project needs, by its path.

It has no input, a session of its own and so not your terminal, and what it leaves running is ended with it. Escape ends it at once.

What a project needs beyond that is for its section:

```
[~/src/rusty]
build = cargo build
sandbox-read = ~/.cargo
sandbox-read = ~/.rustup
network = all
```

- **`sandbox-write` can be read as well.** Neither opens juanaco's own config and sessions, or the project's `.git`.
- **`network = all` leaves a little more open than the network.** No name can be looked up on macOS without speaking to `launchd`, so such a build can do that, and could turn off an agent of yours. It can still not start one. Apple's `curl` knows fewer certificates in there than outside.
- **git has none of your settings**, because it stops altogether when it may not read `~/.gitconfig`. `sandbox-read = ~/.gitconfig` gives them back.
- **It is macOS that says no**, and to a program that is "Operation not permitted". So when a build fails, the first line that the model gets says where it ran and what it cannot do there, or it would set about mending code that is not broken.
- **What the rules keep from the model is kept from a build too**: your own `deny` and `ask`, for reading and for editing, and `AGENTS.md`. Of what usually holds a secret, what git ignores is closed, `.env` say, and what it does not is open, since a project's tests may well need a `.pem`; so is what a build has made in a directory that is ignored. A directory that has something closed in it can be written in and not renamed (#636), or what is closed would have a name that is not. `allow = read .env` opens it to both. In a directory that is no git repository all of it is closed by name.
- **A build inside of one cannot make another.** macOS does not allow it, so what has a sandbox of its own fails in there. jlib's tests of `sys::box` and of Metal say so and are skipped.

**Where there is no sandbox, a build is asked about every time**, whatever allows it, and `a` is not an answer. That is juanaco run in a sandbox itself, and a Linux on which [it can make none](#on-linux). `sandbox = off` is how you say that you accept it; then it is not asked about, and the opening notes say so each time.

**What it does not do.** It can read whatever else is outside of your home directory: another disk, say. And `sandbox-exec`, which it is made with on macOS, has been marked as deprecated for years, though macOS itself goes on using it. If it goes, builds are asked about.

#### On Linux

It is made with `bwrap`, from the package `bubblewrap`, 0.8 or later, at `/usr/bin/bwrap`. What is closed is the same, and a few things are otherwise:

- **What is closed is not there, or is read-only**, where macOS says "not permitted". The model is told that too.
- **It can connect only to servers that it started itself.** This machine is one of its own to it, so a server that you have running cannot be reached, with `network = loopback` either. That takes `network = all`.
- **`/tmp` is one of its own**, kept until juanaco ends. Others have sockets in the real one.
- **What it makes under a name that is closed is taken away when it has ended.** `bwrap` is told of files and not of names, so what is there when a command starts is closed, and what is not there yet can be made: an `AGENTS.md` in another directory, a skill, a git hook. juanaco looks when the command is over and nothing of it is running any more, moves such a file out of the project to `~/.local/share/juanaco/taken/`, and says so to you and to the model, which sees the command as one that failed. **Until then it is there**, for whatever else is running on your machine.
- **A file outside of the project that you agree to, and that is not there yet**, is made somewhere else and moved to its place when the command has ended. What the command writes beside it is not kept, and it is told so.
- **A rebase is refused before it begins**, on macOS too, since it could not go on. The model can ask for it outside.
- **`network = all` opens sockets that have no path as well**, since those belong to the network: X11 has one on some machines, and whoever can speak to it can type for you.

**Ubuntu, since 24.04, lets a program make a sandbox only if AppArmor has a profile for it.** The one for `/usr/bin/juanaco` and `/usr/bin/jcode` is [`jlib/apps/juanaco.apparmor`](../jlib/apps/juanaco.apparmor), which their package installs as `/etc/apparmor.d/juanaco` and loads. It allows their own `bwrap` that, and nothing else that they start. One that you have built yourself is somewhere else and has none: put its path in a copy of that file, in `/etc/apparmor.d/`, and load it with `sudo apparmor_parser -r`. Without, juanaco says so at the start and asks each time. Later versions of Ubuntu have a profile for `bwrap` itself, and need none of ours.

### Running commands

**A model has a shell** (#543): bash, in the project's directory, with pipes and all else that it has. It says of each command whether that writes.

**One that only reads is run and nobody is asked**, `git log | head` or a `grep`, because it can do nothing that matters to anybody. The sandbox sees to that, and not what the model said of it: `rm -rf src` that was said to read fails, and nothing is lost.

| it can | it cannot |
| --- | --- |
| read the project, `.git` with it, and the system's programs | read anything else, the temporary directories and other disks with it |
| write in `$TMPDIR`, which is its own, and gone when juanaco ends | write anywhere else |
| | connect to anything, this machine included |
| | read what the rules keep back or ask about: `.env`, or your `deny = read private/` |
| | see your environment, where people keep keys, but for `PATH` and a few like it |

**juanaco and jcode hide their own environment** as soon as they start. Any program can ask the system for that of another of the same user, and on macOS the sandbox cannot forbid it, so a command could have had a key from juanaco that it was not given. They write over every value where the system looks, but for `PATH` and the few like it. **That helps no other program**: what else of yours runs with a key in its environment can be asked for it by a command, and so can a program that is lent one, for as long as it runs. **A build, and a command that writes, are such programs**: they are given your environment, but for what is lent, so while one of them runs, a command that only reads can have a key from it. With `allow = run make*` nobody is asked about either. The arguments of every program can be seen as well. So a key is best in no environment at all, which is what [`key = keychain`](#a-key-for-an-endpoint-that-wants-one) is for.

**One that writes is asked about, with all of it to be seen**: `? run ./autogen.sh?`. One of several lines, or a long one, is above the question and not in it, and one too long for that is refused. `a` is yes to that same command for the session. It runs [where a build runs](#where-a-build-runs), with the same `$TMPDIR` as those that read, so what one of them made there can be put in the project.

- **`allow = run make*` lets `make check` by, and not `make; something else`.** With a star in it an `allow` is about one command: a line with `;`, `|`, `&`, `>`, `$` or a few more in it has to match a rule with no star, or it is asked about. `deny` and `ask` are the other way round, about any part of a line.
- **A `deny = run ...` is not a wall.** A shell can say the same thing in many ways, and a pattern knows one. It is there so that you are not asked again about what you do not want; the sandbox is what holds.
- **What git has kept can be read out of it.** `.git` is open, since `git log` and `git diff` are most of what this is for. So a secret that was once committed can be read, by one that nobody was asked about.
- **It can take two minutes**, or as long as the model asks for up to an hour, and Escape ends it at once. The first twelve lines that it writes are shown. The model gets up to 32 KB, and of more than that both ends.
- **A git command that you agree to can write `.git`**: stage, commit, change branches. **But for where git takes a program from**, which it would run later and outside of the sandbox: `hooks`, `config` and what points to another, and a rebase that is half done, whose list can have commands in it. One that is not about git finds all of it closed, as a build does. A commit has none of your settings, so no name and no signature: it is better made by you.
- **What is outside of the project is asked for by its path** (#568): `` ? read ~/src/models? for `ls ~/src/models` ``. Yes is for that command, and `a` is for the path, for all that come after in the session. One that writes says in its question what else it would read and write. A link is shown as what it goes to, one that may hold a secret says so, and juanaco's own config and sessions are not to be had.

With no sandbox every command is asked about, those that read as well. `commands = off` takes the tool away.

### Outside of the sandbox

**Some things cannot work in there** (#628): Docker, the GPU, a program that has a sandbox of its own, looking at other processes, installing, and most of the home directory. For one of those a model says in `outside` why, and you are asked:

```
? run OUTSIDE the sandbox: docker run --rm jlib-build make check? it was not tried inside; it says: Docker cannot be reached from it
[y] yes   [a] yes, all session   [n] no   [Esc] stop asking
```

It then runs as if you had typed it, with your files, your keys and the network, but for what is [lent](#lending-a-token) to one program and no other.

- **What is known comes before what the model says.** `inside it ended with 1: ... Operation not permitted` is what came of the same command in the sandbox. `it was not tried inside`, for something like `make`, is a reason to say no: a failure of any other kind is no better outside.
- **It is asked about each time, in `auto` too**, unless a rule names it: `allow = outside docker run*`. As for `run`, one with a star in it is about one command and not several, and `a` is for that same command until `/new`. An `allow = run ...` is not about these, and a `deny = run ...` is. After a secret was read each one is asked about, whatever allows it.
- **A rule for `make` is full trust**, and so is one for anything else that runs what is in the project: a model can write that. One for `docker run` can be, since it can give a container the whole disk. Name the one that you mean, `allow = outside docker run --rm jlib-build make check`, and not all of them.
- **`/undo` is about the project**, and not about what else was changed.
- **A model knows of it** from the tool's description, which has what never works inside and your rules, and from the note on a command that failed in the sandbox. What only your project knows goes in its `AGENTS.md`: "the GPU tests have to run outside". Tests that are skipped there fail nothing, so nothing says that they were, but for what they print.
- **Your `deny` for files holds there too**, `deny = read private/`, and nothing else does; see [below](#no-sandbox-and-no-questions) for what that costs.

Where there is no sandbox all commands are outside, and such a rule lets one through there, or with `deny` does not.

### No sandbox and no questions

**`juanaco --bypass` is for where the machine itself is the wall** (#635): a virtual machine, or a user account of its own. A command runs as if you had typed it, and nothing is asked about, not the reading of `.env` nor an edit of `AGENTS.md`.

**Do not use it in the account that has your keys.** What a model reads can have instructions in it that are not yours: a page, an issue, a review that somebody filed. With a sandbox, or with a question, such a thing has something to get past. Here it has what you have, your keys, your logins and the network, and nobody sees it before it is done. A model that is merely wrong can do as much. **`/undo` is about the project**, and brings back nothing that was changed elsewhere or was sent.

- **It is a flag and nothing else.** Shift-Tab does not get to it, no command turns it on, it is refused in the config, and `--resume` does not bring it back.
- **The bottom line begins with `BYPASS`** for as long as it is on, whatever there is no room for.
- **What a monitor wakes is not in it.** Nobody typed that prompt, so it is held and asked about [as it would be without](#what-is-watched), and `monitors ask` on the right of the bottom line, or `edits` or `auto`, is what Shift-Tab changes. But what came of it is in the conversation that your next prompt goes on with.
- **A `deny` holds**, for each kind of rule, and so does what is always denied to an edit or a read: `.git`, and juanaco's own. An `ask` does not, of yours or of ours.

**A `deny` for files is kept from commands as well**, by a sandbox that closes those and nothing else. What that costs is that a command can then run neither `sudo` nor, on macOS, `ps`, nor anything that makes a sandbox of its own. With no such rule there is none, and no cost. It holds the command and what that starts, and not a program that was running already and does something for it, as Docker does. Where there is no sandbox to be had a command is not kept from them, and the opening notes say so.

### Lending a token

**A command has no network and sees no key, and `gh` wants both** (#580). So a program can be lent something of juanaco's environment:

```
[~/src/jlib]
lend  = gh GH_TOKEN
allow = run gh issue view *
allow = run gh issue list*
```

juanaco has to have it itself: `GH_TOKEN=$(cat ~/.config/gh-for-juanaco) juanaco`, say, which leaves it out of the shell. If it has not, the opening notes say so.

**Take what you lend as known to the model**, and to whoever has the model do something, a web page that it read perhaps. So what counts is what a token may do, and you decide that when you make it:

- **Make one for this**, at [github.com/settings/personal-access-tokens](https://github.com/settings/personal-access-tokens): for the repositories that it is about, with the rights that are needed, issues to read and write say, and with a day on which it ends.
- **Not `gh auth token`.** That is what you are logged in with yourself, and can mostly do all that you can, in every repository. juanaco says so at the start if it is lent that, or a token of the older kind, which cannot be limited to repositories.
- **Keep it in a file that no command can read**: outside of the project, and of what `sandbox-read` and `sandbox-write` open. And `chmod 600`, for the other users of the machine.

**The program is not run where the command is.** A sandbox is for a whole line of commands, and with a token in it all that is on the line would have it, and the network to send it with. What is there by the name of `gh` is a stand-in, which hands its words to juanaco and waits. juanaco runs the real one in another sandbox, which has the token, the network and what macOS checks a certificate with, reads the project and writes nothing in it. So this works, with each call on its own:

```
for i in 568 569; do gh issue view $i --json title -q '.title'; done | grep -i tab
```

- **A rule is about a call**, by then without a shell round it: a `|` or a `;` in its words is only that. So `allow = run gh issue view *` is all of those, wherever they are, and nothing else on the line.
- **Every other call is asked about, in `auto` too**, with all of its words to be seen: an issue or a comment is there for everybody once it is sent, and no `/undo` takes it back. Of a file that it sends, or what is piped to it, only the name is in the question, or a `-`. `a` is for that same call.
- **Allow the calls that only look**, `gh issue view` and the like, and be asked about the rest. One that has `git` do something, `gh pr checkout` say, can run what the config of a repository names, and that has the network ([#711](https://github.com/xoloki/jlib/issues/711)).
- **After a secret was read each one is asked about**, whatever allows it.
- **The token is taken out of what the program says**, `gh auth token` above all, and no command is given it, nor the build. **That is against an accident, and not against a model that means to have it**: `gh`'s own `--jq` can say it in another spelling, in a call that a rule lets by, what `gh` starts has it too, an extension or `git`, and on macOS any program of yours can be asked for its environment while it runs.
- **The program has a home of its own**, empty to begin with, and not your `~/.config/gh`. No command can write there, since a config can name programs to run.

Where there is no sandbox nothing is lent: commands see all of the environment, and each is asked about.

### Reading pages

**A model can read a page from the web** (#518), by its address: documentation, for what it would else answer from memory. It gets the main part as Markdown, by the same reader as [jynx](jynx.md), and of a long one 24 KB at a time, with the headings that are further down. There is no search engine: it has to know where a thing is, or find it from a page that it has read.

**It is the one tool that reaches out of the machine, and that goes both ways.**

**Out: an address can carry something away**, a file in its query or a word in the name of its host, and no `/undo` brings that back.

- **Each site is asked about once**, with the whole address, and `a` is for the site for the session. `allow = fetch docs.python.org` is for good, and `*.python.org` for all that are under it.
- **In `auto` one is asked about when there is much in its address**, a host of more than 60 characters, more than 200 after it, or more than 3,000 in all of a prompt's together. A page of documentation is well under that. It bounds what a model that was talked into it could send, and does not rule it out: for a project whose code is nobody's business say `fetch = ask` in its section, or `off`.
- **After a secret was read each one is asked about**, whatever was allowed.
- **Only https, and only public addresses**: not this machine, nor the network that it is on. That is looked at when it connects, for each redirect as well, so that no name can lead there. A `deny` holds for where a redirect goes.
- **Nothing of yours goes with it**, no cookie and no key.

**In: a page is by a stranger, and is handed to a model that writes code.** It is marked as a page's words and not yours, between two lines with a word in them that the page cannot know, so that it cannot say that it is over. That is advice to a model, and it may be talked into something all the same. What holds is what comes after: what it then wants to do is asked about, or in the sandbox, as if it had thought of it by itself.

A site that answers with a check for robots, or a page that is empty until its scripts are run, is said to be that. A model that is given one for the page goes by it.

### What is watched

**A monitor is a command that runs for as long as juanaco does, and each line that it prints is an event** (#591). An event wakes a model that is idle, as a prompt would: a review was filed, a build somewhere else has ended.

```
[~/src/jlib/lima/jlib]
sandbox-read = ~/src/jlib/reviews
monitor      = reviews sh tools/monitor/new-files.sh ~/src/jlib/reviews *-to-*jima*
```

That is a name and a command, with no shell: the words are as they are written, but for a `~/` at the front of one. Tell the model once what it is to do when one comes, "when a review for you is filed, read it and act on it". It does what you have said you want, and if you have said nothing it says what came, and stops.

- **It waits for you.** While a reply is coming, a question is up or something is in the prompt, events are counted on the bottom line, and nothing that you typed is touched. What comes close together is one prompt.
- **It is not you.** A model is told so with each, and that what it reads there may be by anybody. Nothing is allowed for having come of an event: what the model then wants to do is asked about, or in the sandbox, as ever, and a question waits for you as long as it takes.
- **It stops.** Each round is paid for, and nobody may be there to see it. After 50 with nobody typing, `monitor-rounds`, events are shown and wait. Anything that you send, `/monitors` as well, begins the count again.
- **It says when it has ended**, since one that is quiet and one that is dead look the same. `/monitors` says how each does, and `/monitors stop NAME` and `start NAME` do that.
- **One of each for a project.** A second juanaco there leaves it to the first.

**It watches, so it is confined as a command that only reads is**: it changes nothing, has no network and none of the environment, and what is outside of the project has to be opened with `sandbox-read`. Where there is no sandbox it is run as you.

`tools/monitor/new-files.sh DIRECTORY PATTERN [SECONDS]` prints the name of each file that is new. **What came while no juanaco ran is new too**: up to when a model was told is kept, and given to each monitor as `JUANACO_SINCE`, in seconds. An empty line is no event. One in each turn of a script's loop is how it finds out that nobody reads it any more.

### An edit in the middle of things

**An edit is a step, to a model that works by its tools** (#607). What it sent is written, the build is run, and then it is told which files are there and that the build passes, and goes on: to run a test, to change the next file, or to say how it came out. The prompt ends when a reply has neither an edit nor a call. That used to be at the first edit that built, whatever was still to be done.

A model that called no tool for a prompt has said all that it will in one reply, and is not asked again. `attempts` counts builds that failed, and none of these.

### What is said

**A question says why, when it is not only that every edit is asked about**: `read .env? it may hold a secret`, or the rule and the line it is on. One that does not fit a row wraps, and the keys are always there.

**A refusal is told to the model as something to act on**: that the user was asked and said no, or that it is not allowed here, and to go on without. A build that is not allowed ends the prompt as "written, and not built". It is not sent back as a build that failed, which the model would try to fix.

**An edit that could not be written is sent back, with why** (#572), and counts as one of the `attempts`: a block that matches nothing, or a new file with the name of one that is there. It used to be said to you and not to the model, which then went on as if it had been written. Not one that you or a rule said no to, which is an answer; and not a block with no filename, which is most often some code in an answer.

**What a search leaves out is said to you and not to the model.** Files it may not read freely are left out of the result, and a note here says how many matches were in which. If the model were told as much it could ask whether `.env` has an `a` in it, then an `ab`, and read the file that way without ever opening it.

**It is asked about the file that would be read or written, and the name it was given, and the stricter answer counts.** Either may be a symlink's. An edit to a symlink that points out of the project is refused (#537); until this it was written, wherever it pointed.

## Sessions

**A session is saved as it goes, and `--resume` goes on with it** (#503). Starting fresh is still what `juanaco` alone does. `--resume` opens the session of this project that was saved last, `--resume ID` a particular one, and `--sessions` lists them and leaves:

```
20261223-141502  saved 2026-12-23 14:40, 3 prompt(s): describe the current repository
20261222-091733  saved 2026-12-22 11:05, 12 prompt(s): why does the reactor spin when...
```

**And after every round of one** (#566), since a prompt can take an hour: a crash, a closed terminal or a machine that goes down takes the round in flight and no more. A prompt that was cut off so is in the session as far as it had come. `--resume` says that it was, `--sessions` as well, and the model is told where it ended and that nothing is known of what came after, so "go on" goes on with it. A first prompt that nothing had come of yet is not kept. It is saved again on the way out if an `/add` or a `/mode` has changed something since, and then juanaco says how to come back to it. A session with no finished prompt is not written, so opening juanaco and leaving it leaves nothing behind, and resuming one only to read it does not make it the last one.

**What comes back** is the conversation, in the transcript and in the next request, with the files offered, the model and `/mode`'s settings. **The command line beats the session, and the session beats the config file**: what you ask for now, then what you chose last time, then what you usually want. Files named with `--resume` are offered as well as the session's. The model is restored only for the same URL, since its name means nothing to another server.

**What does not come back is `--yes`.** Resuming must not quietly bring back writing without asking.

**The model is told that the session was opened again** (#573), in the system turn: that its tools are as they are described now, and that what was refused before may work. It goes by what it said, and what it said was that it could not.

**What is in the file** is the conversation as `jcode::remember()` leaves it: what was asked, what the model said, and which tools it called, without the files, the edits or the tool results, which would be stale. The model's prose is kept as it was, so anything it quoted is there. There is no key in it, and no field to put one in, and a password in the URL is taken out first.

**Where:** `$XDG_DATA_HOME/juanaco/`, or `~/.local/share/juanaco/`, in a directory for each project named after the root with a hash of its whole path, because two projects can share a name. The path is resolved, so a symlink to a project finds the same sessions. Directories are 0700 and files 0600. Each is one JSON file, and deleting one is `rm`.

**The store is `harness/session.hh`**, and it is careful in four ways:

- **A write is whole or not at all**: a temporary file, synced, then renamed over the old one.
- **Two juanacos on one session do not overwrite each other.** Before writing, the file's time is compared with the one last read or written, under a lock. If somebody else has saved since, this one goes on under a new id and says so.
- **A file it cannot trust is refused by name**: damaged, for another root, or of a `version` it does not know. A list marks it and carries on, and nothing writes over it.
- **A turn is stored as `ai::openai::request` writes it**, tool calls and their ids included, so there is one serialiser for a turn rather than two to keep in step.

If saving fails, that is said once and juanaco carries on without it.

## A key, for an endpoint that wants one

An endpoint other than jicuna needs one, such as Anthropic's:

```
url = https://api.anthropic.com/v1
model = claude-sonnet-5-5
context = 100000
key = keychain
```

**On macOS juanaco keeps it itself** (#704). [The first start](#the-first-start) asks for it, and `juanaco --set-key` does it at any time: it asks for the key without showing it, tries it on the server of the config, and puts it in your Keychain. macOS gives it to the program that put it there, and asks you before any other has it. `--forget-key` takes it away.

- **It is for one server**, and is kept by its name. Whoever can start juanaco can say `--url https://somewhere.else`, and there it does not go.
- **After an upgrade macOS asks you once**, since another build is another program to it. "Always Allow" is right there: it is for that build of juanaco and for nothing else. If it asks when you have not just started juanaco, say no.
- **What it does not stop** is a program that runs as you and means to: it can have libraries or certificates of its own loaded into juanaco. That takes more than calling `security`, which is all that it took before.

**Anywhere else, or with a password manager, a command prints it** (#497): `key-command = pass show anthropic`, say.

**`key-command` names a program that prints the key**, as git's credential helpers do. It is run once, at startup and before curses, with no shell: split on whitespace, as the build command is. Its output, trimmed, is sent as `Authorization: Bearer KEY`, or `x-api-key: KEY` in [their own protocol](#anthropics-own-protocol-and-what-it-keeps), on every completion and on the model listing.

**A command, and not the file or a variable, for two reasons.**

- The config file is readable by anything that can read the home directory. On a machine where several agents run as the same user, that is all of them. A key in the Keychain stays there until juanaco asks, and an agent cannot answer the Keychain's prompt for it.
- juanaco runs the build command as a child, and a child inherits the environment. A key in `ANTHROPIC_API_KEY` would be handed to `make` and everything it starts. A key read from a command lives in juanaco's memory and nowhere else.

**It is as safe as the program that prints it.** `security find-generic-password` prints what is in the Keychain to any script that runs as you and calls it, once `security` may have it, and it may have what it put there. That is why juanaco does not go by it. A model's command in the sandbox cannot reach the Keychain at all, but one [with `--bypass`](#no-sandbox-and-no-questions) can.

**A command in the config is for the server of the config.** With another by `--url` it is not run and no key is sent, which the opening notes say, unless there is a `--key-command` beside it.

**Refused before curses, each with its reason:**

- a command that exits non-zero, said with its status and the first line of its stderr;
- one that prints nothing;
- one whose output is more than one token. A line break in a key would be a second HTTP header, written by whatever printed it.
- a key and a plain `http` URL to anywhere but this machine. A bearer key on plain http is readable by anyone on the path. jlib's TLS client verifies the certificate and the host name, so `https` means the host named.

**The key is never on the screen.** The opening note says a key was read and which program gave it, and the tests check that the key appears nowhere in the bytes juanaco wrote to the terminal, from the first draw to `/quit`. What the command printed is not repeated in any refusal either.

**What Anthropic does not give juanaco**, or gives it otherwise than jicuna, from their own documentation:

- **No prefill progress**, which is jicuna's (#451). The status line says `waiting`, which is true.
- **A model list that is not jicuna's.** It is Anthropic's own API at the path OpenAI's has, so to `api.anthropic.com` juanaco sends `anthropic-version`, asks for every model at once, since a page is twenty, and reads `max_input_tokens` as the context (#521). Another server's may carry neither that nor `context_length`; the ceiling is then `?` and not a guess, so set `context` in the section. A listing that is refused is said with the server's own reason, on one line.
- **A key that can act in several workspaces needs an `anthropic-workspace-id` header**: `header = anthropic-workspace-id: wrkspc_...`.

**`header` adds a field to every request** (#521), and can be given as often as there are fields. One of the same name replaces the one before, so a section replaces the top's and a flag the file's. It refuses a line break, which would be another field, what juanaco sends itself, such as `Host` and `Content-Length`, and what is a secret, such as `Authorization` and `x-api-key`: those are `key-command`'s, for the reasons above.
- **A `temperature` below 1 is a 400 on recent Claude models.** juanaco sends none unless asked, so nothing changes.

**The first two live runs, by OpenAI's protocol, found three gaps jicuna could never show** (#499). Both are fixed, and the scripted endpoint in `make check` now behaves as Anthropic's does, so the next gap of this kind fails a test instead of a paid request.

- **A tool result did not say which call it answered.** The protocol requires `tool_call_id` on every `role: "tool"` turn, and jicuna, which renders results in order, never asked for it. Anthropic refused the conversation: `messages.3.tool.tool_call_id: Field required`. `jcode::converse` now gives every call an id before it is recorded, the server's or one it invents unique across the conversation, and puts the same id on the call's result.
- **A streamed call was kept from its first piece.** OpenAI's protocol streams a call as pieces, the id and name first and the arguments after, each saying which call by `index`. juanaco and jcode took each chunk's calls whole and dropped any piece without a name, so such a call ran with no arguments. `ai::openai::gather()` puts the pieces back together by index. jicuna's whole calls, which carry no index, come out as they always did.
- **A call written as text ended the conversation.** jcode's system prompt asks for `<tool_call>` markup, because Qwen's own is not stable, and jicuna lifts it out of the model's text on the server side. A server that also offers the tools natively leaves the model two instructions. Claude has followed each, on the same request on consecutive runs. Only structured calls continued the loop, so the markup was printed and nothing ran. `converse()` now lifts it with the same `calls_in()` jicuna uses, when a reply has no structured calls and tools were declared. Against jicuna it finds nothing, the server having taken them already.

## Anthropic's own protocol, and what it keeps

**juanaco speaks two protocols** (#548): OpenAI's, which jicuna and nearly everybody has, and Anthropic's own, `POST /v1/messages`, to `api.anthropic.com`. They answer the first as well, which is what juanaco used until this. **But only their own has a cache**, and that decides what a session costs: a prompt that uses tools sends the whole conversation again in every round, and what the server still has costs a twentieth of what it costs to send, or for some models a tenth.

```
-- 12 rounds, 641,220 in (93% from the cache), 4,310 out, $0.24
```

**That share is said after each prompt**, and `/stats` has it for the session, since a cache that has stopped working says nothing by itself.

- **What is kept is the beginning, for as far as it is the same.** Within a prompt each round only adds to the one before. The next prompt has the last one in other words, its results taken out, so what the two have in common ends where the last one began, and juanaco has the server keep that too. To leave the results in would save the writing and cost more in the end: the conversation is three times as long then.
- **The server keeps it for five minutes** after it was last read, and juanaco has it [do so for longer](#keeping-it-for-longer). When it is gone the next round writes it all again, for a quarter more than it costs to send.
- **The project's instructions and the tools are kept by themselves**, so that the second prompt of a session has them from there, though it is the first to say anything about an earlier one.
- **What changes the beginning costs that once as well**: `/model`, other instructions, another skill, `/new` and `/compact`, and the oldest prompts being left out.
- **`price` can have what it costs**: `price = claude-sonnet-5-6 2 10 2.5 0.1` is dollars for a million tokens in, out, written to the cache and read from it. With only the first two it goes by 1.25 times what goes in and a tenth of it, which is what most of their models cost, and too much for those that read for a twentieth.
- **`cache = off`** has nothing kept, for one prompt with one round and nothing after it, where it costs a quarter more.

### Keeping it for longer

**What is kept is read once more every four and a half minutes, with nothing to be answered**, which costs a twentieth of what sending it does and has the server keep it for another five. On Opus 5.6 that is two cents for 100,000 tokens, and to write them again is fifty.

- **While a command runs or a question waits for you**, up to where it has cost what writing it again would: some two hours, or one with a model that reads for a tenth.
- **For half an hour after a prompt**, `warm` in the config, with what the *next* prompt will begin with, and then it is let go. If you never come back that was twelve cents, and what it takes to write the last prompt's own part. Another prompt, `/model`, `/new`, `/compact` or leaving ends it at once.
- **It stops by itself when it is no use**: when one fails, when one had to write more than it read, and when the machine has slept past the five minutes.

`/stats` says how often that was, and what it cost, which is in the dollars on the bottom line too, and in no prompt's own.

**What a model thinks goes back to it**, encrypted, for as long as the tools that it asked for are run, and it is not shown. It is tied to all that was said before it, and their server refuses it anywhere else. So it is left out when the prompt is over, and when the oldest prompts are let go of in the middle of one.

`--protocol anthropic` is for something else that speaks it, and `--protocol openai` has the other one spoken to them too.

## Project instructions

**A file in the project root goes into the system prompt** (#492), as `CLAUDE.md` does for Claude Code. It is `AGENTS.md`, or `CLAUDE.md` when there is no `AGENTS.md`. The first is the name several harnesses have converged on, and the second is what this repository has, so juanaco pointed at jlib finds its rules without a copy. `instructions = NAME` names exactly one file instead, relative to `--root`, and can sit in a project's section; `instructions =`, empty, means none. Only the root is looked in: walking up to `/` and merging every file on the way is a policy about monorepos, and nothing here needs it yet.

**They go in the system turn, after jcode's own**, introduced as the project's and naming their file, so the reply format still comes first and "always answer in British English" is not read as a change to it. They are read again for every request, as the files are, so an edit to them applies to the next prompt. They are never part of the carried conversation, because the system turn is laid out fresh each time.

**They are costed after the files, and dropped whole when they do not fit.** Files win because a model without the file cannot edit it at all, while one without the instructions edits it without the house style. The earlier conversation is costed after both, so the order is: the format and the request, which are never dropped, then the files, then the instructions, then the conversation. A drop is said, in the transcript and in `/files`, as a file's is.

**That rule is not academic.** Instructions are written for models with far bigger contexts than these: jlib's own `CLAUDE.md` is 29,888 bytes, 10,675 tokens by `estimate_tokens`. That is more than the default budget of 8,192 by itself, and two thirds of a 16k one. So the opening notes say how big the instructions are against the budget, before the first prompt finds out:

```
-- the project's instructions from CLAUDE.md, about 10675 tokens of 16384, sent when the files leave room
```

**So jlib has an `AGENTS.md` too**, written for a 7B model: the conventions a reply has to follow and how to build and test, and nothing about how the agents here work. It is 1,972 bytes, and juanaco says so:

```
-- the project's instructions from AGENTS.md, about 705 tokens of 8192, sent when the files leave room
```

`CLAUDE.md` stays the long version, for agents with the context to read it.

## Skills

**A skill is instructions for one kind of task, in the context when that task comes up and not before** (#532). `AGENTS.md` goes with every request, so each thing added to it is paid for whether it is needed or not. Of a skill only the name and a line about it are always there.

**The format is Claude Code's**, so that one already written can be used as it is: a directory whose name is the skill's, and in it a `SKILL.md`.

```
---
description: For reviewing a change before it is committed
---
Read the whole diff first. Then, for $ARGUMENTS, ...
```

- **`/review the last two` loads one**, with what is typed after it in the place of `$ARGUMENTS`, or at the end when there is none. The transcript, Up and a resumed session have what was typed. `/skills` lists them, those that cannot be used with the reason, and Tab knows them. A command of the same name wins.
- **The model can ask for one**, by the tool `skill`, whose description has the name and `description` of each. They are cut to keep to a twentieth of the context. One with `disable-model-invocation: true` is only for the user. With no skills there is no tool.
- **It stays**, in the conversation, where what a tool reads is taken out when its prompt has ended. It goes when the oldest prompts do, or into the note that [a long conversation](#a-long-conversation) becomes. A resumed session has it as it was, and a new `/review` as the file is now.
- **One that does not fit is refused, with its size**, and not cut: half of some instructions are others. The user's may have half of the context, and the model's a quarter.

**They are looked for in this order, and the first of a name is the one:** `~/.local/lib/juanaco/skills`, then each `skill-dir`, then the project's `.claude/skills`. So a clone cannot put its own in the place of the user's. Claude Code's own, in `~/.claude/skills`, are not looked at unless `skill-dir = ~/.claude/skills` says so, since many are about tools that juanaco has not got. `skills = off` has none at all.

**A skill gives no leave.** A project's is text that came with a clone, as its `AGENTS.md` is, and nothing can check what it says. What holds is that all that comes of it goes through [the rules](#what-a-model-may-do) as if there were no skill. `allowed-tools` is not read, and a line that has Claude Code run a command as it loads the skill is given to the model as it stands. One that is a link to outside of the project is not used, or a clone could have a file of the user's sent. And an edit to anything in a project's `.claude/` is asked about, as one to `AGENTS.md` is, and closed to commands.

**What a skill has beside its `SKILL.md`** a model gets by the same tool, with `file`, and a script it can run as any other command. For that the user's directories of skills are open to commands for reading, as by `sandbox-read`, and not for writing. It is also why they are not in `~/.config`, which is closed to a model.

## How it is tested

Through the pty harness from #445 and a scripted OpenAI endpoint (`tests/scripted.hh`), with no model, no GGUF and no network: `app_juanaco_test`, 136 assertions at #450. What it asserts on is the **screen**, reconstructed from the byte stream by a minimal terminal model (`tests/vt.hh`), not the stream itself — the pad bug above passed a stream-matching test, because every answer was in the stream and none of it was on screen.

Every guard was broken and watched to fail. The findings that cost the most were in the test harness rather than the program, and are the reason the rules below exist:

- **A scripted endpoint has to answer the question it was asked.** It ignored the request's `stream` flag, answered a stream request with a whole reply, and the client rendered nothing; then it sent a stream with a `Content-Length`, which a reader may buffer whole, so the delays were invisible. It reads `stream` and `include_usage` from the request, sends chunked SSE as jicuna does, and answers `GET /v1/models` now.
- **`settle()` must wait.** It called one `select`, and a pty master hands back as little as one byte per read, so a 30-second poll spun through 300 iterations in 0.1 s. It failed six runs of six and passed the moment a `printf` was added — the printf being the only delay in the loop.
- **The screen model has to model what curses actually sends.** ncurses shortens a line in the middle with a delete-character sequence when that is cheaper than rewriting it, and `vt.hh` discarded it — so `... streaming 0s` turning into `... asking 0s` was reconstructed as `askeaming 0s`, which no terminal ever showed. It surfaced only when a sabotage changed the line's length, which means any assertion on a line whose length changes could have been failing, or passing, for the wrong reason. `vt.hh` handles `DCH`, `ICH` and `ECH` now.
- **An assertion that cannot fail is not one.** Two were caught before they ran: a request count compared against zero, true of any run at all, and an "Escape ends the attempt" check that could not fail without a build that made a second attempt the thing that would happen next.

The default edit format is `hunks`, the same as jcode's (#480), and it has been both before. It started as `hunks`. A real model then failed a one-line edit in it, because jcode's filename leniency was whole-only, and `whole` became the default as a workaround. #457 fixed that, and the measurement in `tools/edit-formats` then decided between them. With the build loop on, hunks were 9 of 10 correct in under two minutes a case. A whole-file attempt took six to ten minutes, and `/mode build on` multiplies that by its retries. `/mode whole` is a command away.

## What a working juanaco does not establish

**That the prefill wait is short.** It is reported now (#451), and still the dominant fact about how this feels. Measured on `Qwen2.5-Coder-7B-Instruct-Q4_K_M` over Metal, machine quiet and swap empty throughout:

| prompt | time to first token | decode after it |
| --- | --- | --- |
| 256 | 1.14 s | 20.1 tok/s |
| 1024 | 3.66 s | 16.7 tok/s |
| 2048 | 12.30 s | 13.4 tok/s |
| 4096 | 30.13 s | 9.6 tok/s |

Prefill is superlinear — doubling the prompt roughly triples the wait — and at 4096 tokens, an ordinary context for a harness that sends whole files, it is **about 93% of the total**: thirty seconds, then a 2.4 second reply.

- **Decode needs no attention at all.** At 9.6 to 20 tok/s, rendering a token at a time is free.
- **The thirty seconds are now thirty seconds of a number that moves**, from the server, because the prefill loop that already asked every 256 tokens whether anyone was still listening (#402) now says how far it has got too. That makes the wait legible, not shorter.

There is still no estimate, deliberately: prefill is superlinear and machine-dependent, so a number juanaco computed would be fabricated. What is shown is what jicuna counted.

**That replaying a conversation helps a small model in general.** Measured once, small: two dependent follow-ups against Qwen2.5-Coder-7B through jicuna, each with the conversation and with `/new` before it. "Do the same for product()", after "in sum(), skip negative numbers", and "now do that in average() too", after a rename in count(). With the conversation it did what was meant both times. Without it, it changed nothing in one case and made an unrelated change in the other. Two cases on small files is a direction, not a rate.

**That any endpoint but jicuna works.** juanaco can send a key since #497, which is what Anthropic's compatibility layer needs, and that layer documents streaming, `stream_options` and tools as supported. No test here can establish that it answers: `make check` has no key and no network. Rate limits, `context_length` and the usage chunk's shape remain jicuna's to promise and another server's to differ on.

**That a session means the same to another model.** It is restored with the model it had, and nothing stops `--model` choosing a different one, which is then handed a conversation it did not have. That has not been tried live.

**That two models can be resident at once.** jicuna lists every model it was given, and #278's admission half is unbuilt, so choosing a second one is answered by whatever a failed allocation looks like — on this machine, a load that succeeds and pages. juanaco's part is to say so rather than appear to hang: a refused request is a transcript line with the server's reason, and a slow one is a clock that keeps counting.

## Deliberately absent

No mouse beyond the wheel, no split panes, no syntax highlighting, no diff viewer beyond plain hunks, no MCP, no sub-agents. Each is where a terminal interface stops being a program and becomes a project.
