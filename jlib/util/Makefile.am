AM_CPPFLAGS = -I$(top_srcdir) $(JSONC_CFLAGS)

lib_LTLIBRARIES = libjutil.la
libjutil_la_SOURCES = abnf.cc jinja.cc MimeType.cc util.cc dates.cc xml.cc \
                      URL.cc Headers.cc conf.cc json.cc content_type.cc http.cc \
                      encoded_word.cc html.cc html_tree.cc html_entities.hh css.cc css_style.cc page.cc encoding.cc encoding_labels.hh deflate.cc inflate.cc image.cc image_jpeg.cc image_webp.cc image_vp8.cc
libjutil_la_LDFLAGS = -version-info $(LIBJ_SO_VERSION) -release $(JLIB_RELEASE) -no-undefined
libjutil_la_LIBADD = $(top_builddir)/jlib/sys/libjsys.la $(JSONC_LIBS) $(ICONV_LIBS)

libjutilincludedir = $(includedir)/jlib-$(JLIB_RELEASE)/jlib/util
libjutilinclude_HEADERS = abnf.hh jinja.hh MimeType.hh util.hh dates.hh xml.hh \
                          URL.hh Headers.hh conf.hh json.hh \
                          content_type.hh rfc2045.hh rfc5322.hh http.hh \
                          encoded_word.hh rfc2047.hh rfc3986.hh rfc9110.hh rfc9112.hh \
                          utf8.hh utf8_width.hh html.hh css.hh page.hh encoding.hh deflate.hh inflate.hh image.hh

# Between image_webp.cc and image_vp8.cc, and for nobody else.
noinst_HEADERS = image_vp8.hh

# Each writes the header it is named after; see the file.
EXTRA_DIST = html_entities.py utf8_width.py encoding_labels.py
