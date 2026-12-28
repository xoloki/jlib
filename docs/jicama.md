# jicama

Mail, read in the terminal. It shows one thing at a time: the list of a folder, or a mail. `?` says what the keys do.

```sh
jicama joe@gmail.com
jicama
```

It reads mail, marks it, and puts it away. Writing it is what comes next (#603). For a script there is [jmail](jmail.md), which is made of the same code.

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
| Down, Up, Space, `b`, `g`, `G` | go through it. Going on past the last fetches more that are older |
| Enter | open the mail |
| `/` | the mails that have some words in them. The server does the looking |
| `o` | the folders |
| `c` | check for new mail. jicama does not do that by itself |
| `d` | to the trash |
| `a` | to the archive |
| `U` | bring back the last one that went to either, and then the one before it |
| `u` | mark as not read, or as read |
| Left | back, from what was looked for or from the folders |

## A mail

A mail that is HTML is shown as [jynx](jynx.md) shows a page, and most of the keys are the same.

| key | what it does |
| --- | --- |
| Tab, Shift-Tab | the next link, or the one before. The bottom line has where it goes, whatever its text says |
| Enter | open the link in jynx, which has the terminal until you leave it |
| `z` | open what is quoted, or close it. A long quotation is one line at first |
| `i` | show the picture that is chosen, if it came with the mail |
| `t` | the plain text of a mail that came as both, and back |
| `/`, `n`, `N` | look for words in it |
| `J`, `K` | the next mail in the list, or the one before |
| `d`, `a`, `U`, `u` | as in the list. After `d` and `a` the next mail is opened |
| Left | back to the list |

What came with the mail is listed at its end. jicama cannot save it yet; `jmail ACCOUNT raw UID` has all of a mail.

Escape stops whatever is being waited for. If the server has hung up in the meantime, which they do after some minutes, jicama calls it again by itself.

## Marking, and putting away

A mail that you open is marked as read on the server, so every other program that reads the same mail knows. Whoever sent it does not.

**Nothing is ever erased.** `d` moves a mail to the trash and `a` to the archive, whichever folders the server says are for that, whatever they are called. What is in the trash stays there until the server empties it, and `d` in the trash does nothing. At Gmail, what is archived is only in All Mail.

A change is on the screen at once, and on the server a moment later. If the server does not do it, the mail is back in the list and the bottom line says why. Nothing that you press stops a change that is on its way, and `q` waits for the last of them. If the connection breaks in the middle of one, jicama does not try it again, since it cannot know whether it was done: `c` shows what is there.

A server that cannot move one mail alone is not asked to. The old way of deleting takes away everything that any program has marked as deleted.

## What it is careful of

**A mail is taken apart in a box.** Anybody can send you one, and every byte of it is theirs. So the code that reads it, and that decodes a picture in it, runs in a process that can only compute: no files, no network, no other program (`sys::box`). Whoever takes that over can lie about that mail, and nothing else. What comes out is checked as if they had. Where there is no such box, jicama does not start.

**Nothing is fetched because a mail has it.** A picture that is on the web is a word in the text, and choosing it says where it is. So nobody learns that you have opened their mail, unless you follow a link.

**Nothing is kept on disk**, and there is no cache.

**Only over TLS**, with the server's certificate checked. There is no option to have it otherwise.

## What it does not do

It does not send, and does not save what came with a mail. There are no conversations, and no two panes. It has no OAuth, so it cannot read a personal Outlook account. Only the first 2 MB of the text of a mail are shown, and it says so.
