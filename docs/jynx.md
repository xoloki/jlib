# jynx

`jynx` is a web browser for the terminal. It also prints a page as text.

```sh
jynx en.wikipedia.org/wiki/Lynx_(web_browser)
jynx --dump --main https://docs.python.org/3/library/re.html
jynx --markdown news.ycombinator.com
curl -s https://example.com/ | jynx -
```

On a terminal it is something to read in. If what it writes is going into a file or a pipe, or it is given `--dump`, `--markdown` or `--links`, it prints one page and is done.

## Reading

The title is at the top, and the bottom line says where the page is from, or where the link that is chosen goes.

| key | |
| --- | --- |
| space, `b` | a screen on, a screen back; PgDn and PgUp as well |
| Down, Up | a line; `j` and `k` as well |
| `g`, `G` | the top, the end |
| Tab, Shift-Tab | the next link, the one before |
| Enter, or a click | follow it |
| Left, Right | back, forward |
| `o`, `e` | a new address, or this one to change |
| `r` | fetch the page again, and its stylesheets |
| Escape | stop fetching one |
| `/`, `n`, `N` | look for some words, the next, the one before |
| `s` | search the site, if the page has a search box |
| `c` | the contents: the page's headings, beside it if there is room |
| `z` | open all the menus, or close them |
| `i` | show the picture that is chosen, or put it away |
| `>`, `<` | along, for code that is wider than the screen |
| `v` | what the page is made of, and back |
| `O` | open this page in the browser that this machine has |
| `L` | stay logged in to this site the next time as well, or do not any more |
| `K` | forget all cookies, and so whoever you have logged in as |
| `?`, `q` | help, leave |

**Menus are folded.** A page's menus, its header and its footer are the same on every page of a site, and come before what you came to read. Each is one row, `▸ Header (5 links)`, until you choose it and press Enter. Looking for words does not look in what is folded.

**Back is where you were**, and asks the site for nothing. The last twenty pages either way are kept.

**The second page of a site is quicker than the first.** Its stylesheets are fetched six at a time, and kept in memory for ten minutes, so the next page has them already.

**Forms can be filled in.** Tab stops at a field as it does at a link, and Enter types into it on the bottom line, ticks it, chooses from it, or presses it. A form with one field to type in is sent by Enter, and any other by its button; the bottom line says where a button sends to, and says so if that is not encrypted. `s` goes straight to a page's search box, which is often in a header that is folded away.

A password is stars, and nothing typed into a page is kept to be brought back with Up. The answer to a form that was sent with POST is not asked for again, by `r` or by going back to it, since that would send it again.

**`O` is for a page that jynx cannot show**, one that is made by its scripts for one. It opens it in the browser that your machine has, by `open` on macOS and `xdg-open` on Linux. That one runs scripts and fetches everything, and it does not know who you are logged in as here. Only a page of the web goes there: not a file, and not the answer to a form.

**`v` shows the source**, as it came and before anything was made of it, and asks the site for nothing. `/` looks for words in it. Lines are folded to the window. What cannot be seen, or would do something to a terminal, is there in bold by its number: `<U+202E>` turns around the text that comes after it, say. Of a very long page there are the first 8 MB.

**What a page has beside its text is beside it**, Wikipedia's box of facts say, in a terminal that is wide enough: about 80 columns, and more with the contents open. Tab goes through the links of the text and then those of the box.

**Pictures are shown one at a time, when you ask.** Where a page has one there is what the page says of it, or `[picture]`, and Tab stops there. The bottom line says which site it would come from, and ANOTHER SITE if that is not the one you are reading. Enter fetches it and opens it below, and Enter again puts it away. If it is a link as well, Enter follows the link and `i` shows the picture. It is drawn in half blocks, two pixels to a letter, so a wider window and a smaller font show more of it. Colours are exact if the terminal sets `COLORTERM` to `truecolor`, the nearest of 256 if it has those, and otherwise it is drawn in letters by how light it is.

**A link to a picture leads to a page with that in it**, which says how large it is. News sites link the pictures in an article to the whole photograph, and it is not fetched until you press Enter once more.

PNG, JPEG and WebP can be shown, up to 64 MB and 120 million pixels, which is more than most cameras make. Of a WebP that moves there is the first picture. GIF, SVG and AVIF cannot be shown, and jynx says which it was.

The wheel scrolls. To select text, hold Shift, or Option on a Mac, or start it with `--no-mouse`.

## Why not lynx

lynx reads HTML from before HTML5 and has no CSS. Most of what a page of today has in it is hidden by a stylesheet until somebody opens a menu, so lynx shows all of the menus. jynx parses a page the way a browser does and asks the page's own stylesheets what is shown.

## Printing a page

With `--dump` on a terminal there is bold and underlining, and links can be clicked if the terminal knows how. Into a file or a pipe it is plain text, and `--plain` or `NO_COLOR` asks for that on a terminal too.

| option | what it does |
| --- | --- |
| `--main` | only the main part of the page, if it says which that is, and not the menus in it |
| `--dump` | print it, even on a terminal |
| `--markdown` | print Markdown, which is what to give a model |
| `--links` | print it, number the links, and list where they go at the end. With `--markdown` as well, as Markdown has it: `[text][12]` |
| `--width N` | columns to print; otherwise the terminal's, up to 100, or 80 |
| `--no-styles` | do not fetch stylesheets: faster, and shows things the page hides |
| `--dark` | say that the screen is dark, for a page that asks |
| `--lang LANGS` | which languages to ask for, as in `"de, en;q=0.5"` |
| `--own-styles` | only stylesheets from the site itself |
| `--https-only` | nothing over plain http, even if a page redirects there |
| `--public-only` | nothing on this machine or this network |
| `--timeout N` | seconds for a connection and for each read; 20 |
| `--max-time N` | seconds for all of a page; otherwise as long as it takes |
| `--no-cookies` | keep none |
| `--no-logins` | be nobody, also where `L` has said to stay logged in |
| `--logins` | list the sites that are remembered |
| `--forget SITE` | remember one no longer |
| `--no-mouse` | leave the mouse to the terminal |

