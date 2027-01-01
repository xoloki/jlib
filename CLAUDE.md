# jlib

A personal C++ utility library by Joey Yandle, begun ~1999-2000 and worked on
sporadically ever since (CVS → SourceForge → git import in 2011). Apache-2.0
since 2026, GPL v2+ before that. Version 2.0.0; installs headers under
`$(includedir)/jlib-$(JLIB_RELEASE)/jlib/<module>` and ships a
`jlib-2.0.pc` pkg-config file. The 2.0 bump is the licence change, C++20
becoming mandatory and libsigc++ leaving the public headers -- three real
breaks -- and it carried `libj_so_version` to 7:0:0, which had read 6:6:1
since the 2011 CVS import and through all of them.

The name of the game is "STL-compatible C++ utility classes": most of the library
either models an STL container/iterator concept or plugs into `std::streambuf` /
`std::iostream`. Everything lives in `namespace jlib::<module>`.

## Layout

Each subdirectory of `jlib/` is one automake-built libtool library named
`libj<module>.la`. `jlib/apps/` holds the executables, `tests/` the test programs.
An app is one file there; `jlib/apps/harness/` is what `jcode` and `juanaco` share
and are made of, `jlib/apps/browser/` what `jynx` is, and `jlib/apps/mail/` what
`jmail` and `jicama` are, built by the same `Makefile.am`. `harness/terminal` is the keys and the wheel, for
`juanaco`, `jynx` and `jicama`.

