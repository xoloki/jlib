# Public jlib headers include <sodium.h>, <openssl/*.h> and
# <json.h> directly, so anything compiling against them needs those -I flags.
JAI_LA = $(top_builddir)/jlib/ai/libjai.la

AM_CPPFLAGS = -I$(top_srcdir) -DJLIB_APPS_VERSION='"$(PACKAGE_VERSION)"' \
	$(GPGME_CFLAGS) $(SODIUM_CFLAGS) $(OPENSSL_CFLAGS) $(JSONC_CFLAGS) $(PORTAUDIO_CFLAGS)
AM_CXXFLAGS = $(PIE_CXXFLAGS)
AM_LDFLAGS  = $(PIE_LDFLAGS)

# Every program below is gated on the conditionals its _LDADD needs.  The
# libraries themselves are conditional, so an ungated program would fail at
# link rather than being skipped cleanly.

if HAVE_CURSES
alpaca_programs = jalpaca juanaco jicama
endif

if HAVE_GPGME
gpg_programs = jgpg
endif

if HAVE_SODIUM
curve_programs = jcurve
endif

if HAVE_PORTAUDIO
media_programs = jnote jmelody
# jhypermusic draws what it plays, so it wants a window as well as a device.
if HAVE_GLFW
media_programs += jhypermusic
endif
endif

if HAVE_X
x_programs = jhyper
if HAVE_JOYSTICK
xjoy_programs = jjoy2xev
endif
endif

if HAVE_JOYSTICK
joy_programs = jjoystick
endif

if HAVE_GLX
glx_programs = jglxhyper jglxbox
endif

if HAVE_GLFW
glfw_programs = jglfwhyper jgltorus jhardhyper
endif

bin_PROGRAMS = jmail jchat jicuna jcode jhttpd jynx jneural \
	$(alpaca_programs) \
	$(curve_programs) \
	$(gpg_programs) \
	$(media_programs) \
	$(x_programs) \
	$(xjoy_programs) \
	$(joy_programs) \
	$(glx_programs) \
	$(glfw_programs)

dist_pkgdata_DATA = wow-buttons-ps3.map wow-axes-ps3.map \
                    wow-buttons-x360.map wow-axes-x360.map \
                    ksp-axes-ps3.map ksp-buttons-ps3.map \
                    tor-axes-ps3.map tor-buttons-ps3.map

EXTRA_DIST = browser/browse.hh browser/logins.hh browser/open.hh browser/outside.hh browser/pictures.hh browser/reader.hh \
             browser/screen.hh browser/typing.hh Hyper.hh color.hh neural_input.hh jicuna.hh jhttpd.hh \
             harness/bwrap.hh harness/colours.hh harness/commands.hh harness/fetch.hh harness/input.hh harness/jcode.hh harness/keeping.hh harness/lend.hh harness/monitor.hh \
             harness/listing.hh harness/outbox.hh \
             harness/markup.hh harness/model.hh harness/rules.hh harness/sandbox.hh harness/screen.hh \
             harness/session.hh harness/settings.hh harness/setup.hh harness/skill.hh harness/terminal.hh harness/undo.hh \
             harness/warm.hh harness/worker.hh \
             mail/account.hh mail/letter.hh mail/listing.hh mail/message.hh mail/panes.hh mail/parts.hh mail/password.hh \
             mail/saving.hh mail/sender.hh mail/tui.hh mail/writing.hh version.hh \
             jhttpd.conf.example jhttpd.service.example \
             jhttpd.logrotate.example juanaco.apparmor

# Nothing where it is not built, so that whoever links one of these without a
# need of it is not what keeps a build without it from working.
if HAVE_SODIUM
JCRYPT_LA  = $(top_builddir)/jlib/crypt/libjcrypt.la
else
JCRYPT_LA  =
endif
if HAVE_GPGME
JGPG_LA    = $(top_builddir)/jlib/crypt/libjgpg.la
else
JGPG_LA    =
endif
JNET_LA    = $(top_builddir)/jlib/net/libjnet.la
JSYS_LA    = $(top_builddir)/jlib/sys/libjsys.la
JUTIL_LA   = $(top_builddir)/jlib/util/libjutil.la
JX_LA      = $(top_builddir)/jlib/x/libjx.la
JGL_LA     = $(top_builddir)/jlib/gl/libjgl.la
JGLU_LA    = $(top_builddir)/jlib/glu/libjglu.la
JGLX_LA    = $(top_builddir)/jlib/glx/libjglx.la
JMEDIA_LA  = $(top_builddir)/jlib/media/libjmedia.la

