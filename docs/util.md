# Util

The layer between bytes and values. A socket hands you octets; something has to turn them into a date, a media type, a URL, a header set, a tree — and turn them back. That is all of this: 26,107 lines, the most of any library module.

A map. Every type named here is documented at its declaration, and where the two disagree the header is right.

- `jlib/util/abnf.hh` — the parsing engine, documented in [abnf.md](abnf.md)
- `jlib/util/http.hh` — `Request`, `Response`, `fields`, chunked bodies
- `jlib/util/jinja.hh` — a Jinja2 subset, for chat templates
- `jlib/util/xml.hh`, `json.hh`, `conf.hh` — tree formats
- `jlib/util/html.hh` — HTML pages, and parts of them, as trees
- `jlib/util/css.hh` — as much CSS as says which of a page is shown
- `jlib/util/page.hh` — a page as something to read, in lines or as Markdown
- `jlib/util/Headers.hh`, `encoded_word.hh`, `content_type.hh`, `MimeType.hh`
- `jlib/util/Date.hh`, `URL.hh`, `utf8.hh`, `Regex.hh`
- `jlib/util/util.hh` — string surgery, base64, and `util::file`
- `jlib/util/rfc*.hh` — grammar text, pasted from the RFCs

## The organising fact

**Almost everything here reads a grammar rather than walking a string.**

```mermaid
flowchart LR
    rfc["rfc3986.hh, rfc5322.hh, rfc9110.hh, rfc2047.hh ..."] --> comp["abnf::compile"]
    jin["jinja.hh: a grammar with no RFC behind it"] --> comp
    comp --> g["grammar"]
    g --> url["URL"]
    g --> http["http::Request"]
    g --> dt["Date"]
    g --> ct["content_type"]
    g --> ew["encoded_word"]
    g --> x["xml"]
    g --> cf["conf"]
```

Counting references to `abnf` against `find`/`substr` in each implementation, the split is stark:

| | grammar | hand |
| --- | --- | --- |
| `jinja` | 60 | 9 |
| `conf` | 18 | 2 |
| `URL` | 13 | 9 |
| `http` | 12 | 7 |
| `Date` | 12 | 8 |
| `content_type` | 7 | 10 |
| `encoded_word` | 6 | 5 |
| `xml` | 5 | 3 |

`Headers` was at the bottom of that table with 0 and 20, the one component that never made the move, and the five test files that it had were a reason to be suspicious rather than to leave it alone: four of them asserted next to nothing. It was written again for #606. It is by hand still, since what splits a header section is a line break, a space and a colon, and it is in neither column now: what a value *means* is for the parser of that kind of value, and `Headers` no longer has an opinion.

