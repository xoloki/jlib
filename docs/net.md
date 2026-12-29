# The network code

The largest subsystem here — 17,600 lines — and the one where all three of the library's organising habits are visible at once, layered by age.

A map. Every type named here is documented at its declaration, and where the two disagree the header is right.

- `jlib/net/http.hh` — an HTTP client; `http_server.hh` has its own document
- `jlib/net/Imap4.hh`, `imap_response.hh`, `rfc3501.hh` — IMAP
- `jlib/net/compose.hh`, `smtp.hh` — making a mail, and sending it
- `jlib/net/authentication.hh` — what a server found of where a mail is from, RFC 8601
- `jlib/net/Pop3.hh` — POP3
- `jlib/net/address.hh`, `rfc5322.hh` — addresses
- `jlib/net/oauth.hh` — OAuth2 and XOAUTH2
- `jlib/net/Email.hh`, `jlib/util/Headers.hh` — one mail, and its headers
- `docs/abnf.md` — the grammars; `docs/jhttpd.md` — the server

## Three habits, and you can date the code by which one it uses

```mermaid
flowchart TB
    subgraph old["oldest: model an STL container"]
        mb["Email: begin, end, size_type"]
    end
    subgraph mid["older: everything is a streambuf"]
        ss["socketstream, proxystream, tlsstream"]
    end
    subgraph new["newest: paste the RFC's grammar in"]
        ad["address / rfc5322"]
        ir["imap_response / rfc3501"]
        hp["util::http / rfc9110"]
    end
    mb --> ss
    ad --> ss
    ir --> ss
    hp --> ss
```

**A mail is a container.** `Email` has `begin()`, `end()`, `iterator`, `size_type`, `reference` — the whole STL vocabulary — because a mail is a sequence of parts, and the library's first habit was to say so in the type system.

**A connection is a stream.** Every protocol client here talks over a `sys::socketstream`, and TLS and a CONNECT proxy are the same thing with a different buffer underneath. That is why an IMAP client works through a proxy without knowing it does.

**A message is a grammar.** The newest code reads RFC ABNF pasted verbatim — see `docs/abnf.md` — and this is where that habit pays most, because mail formats are exactly where hand-rolled parsing fails.

## Addresses, and the mistake the grammar prevents

`address.hh` is the clearest case for the whole approach. A parsed address gives you **a value and a source, and they are not the same string**:

```cpp
mailbox m = mailbox::parse("  joe . bloggs  @x.com (Joe)");

m.addr().local()   // "joe.bloggs"
m.addr().str()     // "joe.bloggs@x.com"
m.source()         // "  joe . bloggs  @x.com (Joe)"
```

The value is built from the productions that carry meaning; the source is what was typed. **RFC 5322 puts `[CFWS]` inside `atom` and `dot-atom`**, so the matched span of a local-part is full of the spaces and comments that are not part of it. Taking `substr()` of the span — the obvious thing — is wrong, and is most of what makes hand-rolled address parsing fail.

## IMAP, where ABNF runs out

`imap_response` reads RFC 3501's grammar, and IMAP is the protocol that justifies `abnf`'s lower layer existing at all:

    literal = "{" number "}" CRLF *CHAR8
            ; Number represents the number of CHAR8s

The constraint is in a **comment** because ABNF cannot express it, so `counted()` supplies it in combinators. See `docs/abnf.md`.