# What jmail and jicama are made of is in mail/, as jynx is in browser/.
jmail_SOURCES = jmail.cc mail/account.cc mail/message.cc mail/parts.cc mail/password.cc
jmail_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

jgpg_SOURCES = jgpg.cc
jgpg_LDADD   = $(JGPG_LA) $(GPGME_LIBS)

# What juanaco and jcode are made of is in harness/, and each program keeps one
# file here (#513).  That directory cannot be called after either of them: with
# subdir-objects its objects go in a build directory of the same name, which is
# where the program itself has to be.
juanaco_SOURCES  = juanaco.cc harness/colours.cc harness/commands.cc harness/fetch.cc harness/input.cc \
                   harness/jcode.cc harness/keeping.cc harness/lend.cc harness/listing.cc harness/monitor.cc harness/markup.cc harness/rules.cc harness/bwrap.cc harness/sandbox.cc harness/screen.cc \
                   harness/session.cc harness/settings.cc harness/setup.cc harness/skill.cc harness/terminal.cc \
                   harness/undo.cc harness/warm.cc harness/worker.cc
juanaco_CPPFLAGS = $(AM_CPPFLAGS) $(CURSES_CFLAGS)
juanaco_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) \
                   $(CURSES_LIBS)

jalpaca_SOURCES  = jalpaca.cc
jalpaca_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS) $(CURSES_CFLAGS)
jalpaca_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA) $(CURSES_LIBS)

jchat_SOURCES  = jchat.cc
jchat_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
jchat_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

# jnet as well as jai: this is the one app that is both ends at once.
jhttpd_SOURCES  = jhttpd.cc
jhttpd_CPPFLAGS = $(AM_CPPFLAGS) $(PWHASH_CPPFLAGS)
jhttpd_LDADD    = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) \
                  $(OPENSSL_LIBS) $(SODIUM_LIBS)

# jcode's main is separate from its implementation because a test compiles
# the implementation and cannot have a second main().  jicuna needs no such
# split: its endpoint is a header.
jcode_SOURCES   = jcode_main.cc harness/jcode.cc harness/lend.cc harness/listing.cc harness/rules.cc \
                  harness/bwrap.cc harness/sandbox.cc
jcode_CPPFLAGS  = $(AM_CPPFLAGS)
jcode_LDADD     = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

# Without curses it prints a page, and that is all it does.
jynx_SOURCES  = jynx.cc browser/logins.cc browser/open.cc
jynx_CPPFLAGS = $(AM_CPPFLAGS)
jynx_LDADD    = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

if HAVE_CURSES
jynx_SOURCES  += browser/browse.cc browser/outside.cc browser/pictures.cc browser/reader.cc browser/screen.cc browser/typing.cc \
                 harness/input.cc harness/terminal.cc
jynx_CPPFLAGS += $(CURSES_CFLAGS) -DJYNX_TUI
jynx_LDADD    += $(CURSES_LIBS)
endif

if HAVE_CURSES
jicama_SOURCES  = jicama.cc mail/account.cc mail/letter.cc mail/listing.cc mail/message.cc mail/panes.cc \
                  mail/parts.cc mail/password.cc mail/saving.cc mail/sender.cc mail/tui.cc mail/writing.cc \
                  browser/pictures.cc browser/reader.cc browser/screen.cc browser/typing.cc \
                  harness/input.cc harness/terminal.cc
jicama_CPPFLAGS = $(AM_CPPFLAGS) $(CURSES_CFLAGS)
jicama_LDADD    = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(CURSES_LIBS)
endif

