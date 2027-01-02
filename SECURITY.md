# Security

jlib and its programs read a good deal that strangers wrote: web pages, mail, requests, models and what those models say. If you find a way in which that does harm, thank you for telling us before you tell everybody.

## How to report something

**Use [Report a vulnerability](https://github.com/xoloki/jlib/security/advisories/new)**, which is also under the Security tab on GitHub. Only the maintainer sees what you write there. Please do not open an issue or a pull request for it, since those are public from the first minute.

If that does not work for you, open an issue that says only that you have something to report, and nothing about what it is.

What helps, as far as you know it:

- which program or which part of the library, and its version: each program says so with `--version`, and a build from source has a commit
- your system and processor
- what somebody needs in order to do it, and what they get
- how to see it happen: the file, the page, the request or the few lines of code

Please try it on your own machine, and not on a server that belongs to somebody else.

## What happens then

jlib is a small project, so there is no team on call, and no reward but our thanks.

- You get an answer, normally within a week, with whether we can see it too.
- It is mended in private, and you can look at the change if you like.
- The fix comes out as a new version, and with it an advisory that says what was wrong, who is affected and who found it. If you would rather not be named, say so.
- If we do not think that it is a vulnerability, we say why, and you are free to publish it.

If 90 days go by without a fix, publish it if you think that is right. We would be glad to hear of it first.

## Which versions get fixes

| version | |
| --- | --- |
| the latest 2.x | yes |
| `master` | yes, and first |
| an older 2.x | no: the fix is in the latest one |
| 1.x and older | no |

## What counts

These are to hold, and a way round one of them is a vulnerability:

- **Nothing that is read can take over the program that reads it**, or make it read or write memory that is not its own. That goes for all of them, and for a program of yours that uses the library.
- **Nobody can end a server, or have it hang, by what they send**: `jhttpd`, or one of yours that is made with `net::http::server`. Not `jicuna`, see below.
- **`jhttpd` serves what is under its root and no other file**, and what is protected only to who has the password.
- **A page in `jynx` or a mail in `jicama` or `jmail`** cannot read your files, write to your terminal as if it were the program, reach a machine on your own network from a public page, or have the cookies of another site.
- **`jicama` and `jmail` fetch nothing that a mail asks for**, and `jicama` says that a sender is confirmed only if your mail server did.
- **What `juanaco` and `jcode` run in the sandbox stays in it**, and what they are to ask you about, they ask. What the sandbox allows is in [docs/juanaco.md](docs/juanaco.md#where-a-build-runs). A model that does as a web page told it is a stranger.
- **TLS is checked**: the certificate, its name and its dates. Nothing goes on in the clear where that was not asked for.
- **Passwords, keys and cookies** do not get into a log, unless you turn on debugging, nor into a file that others can read, nor to another server than their own. That is not so for what you have juanaco lend to a program, see below.

A program on your own desk that only ends, or is slow, on a strange file is a bug, and an issue is the place for it. If you are not sure which it is, report it in private.

## What is known, and no secret

- **`jhttpd` has no limit for one address unless you set it.** Until then one that opens all the connections there are keeps everybody else out: `--max-per-address` and `--rate`, or a proxy in front, are for that.
- **`jicuna` asks nobody who they are.** Whoever can reach its port can use the model, and keep it busy or the machine short of memory. On 127.0.0.1, where it listens unless it is told otherwise, that is every program on the machine. A web page in your browser is refused, and one that gets through is a vulnerability.
- **`juanaco` has no sandbox where the system has none for it**, and then asks about each command. With `--no-sandbox` or `--bypass` you have turned it off.
- **On macOS a command in `juanaco`'s sandbox can see the environment of your other programs**, and the arguments of all of them: the system tells every program of yours, and the sandbox has no say in it. What juanaco and jcode were started with they hide themselves, and a command that only reads and gets at it from them is a vulnerability. One that writes, and a build, are given your environment, but for what is lent; while one of those runs, it can be seen there too.
- **`jmail raw` prints a mail as it came**, control characters and all. Send it to a file.
- **A model can be talked into things.** The sandbox and the questions are there for that, and not the model's good sense.
- **`jlib/crypt` is not constant-time from end to end**, and no outsider has audited it. [docs/crypt.md](docs/crypt.md) says what is and what is not.
- **What you have `juanaco` lend to a program is known to the model**, or is to be taken so. You decide that with `lend`, and with what the token may do. It is taken out of what the program says, which is against accidents and no more. What you did not lend is another matter, and counts.
- **Ubuntu's restriction of user namespaces** can be got round with `LD_PRELOAD` by way of juanaco's `bwrap` ([#694](https://github.com/xoloki/jlib/issues/694)), by somebody who can already run programs as you.

The tests, `tools/` and the demos are not meant for a stranger's input, and a bug in one of them is an ordinary one.