Without `https://` in front, a name is a file if there is one of that name, and otherwise a site. `localhost` gets `http://`.

**A page given to a model can speak to it.** What `--markdown` prints is a stranger's words, and "ignore your instructions" is text like any other. Control characters and those that are never drawn are taken out, so a model is told nothing that you could not see. What is there to be seen is for whoever gives it to the model to be careful of.

## Staying logged in

Log in to a site and press `L`, and jynx asks whether to stay logged in to it. If you say yes, you still are the next time. `L` again forgets it, and `--logins` lists what there is.

**A login is a cookie, and whoever has a copy of it is in**, without your password or a second factor. So jynx is careful of where it goes:

- **Only the sites that you name, one at a time.** Nothing else is kept from one time to the next. Your password never is.
- **In your macOS Keychain, and never in a file.** Where there is no such place, which is so on Linux for now, jynx keeps none, and there is no option to have it anyway.
- **It is taken out when you go to that site**, and not before.
- **It goes over https and nothing else**, whatever the site says of it, until the site says that it ends, or until you have not been there for thirty days. If you log out at the site it is gone from the Keychain too.
- **What is printed is never logged in.** `--dump`, `--markdown` and a pipe get the page as anybody has it, so a script or a model cannot be handed your account by mistake.

**After an upgrade macOS asks you once for each site** whether jynx may have what is in the Keychain, since it is another program as far as macOS can tell. It asks for "jynx: " and the name of the site. If it asks when you have not just gone to that site, say no.

**What this does not do.** A program that runs as you and means harm can ask macOS for a login and hope that you say yes, can look into jynx while it runs, and can see which sites are remembered, though not more than their names. It can also put something else in the place of a login, which jynx takes for no more than a site's own word. So this is for a forum or the news, and not for your bank or your mail.

## When there is no page

**Some sites refuse.** A site that wants a browser answers with a page about that, and jynx does not print it as though it were the one you asked for. It says so on stderr and ends with 3. `--anyway` prints it, and so does `a` when reading. jynx does not pretend to be another browser and does not try to get past the check.

**Some pages are empty until a script runs.** jynx runs none, and says that this is what has happened. Most such pages have a sentence about themselves for search engines, and jynx shows that: for a video or a bug report it is the beginning of its text. A development server's page is often one of these, and `ssh -L` to a real browser is still the answer to it.

Of forty well-known sites tried in December 2026, thirty-two could be read, four refused, three had next to nothing in them without scripts, and one, Bluesky, had part of a page.

| exit status, when printing | |
| --- | --- |
| 0 | a page |
| 1 | no page: no such host, no answer, or not something to read |
| 2 | the command line made no sense |
| 3 | the site refused |
| 4 | a page, but an error's: a 404, say |

## What a page may not do

**It may not talk to the terminal.** A page can contain an escape character, and a terminal does what those say. None gets through, nor any other control character.

**It may not send jynx somewhere private.** A page from the internet can name `http://192.168.1.1/` as its stylesheet, or redirect there. Once something has come from a public address, jynx connects only to public ones. The check is on the address and not the name, so a name that resolves to a private address is no way round it. A page on your own machine may lead anywhere.

**It need not tell anybody else that you are there.** jynx fetches a page and its stylesheets, and no fonts, no scripts and no frames, which is where advertisements are. It fetches no picture either until you ask for that one, and then sends no cookies and does not say which page it is on. Stylesheets may be at another company, which is told of your address and nothing else. `--own-styles` has none of those: of forty well-known sites all but GitHub and Ars Technica looked the same, and those two showed a good deal that they meant to hide. `--no-styles` fetches the page alone.

**It may not read your files.** A link from a site to `file:///etc/passwd` is not followed. One from a file of yours to another is.

**It may not go on for ever.** A page stops at 16 MB, counted once it is unpacked, as a site may send it with gzip and a few kilobytes can be made to say a gigabyte. Its stylesheets stop at another 16 MB together, forty of them and 20 seconds, and redirects at ten. A server that sends slowly but never quite stops is another matter: `--max-time N` is a limit on the whole, and there is none unless you say so. When reading, Escape ends it.

**A picture may not take jynx over.** Decoding pictures is an old way into a browser, and an advertisement is a picture from somebody you have never heard of. jynx decodes each in a process of its own that can only compute: it has no files, no network, no terminal and no other programs, and it ends when the picture is done. What it sends back is checked for size and is only ever used as colours. Where the system has no way to confine a process like that, jynx shows no pictures, and there is no option to have them anyway.

**One site may not use your login at another.** Cookies are kept in memory until jynx ends, so you are logged out by leaving, or by `K`, but for a site that you have asked it to remember. A cookie goes back only to whoever set it. A page's stylesheets neither send any nor leave any. A form on one site that is sent to another goes without your cookies there, unless that site has said that it wants them.

## What it does not do yet

A login that needs a script cannot be made, and none is remembered on Linux. Forms cannot send files, and a button that is for a script does nothing. A box beside the text is as far as layout goes: a page in columns is read one column after another. Pictures that are a page's background are not shown, and printing a page prints what it says of its pictures and not the pictures.
