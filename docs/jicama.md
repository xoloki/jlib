# jicama

Mail, read in the terminal. It shows one thing at a time: the list of a folder, or a mail. `?` says what the keys do.

```sh
jicama joe@gmail.com
jicama
```

It reads mail, answers it, writes it, and puts it away. For a script there is [jmail](jmail.md), which is made of the same code.

## Signing in

An address at Gmail or iCloud is enough. For any other server, give a URL: `imaps://NAME@SERVER/`, or `imap://NAME@SERVER/?tls=starttls`.

The first time, jicama asks for a password. **Gmail and iCloud want one that is made for one program**, and not the one that you log in with: Gmail makes an [app password](https://support.google.com/mail/answer/185833?hl=en), and Apple an [app-specific password](https://support.apple.com/en-us/102654).

On macOS the password is kept in your Keychain, once the server has taken it. After that `jicama` is enough, or `jicama ACCOUNT` if there are several. Another build of jicama is another program to macOS, which asks you once whether it may have the password.

On Linux there is nowhere that is known here to be safe, so jicama asks each time, and has to be told which account.

| option | what it does |
| --- | --- |
| `--accounts` | list those that there is a password for |
| `--forget ACCOUNT` | have the password be gone |
| `--ask` | ask for the password, and do not keep it |
| `--plain` | no colours |
| `--no-mouse` | leave the mouse to the terminal, so that dragging selects |

## The list

The newest is on top, and a dot is before those that have not been read. The time is when the server got the mail, by your clock, and not what the mail says of itself.

**The bottom line has the address** of the mail that is chosen. The name in the list is whatever the sender likes to be called, "Your Bank" for one.

| key | what it does |
| --- | --- |
| Down, Up, `j`, `k`, Space, `b`, `g`, `G` | go through it. Going on past the last fetches more that are older |
| Enter | open the mail |
| `/` | the mails that have some words in them. The server does the looking |
| `o` | the folders |
| `c` | check for new mail. jicama does not do that by itself |
| `d` | to the trash |
| `a` | to the archive |
| `U` | bring back the last one that went to either, and then the one before it |
| `u` | mark as not read, or as read |
| `r`, `R` | answer who wrote it, or everybody that it was for |
| `m` | write a new one |
| Left | back, from what was looked for or from the folders |

## A mail

A mail that is HTML is shown as [jynx](jynx.md) shows a page, and most of the keys are the same.

| key | what it does |
| --- | --- |
| Tab, Shift-Tab | the next link, or the one before. The bottom line has where it goes, whatever its text says |
| Enter | open the link in jynx, which has the terminal until you leave it |
| `z` | open what is quoted, or close it. A long quotation is one line at first |
| `i` | show the picture that is chosen, if it came with the mail |
| `s`, `S` | save what is chosen of what came with it, or all of it, in `~/Downloads` |
| `t` | the plain text of a mail that came as both, and back |
| `v` | what the mail is made of, and back |
| `/`, `n`, `N` | look for words in it |
| `j`, `k` | the next mail, or the one before, as in the list. Down and Up go through this one |
| `d`, `a`, `U`, `u` | as in the list. After `d` and `a` the next mail is opened |
| `r`, `R`, `m` | as in the list |
| Left | back to the list |

**`v` shows the source**: all the headers, which is where to see what way a mail came, and then its parts as they were sent. What cannot be seen is there in bold by its number, `<U+202E>` say, so nothing is hidden in it. `/` looks for words there as well. Of a mail with much in it there are the first 8 MB.

What came with the mail is listed at its end. Tab goes to each, and `s` saves it. If there is only one, `s` is enough.

**Saving never replaces a file.** If there is one of that name, this one is `name (2).pdf`. What it is called was chosen by whoever sent it, so no directory is taken from that, it cannot be hidden, and what kind of file it is can be seen at its end. It is yours alone, and no program. On macOS it is marked as something that was downloaded, so that macOS looks at it, and asks, before it opens it. jicama itself opens nothing.

Escape stops whatever is being waited for. If the server has hung up in the meantime, which they do after some minutes, jicama calls it again by itself. So it does if the connection is gone without a word, as it is when the machine has slept: one that has been idle for ten seconds is asked first, and has three to answer.

## Writing

`r`, `R` and `m` open your `$EDITOR`, or `vi` if there is none. It has the mail as a text, with who it is for at the top, an empty line, and then what you write:

```
From: Joe <joe@example.com>
To: Ann <ann@example.com>
Cc:
Subject: Re: Lunch

On 27 Dec 2026 at 10:14, Ann wrote:
> At one?
```

You can add a `Bcc:`, and an `Attach:` with the name of a file, `~/` being your home. There may be several of either. What you are called is what you were called in the last mail that you sent.

**Nothing is sent by leaving the editor.** jicama shows the mail as it is going to be, with every address that it goes to, the address first and then whatever name is with it. If it answers a mail that wants its answers to go to another address than it came from, that is said too.

| key | what it does |
| --- | --- |
| `y` | send it |
| `e` | go back to it, in the editor |
| Left, Escape | put it aside. `r` on the same mail goes on with an answer, and `m` with a new one |

If you leave the editor without having changed anything, there is nothing to send.

**It is sent to everybody or to nobody.** If the server refuses one address, nobody has it, and the bottom line says which one it was. The mail is still there to be put right, with the reason at its top.

**If the server goes away in the last moment, nobody can know whether it was sent**, and jicama says just that. Look in what was sent, or ask, before you send it again.

A copy goes to the folder that the server says is for what was sent; Gmail puts one there by itself. The mail that you have answered is marked as answered. Who was in `Bcc:` is in that copy and in no other.

What you have put aside is nowhere but in jicama. `q` says so once, and leaves without it the second time.

For an account that is a URL, jicama cannot know where to send, so the URL has to say: `imaps://NAME@SERVER/?send=SERVER&from=ADDRESS`. That is over TLS, on port 465, or with `send=SERVER:587` with STARTTLS. The password is the one for reading.

## Whom it is from

Anybody can write any address in a mail. The server that a mail comes to looks into that, by SPF, DKIM and DMARC, and writes what it found in a header. jicama reads it:

| what the server found | what you see |
| --- | --- |
| it is from there | nothing |
| it is not | a warning above the mail, and another on the bottom line |
| the domain that was looked at is not the one that the mail shows | the same |
| it could not tell | a line below who it is from, with the domain that did send it, if the server found one |
| it says nothing, and at Gmail it always does | a line that says so |

**A warning is not always a forgery.** A mailing list that adds something to a mail, or somebody who forwards it, can break what the sender's server had signed.

**A line that it could not tell is not one either.** Many who write to you have somebody else send it, and say nothing of that to the server. Whether that is so is for you to judge, by who did send it: `Gmail could not confirm that this is from shop.example. It was sent by mailer.example.`

**That there is none says little.** What was looked at is the domain, and no more: `your-bank.example` may be anybody's. Read the address.

**jicama does not look into it again itself.** For that it would have to ask the sender's domain for its keys, which tells whoever has that domain that you have opened the mail.

Only the word of your own server counts, since a sender can put such a header in as well: that of Gmail, for an account there, and of iCloud, where nobody has tried it yet. For an account that is a URL, say what the server calls itself in that header, which `v` shows: `imaps://NAME@SERVER/?checks=mx.example.com`. Without that, jicama says nothing about it.

## Marking, and putting away

A mail that you open is marked as read on the server, so every other program that reads the same mail knows. Whoever sent it does not.

**Nothing is ever erased.** `d` moves a mail to the trash and `a` to the archive, whichever folders the server says are for that, whatever they are called. What is in the trash stays there until the server empties it, and `d` in the trash does nothing. At Gmail, what is archived is only in All Mail.

A change is on the screen at once, and on the server a moment later. If the server does not do it, the mail is back in the list and the bottom line says why. Nothing that you press stops a change that is on its way, and `q` waits for the last of them. If the connection breaks in the middle of one, jicama does not try it again, since it cannot know whether it was done: `c` shows what is there.

A server that cannot move one mail alone is not asked to. The old way of deleting takes away everything that any program has marked as deleted.

## What it is careful of

**A mail is taken apart in a box.** Anybody can send you one, and every byte of it is theirs. So the code that reads it, and that decodes a picture in it, runs in a process that can only compute: no files, no network, no other program (`sys::box`). Whoever takes that over can lie about that mail, and nothing else. What comes out is checked as if they had. Where there is no such box, jicama does not start.

**Nothing is fetched because a mail has it.** A picture that is on the web is a word in the text, and choosing it says where it is. So nobody learns that you have opened their mail, unless you follow a link.

**Nothing is kept on disk**, and there is no cache. What you write is in a file for as long as the editor has it, in a directory that nobody else can look into, and both are gone after that with whatever the editor has left there.

**Nothing in a mail gets into the answer but as text.** What it says is quoted, and neither its subject nor the name of who wrote it can be another address or another line at the top.

**Only over TLS**, with the server's certificate checked. There is no option to have it otherwise.

## What it does not do

It does not keep a draft on the server. There are no conversations, and no two panes. It has no OAuth, so it cannot read a personal Outlook account. Only the first 2 MB of the text of a mail are shown, and it says so.