| Dir | Library | What it is |
| --- | --- | --- |
| `jlib/sys` | `libjsys` | The foundation. iostream-based wrappers over OS facilities: `socketstream`, `sslstream`/`tlsstream`, `proxystream`, `sslproxystream`, `tfstream` (temp file), and the accepting end jlib did without for twenty-six years: `listener` (bind/listen/accept, and who connected), `tls_context` (a refcounted `SSL_CTX`, so a server reads its certificate once rather than per connection), and `server` — accept, optionally secure, hand each connection to a handler as a `socketstream&`, dispatching through a `job_queue` so that serial and threaded are one code path and a number. `basic_tlsbuf` answers a handshake as well as starting one, so `sslstream` works in both directions. Sockets resolve with `getaddrinfo` (so IPv6 works and two threads no longer share `gethostbyname`'s static buffer), take a connect deadline, and can bound a read; `basic_socketbuf` adopts an accepted descriptor with the `sys::adopt` tag. `run(argv, out, err)` executes a program with no shell involved — there is nothing here that hands a line to `/bin/sh`, and there is not to be. `box::run(name, input, limits)` does a piece of work on a stranger's bytes in a process that can only compute -- the program itself, started again and confined by the operating system before it reads any of them -- and `box::serve()` has to be the first line of `main` for it; where there is no box it throws `box::unavailable` rather than do it outside of one. `keychain` is secrets in the system's keeping, macOS's Keychain and nothing elsewhere: never a file instead. `password(prompt)` asks for one, with the echo off before the prompt is there. Plus `Servent` (a threaded worker with a command queue, which blocks on its command pipe unless a caller registered a condition or connected `cycle`, the only reason to want a tick), `sync<T>` (mutex-wrapped value) and the `job_queue` built on one — post a functor, and either a pool thread runs it or, with no pool, the thread that posted it does, `ringbuffer<T>` (lock-free, one producer and one consumer, written for the audio callback), `pipe`, `joystick`, `Object` (a polymorphic base), `signal<R(Args...)>`. **And since 2026 an async half**: `reactor` is the multiplexer jlib spent twenty-six years without -- kqueue, epoll or poll behind one interface, selected by `JLIB_SYS_REACTOR` *per construction* so one `make check` exercises every backend the build has. Level-triggered is a contract rather than a default, so `basic_socketbuf::underflow` -- which reads once into a fixed buffer and cannot accumulate -- sits on top unchanged. On it: `task<T>` (lazy, with symmetric transfer, because resuming the waiter directly grows the real stack a frame per await), `until_ready`/`readable`/`writable`, `cancel_token` (which **ends** a wait rather than marking it, and a default one costs nothing and refuses `request()` rather than silently doing nothing), `deadline`, and `run_until_complete` -- the escape hatch that keeps a synchronous caller synchronous, which is why none of this coloured `jmail`. `async_reader`/`async_writer` are the buffer a framing function reads from, with `async_tls` the TLS implementation: it owns an `SSL` rather than inheriting a streambuf, because a TLS connection has **two** readiness questions -- is the socket ready, and does the SSL already hold decrypted plaintext -- and trying `SSL_read` *first* collapses both into its return value. `server` takes either kind of handler; with an async one a connection is a coroutine on the reactor rather than a thread, and `max_connections` bounds it by disarming the listener's registration. `relay<T>` is the third tier and the one with a name for it: a reactor for I/O, a `job_queue` for handling requests, and -- for anything that drives a *long* external action -- a thread of its own reporting back through a pipe the reactor can wait on. |
| `jlib/util` | `libjutil` | Two halves. The **parsing** half is the 2026 work: `abnf.hh` is a parser-combinator core with an RFC 5234 text front end on top (`compile()` reads an RFC's grammar as it stands), and the grammars themselves are pasted into headers — `rfc5322.hh` (3.2 lexical tokens, 3.3 date-time), `rfc2045.hh`, `rfc2047.hh`, `rfc3986.hh`, and `rfc9110.hh`/`rfc9112.hh` (HTTP, pasted whole) — with `content_type`, `encoded_word`, `URL`, `Date`, `xml` and `http` reading them. `html` is the exception, because HTML has no grammar: it is the WHATWG's two state machines, `html.cc` the tokenizer and `html_tree.cc` tree construction, with the standard's names, held to html5lib-tests (`tests/html5lib`) and web-platform-tests (`tests/wpt`). `html::parse()` gives a tree for any input and never throws; `css` is as much CSS as says which text a page shows (`display`, `visibility`, `white-space`, `list-style`, `float`), held to css-parsing-tests and to recorded answers from Chrome (`tests/css-browser`); and `page` makes a page into something to read, `lines()` of a width for a terminal or `markdown()` for a model, with every control character out of it (#398). `encoding` finds what a page is written in and makes it UTF-8, through iconv. `image` decodes PNG, JPEG and WebP, for pictures out of pages, held to libpng, libjpeg and libwebp (`tests/image`); `inflate` is RFC 1950, 1951 and 1952. Every framing function has a suspending twin -- `read_head`, `read_request_head`, `read_response_head` and `read_body` -- and every *parser* is untouched, because the two halves were already separate. `http.hh` is the HTTP *message* layer — a request or a status line, a field section, and how the body after them is framed — and it lives here rather than in `net` because `sys/proxystream.hh` reads the answer to CONNECT with it and `sys` may not include `net`. The **grab bag** is the rest: `util.hh` (tokenize, trim, chop, base64/qp/URI codecs, byte `get`/`set`), `Headers` (a mail's header section: a value is as it came until `text()` or an address parser is asked, #606), `MimeType`, `Timer`, `json.hh` (a facade over json-c). |
| `jlib/crypt` | `libjcrypt`, `libjgpg` | `gpg.hh`, which is a library of its own, `libjgpg`, so that nobody else loads GPGME, wraps it (OpenPGP encrypt/sign/verify) -- and `verified()` is the one function to know, because gpgme fails only for *operational* reasons, so a bad signature is a successful verify operation and the absence of a throw attests to nothing; `verify` is for one with the message in it and `verify_detached` takes the signed text. A key that is not trusted is refused unless `trust::always` says otherwise. The `curve`/`schnorr`/`groth` trio is ristretto255 `Scalar`/`Point`/`Commitment` over libsodium, with `schnorr::Proof` (`{R, s}`, an optional message, and **verify taking the public parameters** -- a proof carrying its own statement can only be checked against the statement it supplied) and one `MultiProof<N>` where `DoubleProof` and `GeneralProof<N>` used to be the same scheme written twice; `groth::BinaryProof`/`ZeroProof` are Groth-Kohlweiss, and `ZeroProof::verify` establishes the proof's *shape* before indexing anything, because the vector lengths are part of the proof and arrive from whoever is trying to convince us. Both schemes share one `challenge()` between prove and verify, and every first-round commitment is in it. Bytes enter only through `Scalar::from_bytes` and `Point::from_bytes`, which check canonicity themselves rather than trusting the installed libsodium -- 1.0.18 masks bit 255 and accepts non-canonical point encodings where 1.0.22 rejects them, and those bytes go straight into the Fiat-Shamir challenge. See `docs/crypt.md`. Built only when libsodium *with* ristretto headers is present. |
| `jlib/net` | `libjnet` | Mail: `Email` (MIME) reads one and `compose` writes one, `Imap4`, and `smtp`, which sends: to all of those that a mail is for or to nobody, a password only over TLS, and `maybe_sent` where nobody can know. The protocol grammars live here — `rfc5322.hh` (addresses, appended to util's lexical block) read by `address.{hh,cc}`, and `rfc3501.hh` (IMAP responses) read by `imap_response.{hh,cc}`. `imap::read()` follows literals, which is why a response is not a line -- and has a suspending twin that agrees with it, including about what it refuses; `imap::quote()` writes command arguments. `http.{hh,cc}` is the client -- still deliberately narrow, and still saying so. `cookies.{hh,cc}` is RFC 6265 in memory, for whoever gives `web` somewhere to keep them, and from one time to the next only for a site that `remember()` was asked for (#596). `web.{hh,cc}` is what a page needs on top of it: redirects, stylesheets, encodings, telling a refusal from a page, and not being led from a public address to a private one. `http_server.{hh,cc}` **was** narrow and is not any more: nine branches turned a loopback harness into a small HTTP/1.1 server. It does keep-alive (async only -- an idle connection is a suspended coroutine here and would be a held thread in the blocking one), chunked output, route patterns with captures and a most-specific-wins rule, 405 with `Allow`, HEAD answered by the GET route, conditional requests against `ETag`/`Last-Modified`, byte ranges for any body, and `files()` for serving a directory. Two things made that safe rather than reckless: `util::http::decide_framing` already refused both smuggling primitives, so keep-alive framing was never the open question it looked like; and every one of these is decided by the server rather than the handler, so a handler written for the harness still works. What it is **not** is hardened for a public port, which the header says at more length than it used to, because a server that routes and serves a directory is easier to point at the internet by mistake than one that answered a redirect; `oauth.{hh,cc}` is OAuth2: the refresh grant, the authorization-code grant with PKCE, a loopback `redirect_receiver`, and the XOAUTH2 message that carries a token to IMAP. |
| `jlib/media` | `libjmedia` | Audio via PortAudio, driven from its **callback**: `write()` fills a `sys::ringbuffer` and the device's callback drains it, so nothing in the path sleeps or polls. `AudioSink` is the device interface and `PortAudioSink` the implementation; `Player` (a `Servent`) runs a feeder thread so transport commands never wait on the device. Plus `AudioFile`/`WavFile`, `PlayList`, and streambuf-based `datastream`/`wavstream`/`notestream`. `Type.hh` is a template-specialization table over PCM sample formats. |
| `jlib/math` | `libjmath` | Header-only despite being a `lib_LTLIBRARIES` (its `_SOURCES` are all `.hh`). `matrix`, `vertex`, `tensor`, `buffer`, `polynomial` (templated on a Power type so it can hold curve `Scalar`s), and `Plot<T>` — the abstract plotting base, with `projection_mode` for perspective, orthographic or mixed. `object<T>` holds index-based topology — vertices, edges, and 2-faces built lazily — with `cuboid`, `pyramoid`, `spheroid`, `staroid` and `torus` (a flat k-torus in n dimensions; equal radii and k=2 is the Clifford torus). |
| `jlib/x` | `libjx` | Raw Xlib: `Display`, `Window`, and an X11 `Plot`. |
| `jlib/gl`, `glu`, `glx`, `glfw` | `libjgl`, … | Thin OpenGL layers: lights/buffers/shapes, textures/projection, a GLX window (Linux only), and a GLFW window that works everywhere. `glx/Plot.hh` and `glfw/Plot.hh` are backends for `math::Plot<T>`. |
| `jlib/ai` | `libjai` | `neural.hh`, a templated feed-forward net -- plus, since 2026, enough to run a quantized transformer: `gguf` reads the file -- f32, f16, q8_0 and the two K-quants a Q4_K_M mixes, q4_K and q6_K, whose dequantisation is checked against the reference `gguf` package bit for bit -- `model`/`transformer`/`attention` are the layers (llama, qwen2 and gemma2 -- and **which RoPE layout is not in the file**, it is a per-architecture constant, which is why getting it wrong reads as fluent nonsense rather than an error), `backend` the compute (Metal where there is one), `sampler` picks the next token -- temperature, top-k, top-p and an optional repetition penalty, **off by default because it is a preference rather than a correctness fix**: Qwen 2.5's generation_config asks for 1.1 and Llama 3.2's asks for none, and a GGUF carries neither file -- and `generate` drives the loop. `tokenizer` reads both vocabulary conventions -- SentencePiece and GPT-2 byte-level -- from `tokenizer.ggml.model`, because **the vocabulary flavour and the architecture are independent axes** and assuming either from the other is wrong in both directions. Which of merges or scores drives the tokenizer is a property of the **file**, not the flavour -- TinyLlama and Gemma 2 are both `llama` vocabularies and are exact complements, one carrying 61249 merges and all-zero scores, the other no merges and 256000 real ones. A byte-level vocabulary needs its text cut into chunks before the merges run, and `pretokenizer` is that cut written as an ABNF grammar with the regex pasted above it -- `llama-bpe` and `qwen2`, which differ in one character and are refused by name when a file asks for a third -- over the Unicode category tables in `unicode.hh` (generated by `unicode.py`, which is in the tree so they can be re-derived). `chat` lays a conversation out the way the model's own template says, by *rendering* it: `util::jinja` evaluates `tokenizer.chat_template`, and the template's text stays marked apart from the user's so a marker a user types is not read as one. |

Dependency direction: `sys` ← `util` ← `crypt` ← `net`; `gl` ← `glu` ←
`glx`/`glfw`, with `glx` additionally on `x`. Nothing but
`metal` and the apps depends on `math` or `ai`.

### Apps (`jlib/apps/`)

- `jmail` — mail for scripts, over `net::Imap4` and by UID: `list`, `search`,
  `read`, `raw`, `show`. It was `jlib-mail`. `mail/message` takes a mail apart, in
  a `sys::box`, and `mail/account` is the server; both are for `jicama` too.
- `jicama` — mail in the terminal (#603), one view at a time: reading, writing, marking
  and putting away. What changes something on the server, and what is sent, is in a
  queue that no key ends, on a connection of its own; what is only fetched is cut
  off. `mail/letter` makes a page of a mail, in a box, for `browser/reader` to go
  about in; whatever that box says is held to being a page that can be shown.
  `mail/sender` is whether a mail is from whom it says, by the word of the server
  that has it and nobody else's: nothing is asked of a domain that a mail names.
  `mail/writing` is what `$EDITOR` is given and what is made of it afterwards, and
  `mail/saving` names a file by what a stranger called it, and replaces none.
  `mail/listing` is the list without a terminal, `mail/panes` draws it over
  `browser/screen`, and `mail/tui` is the keys and what is waited for, each on a
  thread that a `sys::cutoff` ends. Passwords are in `sys::keychain`.
- `jynx` — a web browser for the terminal, over `net::web` and `util::page`
  (#398), which with `--dump` or into a pipe prints one page. No scripts, and
  cookies only until it ends, but for a site that `L` has said to stay logged
  in to; it says so when a page is empty without its scripts, and when a site
  refused. `browser/reader` is what is on each row, which link
  is chosen and what is folded, and has no terminal in it, so it is tested by
  itself; `browser/browse` is the keys and the history.
- `jgpg` — OpenPGP as a filter: encrypt, decrypt, sign, verify. `jcurve` — the driver for the
  ristretto255 half of `crypt`: `--gen-key`, `--public-key`, `--commit`,
  `--open`, `--prove`, `--verify` (Schnorr), `--prove-bit`, `--verify-bit`,
  `--prove-one-of`, `--verify-one-of` (groth) and `--check`, one `type:hex` to a
  line.
- `jhyper`, `jglxhyper`, `jglfwhyper`, `jhardhyper` — the 4-D hypercube/torus
  visualizations, named for their backend. Shared logic is in `Hyper.hh`
  (`HyperPlot<T, Plot>`, templated on the plot backend so the same code renders
  under X11 raster, GLX, or GLFW), with `color.hh` holding the HSV helpers both
  it and `jhardhyper` use. The two are deliberately different: **jglfwhyper**
  reduces all the way to 2-D in software and is where the projection modes are
  demonstrated; **jhardhyper** reduces N→3 and hands real 3-D to the GPU, so it
  is the one that draws **solids** — depth-sorted translucent faces, per-frame
  normals, and a stereographic mode that shows the Hopf foliation as nested
  tori. It still carries a forked copy of `HyperPlot` for that reason (#28).
  `jgltorus`, `jglxbox` are simpler GL demos.
- `jneural` — trains `ai::NeuralNetwork` on images, through `util::image`, or on
  MNIST. Its error rule is on purpose not backpropagation (#141).
- `jjoystick`, `jjoy2xev` — Linux joystick → X events, with `*-{axes,buttons}-*.map`
  data files for WoW / KSP / SW:TOR on PS3 and X360 pads.
- `jicuna` — an OpenAI-compatible endpoint over `ai::engine` and
  `net::http::server`, so a coding harness can drive jlib's inference.
  **aider works against it end to end**, in its `whole` edit format, which is
  the one that needs no tool calling. Asynchronous since #218: tokens stream
  as chunked SSE off a `sys::relay`, and a generation runs on its own thread
  rather than on the reactor or in the request pool. Loopback only, and the
  header says why.
- `jnote`, `jmelody`.

## Build

GNU autotools, out-of-tree builds expected:

```sh
./autogen.sh
mkdir build && cd build
../configure
make -j8
make check
```

Builds clean on macOS (Apple clang, arm64) and modern Linux (gcc 13). C++20 is
required and selected by an explicit probe in `configure.ac`, which also sets
`-Werror=return-type` — a missing return is undefined behaviour that gcc turns
into a crash at -O2, and it is never intentional.

`configure` requires json-c and openssl. libsodium+ristretto, gpgme,
PortAudio, GLFW, X11 and GL/GLU are optional and gate their
modules via `AM_CONDITIONAL`; configure prints a summary of what it found.
libsigc++ and glibmm are gone — `sys/signal.hh` and `std::` replaced them.

`Dockerfile` builds an Ubuntu 24.04 image and compiles jlib inside it; the source
is copied in rather than bind-mounted, because a bind mount on macOS crosses the
VM's filesystem layer and is dramatically slower. See `DOCKER`.

`.github/workflows/linux.yml` does the same for each pull request, on x86-64 and arm64: it builds that image
and runs `tools/ci/suite.sh` in it, which can be run at home as well. A test that begins to skip is a failure
there, unless `tools/ci/skips.txt` has it. What juanaco lets a command
get at is tried on Ubuntu itself, by `tools/ci/sandbox.sh`. It runs each fuzz target
for a minute (`tools/ci/fuzz.sh`), and the suite on a machine with nothing optional (`tools/ci/least.sh`). It also builds the packages, and `tools/ci/smoke.sh` installs them on
a clean Ubuntu and has jhttpd serve there. `tools/ci/installed.sh` installs juanaco's on Ubuntu itself, and tries
whether its AppArmor profile lets it have a sandbox. The packages of a commit on master can be had from its run, with
`gh run download`. macOS is not in it, and is for whoever makes the change.

`.github/workflows/nightly.yml` runs the fuzz targets for 40 minutes each, every night, from what the nights
before have learned. If one finds something the run fails, and has the input: `gh run download RUN -n found`,
and then `tests/fuzz/repro.sh TARGET FILE`. It also runs the suite for two hours, over and over and with too much
at once (`tools/ci/again.sh`), and says which tests failed how often. And it makes the archive of a release by
`make distcheck` (`tools/ci/archive.sh`): a new file has to be named in a makefile, or it is not in there.
It also runs the suite once with AddressSanitizer and UndefinedBehaviorSanitizer in everything (`tools/ci/sanitized.sh`),
and every process that has something to say fails it, a program that a test started among them.

`tools/perf/` holds the measurement programs — decode and prefill timing, a
per-kernel breakdown, and what the device will actually move. Built only with
`--enable-perf` and never by `make check`: they need a model file, take
minutes, and emit a number to read rather than a pass or a fail. They are in
the tree because every performance number in #158 and after came from them
while they lived outside it, and one was wrong by a factor of fifteen. Read
`tools/perf/README.md` before trusting any of them — in particular, take the
minimum and never the mean.

Tests are plain `main()` programs registered in `TESTS` — no framework. They
`std::cerr` a message and return non-zero on failure. Exit 77 means SKIP, which
is how tests needing a display or an audio device report a headless machine.
The media tests are silent unless passed `--play` or `--play-all`.

## Conventions

- Headers are `.hh`, sources `.cc`. Include guard `JLIB_<DIR>_<FILE>_HH`.
- Every file opens with the emacs modeline `/* -*- mode: C++ c-basic-offset: 4 -*-`
  and the Apache-2.0 boilerplate, ending in an `SPDX-License-Identifier:`
  line. Keep both when adding files.
- Includes of jlib headers are always absolute: `#include <jlib/util/util.hh>`
  (built with `-I$(top_srcdir)`).
- Each class nests its own `class exception : public std::exception` holding a
  `std::string m_msg`, prefixed with the class name. Errors are thrown, not returned.
- Members are `m_`-prefixed. Container-like classes forward the full STL typedef
  block (`rep_type`, `iterator`, `size_type`, …) from their underlying container.
- 4-space indent. Older code indents one level per `namespace`; newer code
  (`sys/sync.hh`, `crypt/curve.hh`, `math/tensor.hh`,
  `util/json.hh`) does not. `TODO.md` says the flat style wins — prefer it, and
  don't re-indent old files gratuitously.
- Inline template definitions go at the *bottom* of the header, after the class
  bodies, not inside them (see `crypt/curve.hh`, `math/tensor.hh`).
- In `.cc` files, drop redundant `jlib::` qualifiers — the file is already in the
  namespace.
- Strings that carry a payload go by `const&`, or by value plus `std::move` when
  the callee stores them. Much of the library predates C++11, when libstdc++'s
  `std::string` was copy-on-write and passing one by value was free; it is a deep
  copy now. A handful take by value deliberately —
  `net::convert_to_crlf`, the note parser — because they modify and return the
  argument, and say so.
- A user-declared destructor suppresses the implicit move operations, so an empty
  one silently costs a class its move semantics. Prefer none; where one is needed
  (a polymorphic base, or it anchors the vtable), default the other four.

## State of things

Between 2020 and 2021 the active work was `crypt` (curve/schnorr/groth) and the
`math::polynomial` support behind it. It was reviewed and hardened in 2026
before `docs/crypt.md` was written: twenty-six findings, the worst of them a
verifier that indexed seven vectors at a length taken from an eighth and a
Fiat-Shamir challenge that left one first-round commitment out. The module's
four tests had **no assertions at all** between them and now have 110. In 2026 the library was ported to build on
macOS and modern Linux — autotools to C++20, libsigc++ and glibmm replaced with
`std::`, OSS replaced with PortAudio, GLUT with GLFW, 4-D objects rendered as
solid 3-D geometry — and then rewritten to parse by the RFCs rather than by
`find()` and `substr()`.

The headline goal since 1999 — rendering 4D+ objects as solid 3-D geometry — is
done. `jhardhyper` draws translucent depth-sorted faces with per-frame normals,
for hypercubes and for the flat torus, and under stereographic projection shows
the Hopf foliation as nested tori.

**jlib speaks OAuth2, which is what it needed to reach a real mailbox.** Gmail
has wanted it since 2022 and Outlook.com has required it for personal accounts
since September 2024, so a client with only LOGIN and AUTH PLAIN could not
connect to either. Closing that took an HTTP client (RFC 9110 and 9112 pasted
whole, `check()`-clean), a `jlib::sys` that can accept a connection, a real
`AUTHENTICATE` driver, and a `util::json` that survives a stranger's reply.
`net_imap_live_test` runs the whole chain against a real Dovecot: jlib fetches a
token over HTTP, presents it over IMAP with XOAUTH2, and Dovecot goes back over
HTTP to check it — using an in-process server that is the token endpoint and the
tokeninfo endpoint at once, because Google's has the same shape.

What that cannot establish, and no test here can: **neither Google nor Microsoft
will issue a client id without the user registering an application first.** The
library can be complete and the feature still not work for a given user.

**The parsing arc is done too, and it is what most of the library now rests
on.** An ABNF parser was built (`util::abnf`), an RFC's grammar can be pasted
into a header and read as it stands, and everything that used to guess now does
not: addresses (RFC 5322), MIME headers (2045/2047/2231), URLs (3986), dates
(5322 §3.3), IMAP responses (3501), HTTP messages (9110/9112), and XML. The XML parser was replaced
clean-room along the way, which removed the last copyright the author did not
hold and **let the whole library relicense from GPL v2+ to Apache 2.0**.

jlib serves as well as connects now. `sys::server` accepts a connection and
hands it to a handler as a stream, plain or TLS; `net::http::server` reads a
request against the same RFC 9112 grammar the client's responses go through. It
is a server for a loopback OAuth2 redirect and a test harness, **not for a
public port**, and both headers say so — the way a narrow thing becomes a broad
one is by nobody writing down that it was meant to be narrow. An event-driven
design belongs with #4; what had to survive that change is the handler contract,
which is why `run()` is a thin loop over `serve_one()` rather than the reverse.

`sys::server` owns no threads of its own. `job_queue(0)` runs a job on the
thread that posts it and `job_queue(N)` runs it on a pool, with the same
semantics either way, so the server posts and the number decides — where an
earlier draft carried one branch calling the handler inline and another
dispatching it, with a live count, a mutex and a condition variable to go with
them. What it does still own is admission control: the queue is a place
connections can pile up as held descriptors, so the accept loop waits on the
queue's depth *before* it polls, and the overflow stays in the kernel's listen
backlog where a connection is supposed to wait.

That work paid for itself immediately in deletions: `tests/httpserver.hh` lost
its hand-rolled `SSL_accept`, its own descriptor ownership and its byte-at-a-time
head reader, `sys_tls_sigpipe_test` lost twenty lines of raw OpenSSL, and
`oauth::redirect_receiver` stopped parsing a request line by hand. All three
kept passing unchanged, which is what makes it a de-duplication rather than a
rewrite.

The `*_live_test` programs start a real server — Dovecot, tinyproxy, nginx — and
drive jlib against it. They exist because a `std::istringstream` produces only
the responses somebody thought of, and so does an in-process server you wrote
yourself: an IMAP literal, a Date and an ETag in an order nobody chose, a
proxy's 403, are all things only a server decides to send. The in-process
servers (`tests/httpserver.hh`, and the scripted one in `net_imap_sasl_test`)
are for the opposite case — a chunked body whose data looks like its own
framing, a challenge that never ends — which no real server will produce on
request. Both kinds are needed and neither substitutes for the other.

**jlib waits on more than one thing at once now, which it never could.** #4 was
open from the CVS import asking for "something like boost asio io_service", and
the problem was never speed -- it was that nothing composed. There was exactly
one multi-descriptor `poll()` in the tree and a different way to wait for each
thing: `Servent` on a pipe, `job_queue` on a queue depth, `server` on `poll(2)`. No thread could wait for a request *and* a
socket.

The fork -- stackful fibers or C++20's stackless coroutines -- was decided
against fibers on measured grounds and recorded on #4: ASan needs annotations
around every context switch and caught a real use-after-free in the reactor's
dispatch loop during the work; Boost.Context is ~2000 lines of per-platform
assembly against a library with four dependencies; and the colouring cost of
stackless turned out to be **six framing functions**, not fifty-nine, because
the RFC-grammar work had already separated framing from parsing for unrelated
reasons.

What that bought, in order: a reactor, `sys::server` on it, `task<T>` and the
awaitables, the six framing functions, async TLS, a cancel that ends a wait,
an async server, and an HTTP server that runs **the same buffered handlers as
the blocking one** -- which is how the two are compared, request by request, on
one route table.

**What it deliberately did not do is migrate anything.** `net::http`, `Imap4`
and `oauth` are all still blocking, every blocking path is untouched,
and `run_until_complete` exists so that a synchronous caller stays synchronous.
A mail client with one connection blocking in its own thread is fine; the
machinery is there for the things that are not.

**`jicuna` is the exception, and it was migrated later and on purpose** (#218).
It is the one thing here that wanted what async bought: a coding harness makes
many requests, and it had been paying a TCP and TLS handshake for each. Its
token loop is the shape the architecture asks for -- inference on a thread of
its own, reporting back through a `sys::relay`, written on the reactor -- and
`ai::generate` taking a callback is what forced that, because **a callback
cannot `co_await`**.

Three habits from that work worth keeping, beyond the three below. **A test
that passes on the broken code is not a test** -- every conversion was verified
by breaking the thing it guards and watching it fail, which caught a STARTTLS
assertion that stayed green without the fix and a TLS test that was green for
the wrong reason twice. **Say which assertion is load-bearing**, because the
weak one usually looks essential. And **the container earns its keep**: it
caught a missing `$(OPENSSL_LIBS)`, fifteen `-Wunused-result` warnings, and an
include of `url.hh` where the file is `URL.hh` -- invisible on a
case-insensitive filesystem.

Remaining work is tracked in GitHub issues; the phase labels are historical now.
The HTTP arc left #104 (proxy authentication — and `rfc9110.hh` already records
that `credentials`/`challenge` need reordering under ordered choice before it
can work) and #105 (SOCKS5). Otherwise what is left is the graphics chain that would let one `HyperPlot` serve both
apps (#20 → #24 → #28), tessellation and face enumeration for the remaining
shapes (#31, #35), some efficiency and API tidying
(#47, #69).

**And then the server grew.** Nine branches after #4 closed, in this order and
each because the one before it made the next worth having: keep-alive (which
found three latent defects in `sys` that only a reused connection could reach —
a missing `TCP_NODELAY` worth ~44ms per TLS connection, an unguarded
`cancel_token`, and `stop()` tearing connections down on the caller's thread);
chunked output; `jicuna` converted to async; route patterns with 405; HEAD and
conditional requests; a static file handler; streamed file bodies; and byte
ranges.

Two habits from that arc, beyond the three below. **Break the guard, and when
it will not break, ask why** — four separate checks turned out to be dead code,
redundant with a check beside them, or guarding something no test could reach,
and each answer was different. And **a test harness can lie**: one reported
"still passes" for a build that never compiled, another for a test that
crashed before reaching an assertion, a third for a patch whose anchor did not
match, and a container suite once reported 85 passes from a stale image after
`docker build` failed. Every one of them was caught by checking an exit status
that was being thrown away.

Three habits from this work worth keeping. **Measure before diagnosing** —
several "obvious" causes here were wrong, and the counter-example was usually a
ten-line program under a counting `operator new` or a sanitizer. **Say what a
test does not establish**: `sys_ringbuffer_test` passes, and neither it nor TSan
verifies the memory ordering it depends on, which is written down in both. And
**mark every departure from a published grammar at the point of use** — the
`rfc*.hh` headers say `; jlib:` on each one and why, because the whole value of
pasting the RFC is that a reader can check it against the document.
