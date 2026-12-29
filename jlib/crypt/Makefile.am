AM_CPPFLAGS = -I$(top_srcdir) $(GPGME_CFLAGS) $(SODIUM_CFLAGS)

lib_LTLIBRARIES =
libjcryptincludedir = $(includedir)/jlib-$(JLIB_RELEASE)/jlib/crypt
libjcryptinclude_HEADERS =

# ristretto255, and the signatures and proofs that are made of it.
if HAVE_SODIUM
lib_LTLIBRARIES += libjcrypt.la
libjcryptinclude_HEADERS += curve.hh groth.hh schnorr.hh
endif

libjcrypt_la_SOURCES = curve.cc groth.cc schnorr.cc
libjcrypt_la_LDFLAGS = -version-info $(LIBJ_SO_VERSION) -release $(JLIB_RELEASE) -no-undefined
libjcrypt_la_LIBADD = $(top_builddir)/jlib/util/libjutil.la $(SODIUM_LIBS)

# OpenPGP. By itself, or whatever wants the other one would load GPGME.
if HAVE_GPGME
lib_LTLIBRARIES += libjgpg.la
libjcryptinclude_HEADERS += gpg.hh
endif

libjgpg_la_SOURCES = gpg.cc
libjgpg_la_LDFLAGS = -version-info $(LIBJ_SO_VERSION) -release $(JLIB_RELEASE) -no-undefined
libjgpg_la_LIBADD = $(GPGME_LIBS)