`resp-text-code` is enumerated rather than left opaque, which it was until recently — and while it was, callers took values out of it with character offsets. `Imap4` used `substr(7)` for `UNSEEN` and `substr(11)` for `CAPABILITY`, two numbers that had to agree silently with two string literals. The grammar reads them now (#371).

Ordering matters there in a way it does not in a CFG: `atom` matches every code name, so it comes last. Move it first and every enumerated code silently degrades to the fallback — no error, `code_number()` just returns zero forever.

## The HTTP client is narrow, and says so to stay that way

What an OAuth2 token exchange needs and nothing else: GET, POST, a form body, Content-Length and chunked responses, TLS, a CONNECT proxy. No cookies, no keep-alive, no content negotiation, no HTTP/2, no connection pool. A body may come packed with gzip if `options::gzip` says so, which it does not unless a caller asks: `max_body` is then for what comes and for what it unpacks to, so a few kilobytes cannot become a gigabyte.

That list is in the header so it stays true. **The way a narrow thing becomes a broad one is by nobody writing down that it was meant to be narrow** — and there was no existing caller pulling it wider, because the old `jlib::net::http` declared a `Request` and a `Response` that were never defined anywhere.

**Reading a response lives in `jlib::util::http`, not here**, and that split is structural rather than stylistic: `sys::basic_proxybuf` has to read the answer to a CONNECT, and `jlib::sys` may not include `jlib::net`. So the message layer sits below both.

## A page, which is more than a response

`web.hh` is what goes on top of that client to read a page: `web::read(url)` follows redirects, fetches the stylesheets, makes it UTF-8 and gives back what `util::page` makes of it. `jynx` is a front end to it, and a program that hands pages to a model would be another.

**The address is somebody else's.** A URL somebody types is one thing, and the ones it leads to are the page's idea. So two rules live here and not in each caller. Once something has come from a public address, a redirect or a stylesheet may not lead to one on this network. And `?proxy=`, which in the rest of `jlib::net` chooses a proxy, means nothing in a URL that a page can write.

**The check is on the address, at the moment of connecting.** `sys::address_check` is asked about each address a name resolves to, by the code about to connect to it. Looking the name up first and then connecting to the name would be two lookups, and whoever answers for the name may answer differently the second time. `web::options::allow` takes the same kind of check for callers with a rule of their own, and `sys::address::is_public()` is the one for a URL that came from a model.

**A page and its stylesheets come packed with gzip** where a site can do that. Over forty well-known sites that made 25.7 MB into 4.0. `options::most` is for them unpacked. A picture is never asked for packed, as what a stranger made is to be undone where pictures are decoded and nowhere else.

**`web::picture()` fetches one picture of a page**, and `web::read()` never does. The page says where its pictures are, in `content.pictures`. It is fetched as a stylesheet is, without cookies or a referrer, and a page from outside may not have one from inside. What comes back is bytes: nothing here decodes them. With `options::pictures`, a link straight to a PNG, a JPEG or a WebP is read as a page with that one picture in it, and its body is not: `http::options::reads` is asked when the head is here whether to have the rest.

**`web::send()` is for a form**, with POST. It is sent once: if the connection fails there is no telling whether it arrived. A redirect after it is followed with a GET, and one that says to send it all again is only believed if it is to the same site.

**Stylesheets are most of what a page is waited for**, and are fetched six at a time, which is what a browser does. What they say is in the order of the page whichever comes first. `options::sheets` is somewhere to keep them for the next page. `options::allow` and `options::outside` may be asked by several threads at once because of this.

**There are two ways to end it.** `options::overall` is for all of a page, where `timeout` is for each read, and begins again with every byte that a server cares to send. `options::cut` is for another thread to end it with, and is a `sys::cutoff`: given to whatever makes a connection, it can end all that were made with it, a handshake or a read inside TLS among them. Only looking up a name is beyond it.

**Cookies are kept only if there is somewhere to keep them.** `options::jar` is a `net::cookies`, in memory, and may be used by several threads; without one none are kept and none are sent. From one time to the next it has only the sites that `remember()` is asked for, and those by a `cookies::keeper`, which jynx has in the system's keychain (`sys::keychain`). What comes back from there is read by the same rules as what a site sends, as anybody may have put it there. It follows RFC 6265 and the draft that is to replace it, `SameSite` among the rest, which is why `options::from` says whose link or form a request is. A browser knows by a list of ten thousand names that `co.uk` is nobody's, and this has a guess at it, which `cookies.hh` says more about.

**A refusal is not a page.** Sites that want a browser send a page saying so, some of them with a 200. `page::refused` says that this happened and why, so that nobody reads a bot check as if it were the article. `page::scripts` says a page has next to nothing in it until its scripts run, which jlib does not do. What the page says of itself, `content.description`, is then put at the end of it.

## OAuth2, because mail now requires it

Gmail has wanted it since 2022 and Outlook.com has required it for personal accounts since September 2024. A client speaking only LOGIN and AUTH PLAIN cannot reach either.

`oauth.hh` has the refresh-token grant (RFC 6749 §6), XOAUTH2 to carry the access token to an IMAP server, and the authorization-code flow with PKCE to obtain the first refresh token — `authorize_url()`, `redirect_receiver`, `exchange()`, and `authorize()` tying them together.

**One caveat that is not a bug and cannot be fixed here**: neither Google nor Microsoft will issue a client id without the user registering an application first. This can be complete and still not work for somebody who has not done that.

## Sending: `compose` and `smtp`

`compose()` makes a mail out of what somebody has written, and `smtp` hands it to a server. Both are from 2.0. What was here before had been written in 1999, nothing used it, and no test had ever sent a mail.

**What a server says is read by a grammar, and what is refused is told apart from what nobody knows.** An answer may have several lines, and the old code took each for an answer of its own. `smtp::refused` has what the server said. `smtp::maybe_sent` is for when it goes away between the last byte of a mail and the answer to it: it may have the mail, and whoever is told that it was not sent sends it twice.

**All of them or nobody.** If one of those that a mail is for is refused, it is sent to none, and the error says which.

**A password goes only over TLS**, whatever a server offers. With `?tls=starttls` a server that does not offer to encrypt is an error, since that is also what somebody in the middle would have it say.

**Dot-stuffing is a character scan and not a production** (RFC 5321 §4.5.2): it is a transport escape, not a sentence in a language. `on_the_wire()` does it, and makes every line end a CR LF, a CR that is alone as well. A server that thinks otherwise of one than the next server does can be made to see two mails in one.

`compose()` writes only ASCII, in lines that any server takes. A name that is not ASCII is encoded as a whole, because in `Hans, Müller` a comma that is left bare ends one address and begins another. The Message-IDs of a mail that is answered are a stranger's, and what is not one is left out.

## One generation left

The protocol layer is 51–65% comment and carries its reasoning: `http`, `Imap4`, `imap_response`, `address`, `oauth`, `Pop3`, `net`.

There was a second generation until 2.0: `MailBox`, `MailFolder`, `MBox` and what was made of them, from 1999, with asynchronous ones on top. They went when nothing used them any more. They named a mail by its number, which moves when another program deletes one, and one mail in a mailbox file could be made to look like two. What `jmail` does it does by UID, in `jlib/apps/mail/account`.

## What it is not

No SMTP *server*, no IMAP server, no NNTP, no FTP. No mail queue or retry — sending is synchronous and a failure is an exception.

No S/MIME or PGP in this layer; `jlib/crypt` exists and nothing here calls it.

