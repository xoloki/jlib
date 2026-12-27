# jmail

Mail for a script: one command at a time, and what it says is plain text. It reads, and changes nothing. A mail program to sit in front of is to be `jicama` (#603), which is made of the same code.

```sh
jmail joe@gmail.com list
jmail joe@gmail.com read 4827313
jmail joe@gmail.com --last 5 search invoice
jmail show some-mail.eml
```

## Whose mail

An address at Gmail or iCloud is enough. For any other server, give a URL: `imaps://NAME@SERVER/`, or `imap://NAME@SERVER/?tls=starttls`.

**Gmail and iCloud want a password that is made for one program**, and not the one that you log in with. Both ask for two-factor authentication before they make one:

- Gmail calls it an [app password](https://support.google.com/mail/answer/185833?hl=en).
- Apple calls it an [app-specific password](https://support.apple.com/en-us/102654).

Changing the password of the account takes these away, and it is time to make another.

jmail asks for the password, or takes it from the first line of its input if that is no terminal. It is never an option, nor part of the URL, because anybody on the machine can read a command line. jmail does not keep it.

## Commands

| command | what it gives |
| --- | --- |
| `folders` | the names of the folders |
| `list` | the last mails in a folder, the newest at the end |
| `search WORDS` | the same, of those that have these words in them. The server does the looking |
| `read UID` | one mail, as text |
| `raw UID` | one mail, just as it came. **It is not made safe**, so send it to a file and not to a terminal |
| `show FILE` | a mail that is in a file, as `read` gives it. `-` is what comes in |

`list` and `search` have a line for each mail, with tabs between: its UID, `N` if it has not been read or `-` if it has, when the server got it, the address it is from, the name that goes with that, and the subject.

| option | what it does |
| --- | --- |
| `--folder NAME` | another folder than `INBOX` |
| `--last N` | how many `list` and `search` give, 20 if you do not say |
| `--html` | the HTML of a mail that came as both, as text. It is the plain one otherwise |
| `--width N` | how wide to make a mail that is HTML |

It ends with 0 if it did what was asked, 1 if it could not, and 2 if it was asked wrongly.

## What it is careful of

**A mail is taken apart in a box.** Anybody can send you one, and every byte of it is theirs. So the code that reads it runs in a process that can only compute: no files, no network, no other program (`sys::box`). Whoever takes that over can lie about that mail, and nothing else.

**Nothing is fetched because a mail has it**, neither pictures nor anything else, so nobody learns that you opened it. Nor is it marked as read on the server.

**Nothing in it reaches the terminal but text.** Control characters are taken out of everything, and so are those that turn text around, by which `exe.gpj` can be made to look like the name of a picture.

**The address is always there**, before the name, since the name is anything that the sender likes. A link has a number after it, and where it goes is at the end, whatever the text of it says.

**Only over TLS**, with the server's certificate checked. There is no option to have it otherwise.

## What it does not do

It does not send, and does not save what is attached to a mail, but says what there is. It has no OAuth, so it cannot read a personal Outlook account. The names of folders that are not in ASCII come as the server has them, in IMAP's own way of writing them.
