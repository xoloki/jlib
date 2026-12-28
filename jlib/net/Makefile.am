AM_CPPFLAGS = -I$(top_srcdir) $(OPENSSL_CFLAGS) \
              -DJLIB_RELEASE_STRING=\"$(JLIB_RELEASE)\"

lib_LTLIBRARIES = libjnet.la
libjnet_la_SOURCES = Email.cc Pop3.cc Imap4.cc net.cc \
                     address.cc imap_response.cc smtp.cc compose.cc http.cc http_server.cc oauth.cc \
                     websocket.cc web.cc cookies.cc packed_cache.hh
libjnet_la_LDFLAGS = -version-info $(LIBJ_SO_VERSION) -release $(JLIB_RELEASE) -no-undefined
libjnet_la_LIBADD = $(top_builddir)/jlib/sys/libjsys.la \
                    $(top_builddir)/jlib/util/libjutil.la \
                    $(top_builddir)/jlib/crypt/libjcrypt.la \
                    $(OPENSSL_LIBS) $(PTHREAD_LIBS)

libjnetincludedir = $(includedir)/jlib-$(JLIB_RELEASE)/jlib/net
libjnetinclude_HEADERS = Pop3.hh Email.hh Imap4.hh net.hh address.hh rfc5322.hh \
                         imap_response.hh rfc3501.hh smtp.hh compose.hh http.hh http_server.hh oauth.hh \
                         websocket.hh web.hh cookies.hh