jicuna_SOURCES  = jicuna.cc
jicuna_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
jicuna_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) \
                  $(METAL_LA)

jcurve_SOURCES = jcurve.cc
jcurve_LDADD   = $(JCRYPT_LA) $(JUTIL_LA) $(JSYS_LA) $(SODIUM_LIBS)

# jneural can multiply on the GPU where there is one.  Guarded both ways:
# -DHAVE_METAL for the #ifdef in the source, and the library only where it was
# built.  jlib/ai itself stays free of this -- it takes the multiply as an
# argument, so the dependency lives here in the app and not in the library.
if HAVE_METAL
METAL_CPPFLAGS = -DHAVE_METAL
METAL_LA       = $(top_builddir)/jlib/metal/libjmetal.la $(METAL_LIBS)
else
METAL_CPPFLAGS =
METAL_LA       =
endif

jneural_SOURCES  = jneural.cc
jneural_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
jneural_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

jnote_SOURCES = jnote.cc
jnote_LDADD   = $(JMEDIA_LA) $(JSYS_LA)

jmelody_SOURCES = jmelody.cc
jmelody_LDADD   = $(JMEDIA_LA) $(JUTIL_LA) $(JSYS_LA)

jhypermusic_SOURCES  = jhypermusic.cc
jhypermusic_CPPFLAGS = $(AM_CPPFLAGS) $(GLFW_CFLAGS)
jhypermusic_LDADD    = $(JGLFW_LA) $(JGLU_LA) $(JGL_LA) $(JMEDIA_LA) \
                       $(JUTIL_LA) $(JSYS_LA) $(GLFW_LIBS) $(GLU_LIBS) $(GL_LIBS)

jhyper_SOURCES = jhyper.cc
jhyper_LDADD   = $(JX_LA) $(JUTIL_LA)

# jjoystick uses jlib/sys/joystick.hh only; it has no X11 dependency.
jjoystick_SOURCES = jjoystick.cc
jjoystick_LDADD   = $(JSYS_LA) $(JUTIL_LA)

jjoy2xev_SOURCES = jjoy2xev.cc
jjoy2xev_LDADD   = $(JX_LA) $(JSYS_LA) $(JUTIL_LA)

jglxhyper_SOURCES = jglxhyper.cc
jglxhyper_LDADD   = $(JGLX_LA) $(JX_LA) $(JUTIL_LA) $(GLU_LIBS) $(GL_LIBS)

jglxbox_SOURCES = jglxbox.cc
jglxbox_LDADD   = $(JGLX_LA) $(JGLU_LA) $(JGL_LA) $(JX_LA) $(GLU_LIBS) $(GL_LIBS)

JGLFW_LA   = $(top_builddir)/jlib/glfw/libjglfw.la

jglfwhyper_SOURCES  = jglfwhyper.cc
jglfwhyper_CPPFLAGS = $(AM_CPPFLAGS) $(GLFW_CFLAGS)
jglfwhyper_LDADD    = $(JGLFW_LA) $(JGLU_LA) $(JGL_LA) $(GLFW_LIBS) $(GLU_LIBS) $(GL_LIBS)

jhardhyper_SOURCES  = jhardhyper.cc
# METAL as well: the N->3 reduction has a Metal path, guarded by HAVE_METAL
# and falling back to the CPU loop without it.  See #376 for the measurement.
jhardhyper_CPPFLAGS = $(AM_CPPFLAGS) $(GLFW_CFLAGS) $(METAL_CPPFLAGS)
jhardhyper_LDADD    = $(JGLFW_LA) $(JGLU_LA) $(JGL_LA) $(GLFW_LIBS) $(GLU_LIBS) $(GL_LIBS) \
                      $(METAL_LA)

jgltorus_SOURCES  = jgltorus.cc
jgltorus_CPPFLAGS = $(AM_CPPFLAGS) $(GLFW_CFLAGS)
jgltorus_LDADD    = $(JGLFW_LA) $(JGLU_LA) $(JGL_LA) $(GLFW_LIBS) $(GLU_LIBS) $(GL_LIBS)
