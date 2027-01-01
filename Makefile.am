ACLOCAL_AMFLAGS = -I m4

SUBDIRS = jlib tests tools/perf

EXTRA_DIST = autogen.sh install-ubuntu-deps.sh install-mac-deps.sh LICENSE SECURITY.md

# The architecture documents, which are the map the headers cannot be: each
# one spans files, and none of it belongs at any single declaration.
doc_DATA = docs/async.md docs/jhttpd.md docs/net.md docs/abnf.md \
           docs/ai.md \
           docs/audio.md \
           docs/math.md docs/graphics.md docs/util.md \
           docs/jicuna.md docs/jchat.md docs/jalpaca.md docs/jcode.md \
           docs/juanaco.md docs/jynx.md docs/jicama.md docs/jmail.md \
           docs/crypt.md \
           NOTICE
EXTRA_DIST += $(doc_DATA)

# One for each program that has a package of its own, and those that come with
# it. app_man_test holds their options against --help.
dist_man_MANS = docs/man/jhttpd.8 docs/man/jynx.1 docs/man/jicama.1 \
                docs/man/jmail.1 docs/man/juanaco.1 docs/man/jcode.1 \
                docs/man/jicuna.1

# The coverage-guided fuzzers (#268).
#
# **Deliberately not in TESTS, and so not in `make check`.** A fuzzer given a
# few seconds finds nothing and reports success, which is worse than not
# running it; a fuzzer given long enough to matter makes the suite slow and
# its result depend on how long it ran. `make check` stays fast and
# repeatable, and this runs for long enough to mean something:
#
#     make fuzz                              600s per target
#     make fuzz FUZZ_SECONDS=3600            an hour per target
#     make fuzz FUZZ_TARGET=target_path      just the one
#
# The corpus persists between runs under ~/.cache/jlib-fuzz, so a long run
# starts from everything every earlier run learned rather than from the seeds.
#
# In a clone of the repository: it is run in the image of the Dockerfile, which
# is not in a release's archive.
FUZZ_SECONDS = 600
FUZZ_TARGET =

.PHONY: fuzz
fuzz:
	$(top_srcdir)/tests/fuzz/run.sh $(FUZZ_SECONDS) $(FUZZ_TARGET)

EXTRA_DIST += tests/fuzz

# A header without its prose, for when the question is "what is the interface"
# rather than "why is it like that".  See tools/outline.sh for why this is a
# filter and not a shorter header.
#
#     make outline FILE=jlib/net/http_server.hh
.PHONY: outline
# FILE is relative to the source root, not to the build directory, because
# that is what a reader has in hand when they want to look at a header.
outline:
	@cd "$(top_srcdir)" && ./tools/outline.sh "$(FILE)"

EXTRA_DIST += tools/outline.sh tools/check-mermaid.sh tools/monitor/new-files.sh

# Regenerates tests/reference_logits.hh against llama.cpp.  Shipped but not
# built: it needs a llama.cpp checkout, and jlib does not depend on one --
# the fixture is recorded so that running the tests never does.
EXTRA_DIST += tools/reflogits/dump_logits.cpp tools/reflogits/emit_header.py \
	      tools/reflogits/README.md

# Whole files or search/replace hunks, measured against a real model.  Never
# run by make check -- it needs a model and a GPU and most of an hour -- but
# shipped, for the reason tools/perf is: a number from a script nobody can see
# is a number nobody can check.
EXTRA_DIST += tools/edit-formats/run.py tools/edit-formats/reapply.py \
	      tools/edit-formats/summarise.py tools/edit-formats/cases.json \
	      tools/edit-formats/README.md

# The diagrams in docs/ are rendered by GitHub and by nothing here, so a
# syntax error in one is found by a human opening the page.  This catches the
# forms that have actually broken: see tools/check-mermaid.sh.
.PHONY: check-docs
check-docs:
	@$(top_srcdir)/tools/check-mermaid.sh $(top_srcdir)/docs/*.md
