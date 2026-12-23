# jynx

`jynx` prints a web page as text.

```sh
jynx en.wikipedia.org/wiki/Lynx_(web_browser)
jynx --main --markdown https://docs.python.org/3/library/re.html
jynx --links news.ycombinator.com
curl -s https://example.com/ | jynx -
```

It is the beginning of a browser for the terminal ([#398](https://github.com/xoloki/jlib/issues/398)). For now it prints one page and is done: there is nothing to steer yet.

## Why not lynx

lynx reads HTML from before HTML5 and has no CSS. Most of what a page of today has in it is hidden by a stylesheet until somebody opens a menu, so lynx shows all of the menus. jynx parses a page the way a browser does and asks the page's own stylesheets what is shown.

## What it prints

On a terminal there is bold and underlining, and links can be clicked if the terminal knows how. Into a file or a pipe it is plain text, and `--plain` or `NO_COLOR` asks for that on a terminal too.

| option | what it does |
| --- | --- |
| `--main` | only the main part of the page, if it says which that is |
| `--markdown` | Markdown instead, which is what to give a model |
| `--links` | number the links, and list where they go at the end |
| `--width N` | columns; otherwise the terminal's, up to 100, or 80 |
| `--no-styles` | do not fetch stylesheets: faster, and shows things the page hides |
| `--lang LANGS` | which languages to ask for, as in `"de, en;q=0.5"` |
| `--https-only` | nothing over plain http, even if a page redirects there |
| `--public-only` | nothing on this machine or this network |
| `--timeout N` | seconds for a connection and for each read; 20 |

Without `https://` in front, a name is a file if there is one of that name, and otherwise a site. `localhost` gets `http://`.

## When there is no page

**Some sites refuse.** A site that wants a browser answers with a page about that, and jynx does not print it as though it were the one you asked for. It says so on stderr and ends with 3. `--anyway` prints it. jynx does not pretend to be another browser and does not try to get past the check.

**Some pages are empty until a script runs.** jynx runs none, and says that this is what has happened. A development server's page is often one of these, and `ssh -L` to a real browser is still the answer to it.

Of forty well-known sites tried in December 2026, thirty-two could be read, four refused, three had next to nothing in them without scripts, and one, Bluesky, had part of a page.

| exit status | |
| --- | --- |
| 0 | a page |
| 1 | no page: no such host, no answer, or not something to read |
| 2 | the command line made no sense |
| 3 | the site refused |
| 4 | a page, but an error's: a 404, say |

## What a page may not do

**It may not talk to the terminal.** A page can contain an escape character, and a terminal does what those say. None gets through, nor any other control character.

**It may not send jynx somewhere private.** A page from the internet can name `http://192.168.1.1/` as its stylesheet, or redirect there. Once something has come from a public address, jynx connects only to public ones. The check is on the address and not the name, so a name that resolves to a private address is no way round it. A page on your own machine may lead anywhere.

**It may not go on for ever.** A page stops at 16 MB, its stylesheets together at another 16 MB, forty of them and 20 seconds, and redirects at ten. A server that sends slowly but never quite stops is the exception: there is no limit on the whole.

## What it does not do yet

There are no cookies, so a site that needs them does not work. There are no pictures; a picture's description is printed in its place. Stylesheets are fetched one after another, which on a page with forty takes a few seconds, and `--no-styles` is the way round that.
