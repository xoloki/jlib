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
| `>`, `<` | along, for code that is wider than the screen |
| `K` | forget all cookies, and so whoever you have logged in as |
| `?`, `q` | help, leave |

**Menus are folded.** A page's menus, its header and its footer are the same on every page of a site, and come before what you came to read. Each is one row, `▸ Header (5 links)`, until you choose it and press Enter. Looking for words does not look in what is folded.

**Back is where you were**, and asks the site for nothing. The last twenty pages either way are kept.

**The second page of a site is quicker than the first.** Its stylesheets are fetched six at a time, and kept in memory for ten minutes, so the next page has them already.

**Forms can be filled in.** Tab stops at a field as it does at a link, and Enter types into it on the bottom line, ticks it, chooses from it, or presses it. A form with one field to type in is sent by Enter, and any other by its button; the bottom line says where a button sends to, and says so if that is not encrypted. `s` goes straight to a page's search box, which is often in a header that is folded away.

A password is stars, and nothing typed into a page is kept to be brought back with Up. The answer to a form that was sent with POST is not asked for again, by `r` or by going back to it, since that would send it again.

**What a page has beside its text is beside it**, Wikipedia's box of facts say, in a terminal that is wide enough: about 80 columns, and more with the contents open. Tab goes through the links of the text and then those of the box.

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
| `--no-mouse` | leave the mouse to the terminal |

Without `https://` in front, a name is a file if there is one of that name, and otherwise a site. `localhost` gets `http://`.

**A page given to a model can speak to it.** What `--markdown` prints is a stranger's words, and "ignore your instructions" is text like any other. Control characters and those that are never drawn are taken out, so a model is told nothing that you could not see. What is there to be seen is for whoever gives it to the model to be careful of.

## When there is no page

**Some sites refuse.** A site that wants a browser answers with a page about that, and jynx does not print it as though it were the one you asked for. It says so on stderr and ends with 3. `--anyway` prints it, and so does `a` when reading. jynx does not pretend to be another browser and does not try to get past the check.

**Some pages are empty until a script runs.** jynx runs none, and says that this is what has happened. A development server's page is often one of these, and `ssh -L` to a real browser is still the answer to it.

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

**It need not tell anybody else that you are there.** jynx fetches a page and its stylesheets, and no pictures, no fonts, no scripts and no frames, which is where advertisements are. Stylesheets may be at another company, which is told of your address and nothing else. `--own-styles` has none of those: of forty well-known sites all but GitHub and Ars Technica looked the same, and those two showed a good deal that they meant to hide. `--no-styles` fetches the page alone.

**It may not read your files.** A link from a site to `file:///etc/passwd` is not followed. One from a file of yours to another is.

**It may not go on for ever.** A page stops at 16 MB, its stylesheets together at another 16 MB, forty of them and 20 seconds, and redirects at ten. A server that sends slowly but never quite stops is another matter: `--max-time N` is a limit on the whole, and there is none unless you say so. When reading, Escape ends it.

**One site may not use your login at another.** Cookies are kept in memory until jynx ends, and are never written down, so you are logged out by leaving, or by `K`. A cookie goes back only to whoever set it. A page's stylesheets neither send any nor leave any. A form on one site that is sent to another goes without your cookies there, unless that site has said that it wants them.

## What it does not do yet

Being logged in is not remembered from one time to the next. Forms cannot send files, and a button that is for a script does nothing. A box beside the text is as far as layout goes: a page in columns is read one column after another. There are no pictures; a picture's description is printed in its place.