`html`, `css` and `page` are in neither column, because they are written out by hand and that is the right way to do it. [Its own section](#html-which-has-no-grammar-at-all) says why.

Three things parse nothing and belong to no column.

`json` is a facade over json-c, so the parsing is libjson-c's — the type `json_object` is forward-declared in the header and never spelled out.

`MimeType` shells out to `file(1) --mime-type`, which "prints the answer rather than a sentence about it, so nothing has to be parsed out", and answers `application/octet-stream` when `file` cannot say. It is the one thing here that depends on a program rather than a library.

`Regex` is a POSIX wrapper, and its header says plainly that jlib does not use it: both callers it ever had were matching things with published grammars, and both were wrong about them.

## jinja, and the grammar with nothing behind it

1,529 lines, and the exception that shows what the rule is worth.

Every other grammar here is pasted from a document, so a reader can check the header against the RFC line by line. **Jinja has no published grammar.** It is defined by its implementation, so `jinja.hh` was written from the language reference and from the templates that actually have to work — `jlib/ai/chat.cc` renders a model's chat template with it.

The header says so, in those terms, which is the honest version of a dependency you cannot verify. It is a subset: enough to render a chat template, not enough to run Jinja.

## html, which has no grammar at all

HTML is not defined by a grammar, or by an implementation either. The WHATWG's standard gives a state machine, 84 states with an instruction for every character in each, and then a second one that takes the tokens and says where in the tree each goes. `html.cc` and `html_tree.cc` are those machines, with the standard's names in the standard's order. What carries over from the pasted grammars is the habit: a reader can hold the two side by side, and a departure is marked `jlib:` where it is made.

**It cannot fail.** Every string is a document, and what the standard calls a parse error comes with the one permitted way to carry on. So there is no exception to catch, and the errors go to a callback if anybody asks. `xml` is the opposite on purpose: XML requires a bad document to be refused.

**It is checked against the suites the browsers use**, vendored unmodified. `util_html_tree_test` runs the tree construction tests of web-platform-tests, 1,963 pages chosen for being wrong in ways that matter, nearly all of them with scripting and without. `util_html_test` runs the tokenizer's from html5lib-tests: 7,042 cases, comparing tokens, errors and the position of each error. Four more are left out because they contain half a surrogate pair, which UTF-8 cannot write. Sixteen have a position in them that is wrong, and the test corrects those and counts them.

**A page can be made to be expensive**, and the standard leaves what to do about it to whoever implements it. Elements nest 512 deep, as in Chrome. An unclosed `<b>` is opened again in every paragraph after it, which is what the standard says, until the copies come to many times the size of the page. A document keeps its nodes in one flat list, so a million nested elements are not a million nested destructors, and `node::after()` walks a tree without calling itself.

[Which of it is shown](#css-five-properties-of-it) and [how it reads](#page-which-is-what-the-rest-is-for) are the next two things.

## css, five properties of it

`css.hh` answers one question about a page: which of it is shown, and how it breaks into lines. That takes `display`, `visibility`, `white-space` and `float`, and `list-style` as far as whether an item has a bullet, and every rule about anything else is read and thrown away. The list is short on purpose. With five properties the selectors, the cascade, `@media`, `@supports`, `@layer` and nesting can all be right, and none of them is a guess.

**CSS does have a published grammar, and it is a grammar of tokens.** By the time it says anything, `\64 iv` is already the word `div`, so there is nothing for `abnf`, which reads characters. The tokenizer is CSS Syntax 3's, checked against css-parsing-tests, and the grammar of selectors is pasted above the code that reads it.

**A browser is the suite for the rest.** Selectors and the cascade have no tests that run without one. So `tests/css-browser/generate.mjs` makes up pages and stylesheets, asks Chrome what each element comes to, and `util_css_test` has to agree: 677 selectors and 7,636 elements. The first line of `answers.json` says which Chrome.

**What it cannot work out, it shows.** `var()`, `@container` and an element waiting to be defined by a script are each taken the way that leaves text on the page. So is a stylesheet written to take all day to match: there is a limit, and what is not matched within it does not hide anything. A browser's own stylesheet, which is the HTML standard's and is pasted in as CSS, is matched apart from that limit, so a script is never shown as text.

## page, which is what the rest is for

`page::read()` takes a tree and its styles and gives a list of blocks: paragraphs, headings, code, tables, each knowing which list or quotation it is in. Two things are made of that list, because a page here has two readers. `lines()` folds it to a width for somebody at a terminal. `markdown()` is for a model, or to keep, and can be asked for a part at a time. It can also have a number in place of each address, `[text][12]`: on a page with many links they are half of what a model would be given.

**What comes out is text and nothing else.** A page is written by a stranger, and an escape character in one would be an instruction to the terminal it is printed in. So no control character gets out, however the page wrote it, and neither do the characters that change which way a line is read, or that are never drawn and can say something to a model that a person does not see. That is done in `read()`, once, so that nothing made from it can forget to.

**Code is kept to the byte**, and is not folded. A table is one if its cells are short and simple, and is otherwise taken for a page from the days when that was how one was laid out, and read cell by cell.

**It does not know where anything is**, but for two things. Blocks come one after another in the page's order. A box that floats, such as the facts beside an encyclopedia's article, is put beside the text that comes after it, if there is room to read both and nothing in the text is too wide. That is `lines()`: Markdown has no sides, and there the box comes first, as it does in the page. The other is that a few short things that CSS says are in a row go on one line, which is what makes a menu a line and not a page.

**It says which blocks are for getting about**, by the landmarks HTML has: `<nav>`, a page's own `<header>` and `<footer>`, and the roles that say the same. Nothing is left out or folded for it, since that is for whoever shows the page. jynx folds them.

**A form can be sent.** `content::fields` has every control of a page, those that are not shown among them, and which form each belongs to. The tree is asked for that and not the tags round it, since a form written into a table is closed before anything is in it. `submit()` says what sending one comes to, a URL and what goes with it, and leaves the sending to whoever has a network.

There is no suite for any of this, since there is no right answer. The test says what small pages come to, and for thousands of random ones that every word that went in comes out once and that no line is too wide. Whether a real page reads well is for somebody to look at.

## encoding, for pages from before UTF-8 won

Everything in this layer reads UTF-8 and says that converting to it is the caller's. `encoding.hh` is what a caller converts with. `of_page()` says what a page is in: by its byte order mark, by what it was sent as, by a `<meta>` in it, and if none of them says, UTF-8 if the bytes are that and Windows-1252 if not. `to_utf8()` converts, and never throws; a byte that means nothing comes out as U+FFFD.

**The names mean what browsers mean by them**, which is not what they say. A page that claims to be ISO-8859-1 is read as Windows-1252, because it is. The 228 names are the Encoding Standard's, in a table made by `encoding_labels.py`, and finding the `<meta>` is held to html5lib-tests. The converting is the system's `iconv`.

## image, three kinds of picture and no more

`image::decode()` reads PNG, JPEG and WebP and gives back pixels. It is for pictures out of pages, so it is for what a stranger has made, and a decoder is an old way into a program. The libraries that read everything have had holes in most of what they read. This reads the three that most pictures are in, in some three thousand lines with their tables and the DEFLATE that PNG is packed in, and what is none of them says which it is.

**It is held to the ones everybody uses.** PNG comes out as libpng has it, to the bit, for all of PngSuite, and JPEG within two parts in 255 of libjpeg. WebP is what libwebp has, to the bit, lossy ones as well: how colours are made as wide as the picture is not in any standard, and here it is as libwebp does it, since that is what a browser shows. `tests/image/generate.sh` makes the answers.

**A WebP that nobody would write is still one.** `tests/image/webp.py` writes them out of nothing but a number, with any mode, transform, code and header that RFC 6386 and RFC 9649 allow. It found two things that neither cwebp's files nor Google's own test files have in them, and that libwebp and the RFC do not have alike: a picture that says it is in segments and not what they are, and a block that is sent as noughts to its end.

**The Huffman tables of a lossless WebP are the thing to be careful of.** They are what CVE-2023-4863 was in. libwebp had them one after another in as much room as whole codes need, and found out that a code was not whole while it filled them. Here each has its own room, there is one level of them, and a code is looked at for being whole before there is a table.

**A picture says how large it is in a few bytes**, and it may be a lie. There is a most that it may have, 25 million pixels, checked before anything is set aside for them, and what is unpacked is never more than the size it said has room for. A progressive JPEG may go over itself a hundred times and no more.

**A JPEG or a WebP that ends too soon is shown as far as it goes**, as a browser would. Colour management is left out, animation but for the first picture, and the rare kinds of JPEG. Whoever does not trust a picture still does well to decode it in a process that can do nothing else, which is what jynx does.

## conf, and writing the grammar before the feature

`conf` reads nginx-shaped configuration, and exists because jhttpd's flags ran out of room — `--vhost NAME:ROOT:CERT:KEY` packs four fields into colons, `--protect PREFIX:REALM:FILE` packs three, and the two split in opposite directions because a path may contain a colon and a DNS name may not.

The second reason is the more interesting one: jhttpd eventually wants to read real nginx configuration, and writing the grammar now means that later work is *implementing directives* rather than writing a parser. The expensive half is done first, on purpose.

## Dates are three formats, not one

`Date` is 988 lines because mail and HTTP disagree and both are obliged to read what the other sends: RFC 5322 with its obsolete forms, the HTTP date, and ISO 8601 — plus a `date(1)`-style custom formatter with its own directive set. It is half migrated: twelve grammar references against eight hand-parse sites, which is the state of something converted where it was worth converting.

## Headers, folding, and encoded-words

A header set is not a map of strings. A field can repeat, a value can fold across lines, and anything non-ASCII arrives as an RFC 2047 encoded-word — `=?UTF-8?Q?...?=` — which `encoded_word.hh` decodes.

**A value is kept as it came, and decoding is asked for.** `h["Subject"]` is the raw value on one line, and `h.text("Subject")` is UTF-8 for somebody to read. It matters most for a `From`. `=?utf-8?Q?boss=40work.example=2C?= <evil@example.com>` is one address with a strange name. Decoded before it is parsed, it is two addresses and the first is boss@work.example, which is what this library said until #606. So addresses come from `net::mailbox::parse_header()`, or `Email::mailboxes()`, which parse first and decode the names after.

**What goes in cannot be two headers.** `set()` and `add()` refuse a line break, and `set_text()` encodes what somebody typed.

A field goes out with its name spelled and its lines broken as they came in.

## What `util.hh` is for now

The grab-bag, and it is smaller than it was. A 2.0 pass deleted `Timer` (dead, and its `get_diff` borrowed by negating rather than adding 10^6, so a 0.2 s interval measured 0.8), the `java.util.Properties`-shaped `load`/`store` pair, `excise`, `imaps` — which took a `const map&`, cast the const away, and `operator[]`'d it, inserting into the caller's map — and the camelCase half of `valueOf`/`string_value`, `intValue`/`int_value`, `doubleValue`/`double_value`.

What remains is string surgery with no better home: `tokenize`, `trim`, `slice`, the case-insensitive comparisons, `hex_value`, the `get<T>`/`set<T>` pair that memcpy fixed-width fields in and out of a `std::string`, and base64, base64url and quoted-printable.

And a `util::file` namespace that is not general at all. `size`, `mtime` and `getstat` are what they sound like, but `kill` and `keep` take a vector of byte offsets — even indices start a region, odd ones end it — and excise those regions from a file in place, or everything but them. That is mbox surgery: deleting a message from an mbox means cutting a byte range out of the middle of it, and `net/MFolder.cc` and `net/ASMBox.cc` are the callers. It reads as a general file utility and is nothing of the kind.

## Where the grammars live

`rfc3986.hh` (URI), `rfc5322.hh` (mail), `rfc9110.hh`/`rfc9112.hh` (HTTP semantics and messaging), `rfc2045.hh`/`rfc2047.hh` (MIME and encoded-words), and `jlib/net/rfc3501.hh` (IMAP) next door.

They are pasted, not transcribed, and every departure is marked `; jlib:` with the reason — because the whole value of pasting is that a reader can check one against the other. The departures are real and they are about ordered choice: `rfc3986`'s `dec-octet` is reversed, because as published the bare `DIGIT` alternative matches the `2` of `255` and wins.

That is a property of the engine, not of the grammar, and [abnf.md](abnf.md) is where it is argued.

## One rule worth carrying out of here

Where a format has a published grammar, read the grammar. The two places in the library that did not — `Email::get_received_ip` matching a dotted quad with `([[:digit:]]{1,3}\.){3}[[:digit:]]{1,3}`, and gtkmail matching an address with `[[:alnum:]]+@[[:alnum:].]+` — were both wrong, in the same way, for years. The first accepted `999.999.999.999` and found addresses inside timestamps; the second drops any domain with a hyphen in it.

`rfc3986.hh` had kept `IPv4address` in the grammar unreferenced, with a comment saying it was there "so that a caller holding a host can ask whether it is a dotted quad". The caller existed the whole time and was using a regex.
