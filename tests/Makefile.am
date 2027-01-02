# Public jlib headers include <sodium.h>, <openssl/*.h> and
# <json.h> directly, so anything compiling against them needs those -I flags.
AM_CPPFLAGS = -I$(top_srcdir) \
	$(GPGME_CFLAGS) $(SODIUM_CFLAGS) $(OPENSSL_CFLAGS) $(JSONC_CFLAGS) $(PORTAUDIO_CFLAGS)

EXTRA_DIST = audio_test.hh certificate.hh confined.hh mailserver.hh unstuff.hh httpserver.hh keychain.hh packed.hh pty.hh sanitized.hh vt.hh \
             scripted.hh jinja_templates.py html5lib wpt css-parsing-tests css-browser image

JSYS_LA   = $(top_builddir)/jlib/sys/libjsys.la
JUTIL_LA  = $(top_builddir)/jlib/util/libjutil.la
JAI_LA    = $(top_builddir)/jlib/ai/libjai.la
# Nothing where it is not built, so that whoever links one of these without a
# need of it is not what keeps a build without it from working.
if HAVE_SODIUM
JCRYPT_LA = $(top_builddir)/jlib/crypt/libjcrypt.la
else
JCRYPT_LA =
endif
if HAVE_GPGME
JGPG_LA = $(top_builddir)/jlib/crypt/libjgpg.la
else
JGPG_LA =
endif
JNET_LA   = $(top_builddir)/jlib/net/libjnet.la
JMEDIA_LA = $(top_builddir)/jlib/media/libjmedia.la
JX_LA     = $(top_builddir)/jlib/x/libjx.la

# These play real audio, so they skip themselves when the host has no output
# device rather than failing on a headless machine.
if HAVE_PORTAUDIO
MEDIA_TESTS = media_datastream_test \
              media_notestream_test \
              media_player_test \
              media_wavfile_test \
              media_audiofile_test \
              media_wavstream_test \
              sys_ringbuffer_test \
              math_lookat_test \
              media_voice_test \
              media_source_test \
              media_wavetable_test \
              media_mixer_test \
              media_sampler_test \
              media_playlist_test \
              media_live_test
endif

# Exits 77 by itself when there is a gpgme and no gpg for it to use.
if HAVE_GPGME
GPG_TESTS = crypt_gpg_test app_jgpg_test
endif

# The ristretto255 tests, gated because libsodium is optional.
if HAVE_SODIUM
CURVE_TESTS = crypt_curve_test crypt_schnorr_test crypt_groth_test app_jcurve_test
endif

# x_window_test needs a live display, so it is gated rather than being an
# unconditional member of TESTS as it used to be.
if HAVE_X
X_TESTS = x_window_test
endif

# Metal is macOS-only and needs a GPU, so it is gated the same way.  The test
# itself also exits 77 if there is no device, which covers a machine that has
# the frameworks and no hardware.
if HAVE_METAL
METAL_TESTS    = metal_gemm_test metal_tensor_test metal_hyper_test
METAL_CPPFLAGS = -DHAVE_METAL
METAL_LA       = $(top_builddir)/jlib/metal/libjmetal.la $(METAL_LIBS)
else
METAL_CPPFLAGS =
METAL_LA       =
endif

# sys_pty_test is both halves of itself: run with --child it is the curses
# program, and with no arguments it is the test that drives one through a pty.
# So it needs curses, and is gated where jalpaca is.
if HAVE_CURSES
CURSES_TESTS = sys_pty_test app_juanaco_test app_browse_test app_jicama_test
endif

TESTS = \
	tests_vt_test \
	math_test \
	math_value_test \
	math_plot_alloc_test \
	math_dump_test \
	ai_neural_test \
	ai_backend_test \
	ai_transformer_test \
	ai_gguf_test \
	ai_gguf_bounds_test \
	ai_engine_test \
	ai_anthropic_test \
	ai_openai_test \
	ai_model_test \
	ai_tokenizer_test \
	ai_sampler_test \
	ai_chat_test \
	app_jchat_test \
	math_object_test \
	tensor_test \
\
	net_address_test \
	net_nesting_test \
	net_email_received_test \
	net_email_depth_test \
	net_protocol_test \
	net_imap_test \
	net_imap_async_test \
	net_imap_sasl_test \
	net_imap_replies_test \
	net_smtp_test \
	net_compose_test \
	net_authentication_test \
	net_http_test \
	net_web_test \
	net_cookies_test \
	sys_address_test \
	sys_box_test \
	sys_keychain_test \
	sys_cutoff_test \
	sys_password_test \
	net_websocket_test \
	net_http_server_test \
	net_http_async_server_test \
	net_http_keepalive_test \
	net_http_connection_test \
	net_http_redirect_test \
	net_http_routing_test \
	net_http_auth_test \
	net_http_ratelimit_test \
	net_http_hostile_test \
	net_http_fuzz_test \
	app_jhttpd_test \
	app_jhttpd_run_test \
	net_http_files_test \
	net_packed_cache_test \
	util_deflate_test \
	sys_relay_test \
	net_oauth_test \
	net_oauth_authorize_test \
	net_http_live_test \
	net_imap_live_test \
	sys_proxy_live_test \
	net_mime_test \
	net_same_address_test \
 \
	sys_sync_test \
	sys_servent_test \
	sys_run_test \
	sys_stream_test \
	sys_hardened_test \
	sys_socket_test \
	sys_sigpipe_test \
	sys_tls_sigpipe_test \
	sys_tls_server_test \
	sys_tls_host_test \
	sys_async_tls_test \
	sys_server_test \
	sys_async_server_test \
	sys_reactor_test \
	sys_process_test \
	sys_task_test \
 \
	util_test \
	util_codec_test \
	util_dates_test \
	util_url_test \
	util_rfc2047_test \
	util_headers_test \
	util_xml_test \
	util_html_test \
	util_html_tree_test \
	util_css_test \
	util_page_test \
	util_encoding_test \
	util_image_test \
	util_json_test \
	util_http_test \
	util_http_async_test \
	util_conf_test util_abnf_test \
	util_jinja_test \
	util_abnf_compile_test \
	util_utf8_test \
	app_fetch_test \
	app_lend_test \
	app_monitor_test \
	app_skill_test \
	app_input_test \
	app_jcode_test \
	app_markup_test \
	app_rules_test \
	app_bwrap_test \
	app_sandbox_test \
	app_undo_test \
	app_warm_test \
	app_session_test \
	app_settings_test \
	app_colours_test \
	app_keeping_test \
	app_setup_test \
	app_jcode_run_test \
	app_jynx_run_test \
	app_version_test \
	app_man_test \
	app_mail_test \
	app_letter_test \
	app_sender_test \
	app_saving_test \
	app_writing_test \
	app_account_live_test \
	app_jmail_test \
	app_reader_test \
	app_jicuna_test \
	$(GPG_TESTS) \
	$(X_TESTS) \
	$(METAL_TESTS) \
	$(MEDIA_TESTS) \
	$(CURVE_TESTS) \
	$(CURSES_TESTS) \
	app_jneural_test

check_PROGRAMS = $(TESTS)

# Drives the built program through a pty, so it needs no curses itself --
# only the harness header.  JUANACO overrides the path when it is not where
# the build puts it.
#
# It links jlib because of scripted.hh: the endpoint juanaco is pointed at is
# a real sys::server speaking the real wire format, which is the whole of why
# a client test against it is worth anything.
app_juanaco_test_SOURCES = app_juanaco_test.cc pty.hh sandboxed.hh vt.hh scripted.hh
app_juanaco_test_LDADD   = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) \
                           $(JSYS_LA)

# The screen model the pty tests read through, tested on its own (#485). No
# curses and no pty: it feeds vt.hh bytes and checks what a terminal would show.
tests_vt_test_SOURCES = tests_vt_test.cc vt.hh

sys_pty_test_SOURCES  = sys_pty_test.cc pty.hh
sys_pty_test_CPPFLAGS = $(AM_CPPFLAGS) $(CURSES_CFLAGS)
sys_pty_test_LDADD    = $(CURSES_LIBS)

media_datastream_test_SOURCES = media_datastream_test.cc
media_datastream_test_LDADD   = $(JMEDIA_LA) $(JSYS_LA)
media_notestream_test_SOURCES = media_notestream_test.cc
media_notestream_test_LDADD   = $(JMEDIA_LA) $(JSYS_LA)
media_player_test_SOURCES     = media_player_test.cc
media_player_test_LDADD       = $(JMEDIA_LA) $(JSYS_LA)
media_wavfile_test_SOURCES    = media_wavfile_test.cc
media_wavfile_test_LDADD      = $(JMEDIA_LA) $(JSYS_LA)
media_audiofile_test_SOURCES  = media_audiofile_test.cc
media_audiofile_test_LDADD    = $(JMEDIA_LA) $(JSYS_LA)

media_wavstream_test_SOURCES  = media_wavstream_test.cc
media_wavstream_test_LDADD    = $(JMEDIA_LA) $(JSYS_LA)

sys_ringbuffer_test_SOURCES   = sys_ringbuffer_test.cc
sys_ringbuffer_test_LDADD     = $(JSYS_LA)

math_lookat_test_SOURCES      = math_lookat_test.cc
math_lookat_test_LDADD        = $(JSYS_LA)

sys_sigpipe_test_SOURCES      = sys_sigpipe_test.cc
sys_sigpipe_test_LDADD        = $(JSYS_LA)

sys_tls_sigpipe_test_SOURCES  = sys_tls_sigpipe_test.cc
sys_tls_sigpipe_test_LDADD    = $(JSYS_LA) $(OPENSSL_LIBS)

media_voice_test_SOURCES      = media_voice_test.cc
media_voice_test_LDADD        = $(JMEDIA_LA) $(JSYS_LA)

media_source_test_SOURCES     = media_source_test.cc
media_source_test_LDADD       = $(JMEDIA_LA) $(JSYS_LA)

media_wavetable_test_SOURCES  = media_wavetable_test.cc
media_wavetable_test_LDADD    = $(JMEDIA_LA) $(JSYS_LA)

media_mixer_test_SOURCES      = media_mixer_test.cc
media_mixer_test_LDADD        = $(JMEDIA_LA) $(JSYS_LA)

media_sampler_test_SOURCES    = media_sampler_test.cc
media_sampler_test_LDADD      = $(JMEDIA_LA) $(JUTIL_LA) $(JSYS_LA)

media_playlist_test_SOURCES   = media_playlist_test.cc
media_playlist_test_LDADD     = $(JMEDIA_LA) $(JUTIL_LA) $(JSYS_LA)

media_live_test_SOURCES       = media_live_test.cc
media_live_test_LDADD         = $(JMEDIA_LA) $(JUTIL_LA) $(JSYS_LA)

net_address_test_SOURCES        = net_address_test.cc
net_address_test_LDADD          = $(JNET_LA) $(JUTIL_LA)
net_nesting_test_SOURCES        = net_nesting_test.cc
net_nesting_test_LDADD          = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

net_email_received_test_SOURCES = net_email_received_test.cc
net_email_received_test_LDADD   = $(JNET_LA)
net_mime_test_SOURCES           = net_mime_test.cc
net_mime_test_LDADD             = $(JNET_LA) $(JUTIL_LA)

sys_proxy_live_test_SOURCES     = sys_proxy_live_test.cc
sys_proxy_live_test_LDADD       = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_imap_live_test_SOURCES      = net_imap_live_test.cc
net_imap_live_test_LDADD        = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_imap_async_test_SOURCES = net_imap_async_test.cc feed.hh
net_imap_async_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

net_imap_test_SOURCES           = net_imap_test.cc
net_imap_test_LDADD             = $(JNET_LA) $(JUTIL_LA)

net_http_live_test_SOURCES      = net_http_live_test.cc
net_http_live_test_LDADD        = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_oauth_authorize_test_SOURCES = net_oauth_authorize_test.cc
net_oauth_authorize_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_oauth_test_SOURCES          = net_oauth_test.cc
net_oauth_test_LDADD            = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_async_server_test_SOURCES = net_http_async_server_test.cc certificate.hh
net_http_async_server_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

sys_relay_test_SOURCES = sys_relay_test.cc
sys_relay_test_LDADD   = $(JSYS_LA)

util_dates_test_SOURCES         = util_dates_test.cc
util_dates_test_LDADD           = $(JUTIL_LA)

util_deflate_test_SOURCES = util_deflate_test.cc
util_deflate_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

net_packed_cache_test_SOURCES = net_packed_cache_test.cc
net_packed_cache_test_LDADD   = $(PTHREAD_LIBS)

net_http_files_test_SOURCES = net_http_files_test.cc
net_http_files_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_redirect_test_SOURCES = net_http_redirect_test.cc
net_http_redirect_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_routing_test_SOURCES = net_http_routing_test.cc
net_http_routing_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_auth_test_SOURCES = net_http_auth_test.cc
net_http_auth_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_ratelimit_test_SOURCES = net_http_ratelimit_test.cc
net_http_ratelimit_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_hostile_test_SOURCES = net_http_hostile_test.cc
net_http_hostile_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_fuzz_test_SOURCES = net_http_fuzz_test.cc
net_http_fuzz_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_jhttpd_run_test_SOURCES = app_jhttpd_run_test.cc certificate.hh
app_jhttpd_run_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

app_jhttpd_test_SOURCES  = app_jhttpd_test.cc
app_jhttpd_test_CPPFLAGS = $(AM_CPPFLAGS) $(PWHASH_CPPFLAGS)
app_jhttpd_test_LDADD    = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) \
                           $(OPENSSL_LIBS) $(SODIUM_LIBS)

net_http_connection_test_SOURCES = net_http_connection_test.cc certificate.hh
net_http_connection_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_keepalive_test_SOURCES = net_http_keepalive_test.cc certificate.hh
net_http_keepalive_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_server_test_SOURCES    = net_http_server_test.cc
net_http_server_test_LDADD      = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_websocket_test_SOURCES = net_websocket_test.cc
net_websocket_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_http_test_SOURCES           = net_http_test.cc
net_http_test_LDADD             = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_imap_sasl_test_SOURCES      = net_imap_sasl_test.cc
net_imap_sasl_test_LDADD        = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_imap_replies_test_SOURCES   = net_imap_replies_test.cc
net_imap_replies_test_LDADD     = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_smtp_test_SOURCES           = net_smtp_test.cc certificate.hh smtpserver.hh
net_smtp_test_LDADD             = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_compose_test_SOURCES        = net_compose_test.cc
net_compose_test_LDADD          = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

net_authentication_test_SOURCES = net_authentication_test.cc
net_authentication_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

net_protocol_test_SOURCES       = net_protocol_test.cc
net_protocol_test_LDADD         = $(JNET_LA) $(JUTIL_LA)


net_same_address_test_SOURCES   = net_same_address_test.cc
net_same_address_test_LDADD     = $(JNET_LA)

net_email_depth_test_SOURCES     = net_email_depth_test.cc
net_email_depth_test_LDADD       = $(JNET_LA)

sys_box_test_SOURCES            = sys_box_test.cc confined.hh
sys_box_test_LDADD              = $(JSYS_LA)

sys_keychain_test_SOURCES       = sys_keychain_test.cc confined.hh keychain.hh
sys_keychain_test_LDADD         = $(JSYS_LA)

sys_run_test_SOURCES            = sys_run_test.cc
sys_run_test_LDADD              = $(JSYS_LA) $(JUTIL_LA)

sys_stream_test_SOURCES         = sys_stream_test.cc
sys_stream_test_LDADD           = $(JSYS_LA)

sys_sync_test_SOURCES = sys_sync_test.cc
sys_sync_test_LDADD   = $(JSYS_LA)


sys_servent_test_SOURCES = sys_servent_test.cc
sys_servent_test_LDADD   = $(JSYS_LA)

# Linked as a library's user is, and it looks at the libraries too.
sys_hardened_test_SOURCES = sys_hardened_test.cc
sys_hardened_test_CXXFLAGS = $(PIE_CXXFLAGS)
sys_hardened_test_LDFLAGS = $(PIE_LDFLAGS)
sys_hardened_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

sys_socket_test_SOURCES = sys_socket_test.cc
# OPENSSL_LIBS since the silent-server handshake test uses sslstream.  macOS
# resolved it transitively through libjsys; gcc with --as-needed does not, so
# this failed only in the container.
sys_socket_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

sys_async_tls_test_SOURCES = sys_async_tls_test.cc certificate.hh feed.hh
sys_async_tls_test_LDADD   = $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

sys_tls_host_test_SOURCES = sys_tls_host_test.cc certificate.hh
sys_tls_host_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

sys_tls_server_test_SOURCES = sys_tls_server_test.cc
sys_tls_server_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

sys_task_test_SOURCES = sys_task_test.cc feed.hh
sys_task_test_LDADD   = $(JSYS_LA)

sys_reactor_test_SOURCES  = sys_reactor_test.cc feed.hh
sys_reactor_test_CPPFLAGS = $(AM_CPPFLAGS) $(REACTOR_CPPFLAGS)

sys_process_test_SOURCES = sys_process_test.cc
sys_process_test_LDADD   = $(JSYS_LA)
sys_reactor_test_LDADD    = $(JSYS_LA)

sys_async_server_test_SOURCES = sys_async_server_test.cc certificate.hh
sys_async_server_test_LDADD   = $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

sys_server_test_SOURCES = sys_server_test.cc
sys_server_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

util_json_test_SOURCES = util_json_test.cc
util_json_test_LDADD   = $(JUTIL_LA) $(JSYS_LA) $(JSONC_LIBS)

util_http_async_test_SOURCES = util_http_async_test.cc feed.hh
util_http_async_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

util_http_test_SOURCES = util_http_test.cc
util_http_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

util_test_SOURCES = util_test.cc
util_test_LDADD   = $(JUTIL_LA)


util_rfc2047_test_SOURCES       = util_rfc2047_test.cc
util_rfc2047_test_LDADD         = $(JUTIL_LA)

util_url_test_SOURCES           = util_url_test.cc
util_url_test_LDADD             = $(JUTIL_LA)


util_codec_test_SOURCES         = util_codec_test.cc
util_codec_test_LDADD           = $(JUTIL_LA)


util_headers_test_SOURCES = util_headers_test.cc
util_headers_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)
util_jinja_test_SOURCES = util_jinja_test.cc jinja_templates.hh
util_jinja_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

util_conf_test_SOURCES = util_conf_test.cc
util_conf_test_LDADD   = $(JUTIL_LA)
util_abnf_test_SOURCES = util_abnf_test.cc
util_abnf_test_LDADD   = $(JUTIL_LA)

util_abnf_compile_test_SOURCES = util_abnf_compile_test.cc
util_abnf_compile_test_LDADD   = $(JUTIL_LA)

util_xml_test_SOURCES = util_xml_test.cc
util_xml_test_LDADD   = $(JUTIL_LA)

util_html_test_SOURCES = util_html_test.cc
util_html_test_LDADD   = $(JUTIL_LA) $(JSYS_LA) $(JSONC_LIBS)

util_html_tree_test_SOURCES = util_html_tree_test.cc
util_html_tree_test_LDADD   = $(JUTIL_LA)

util_css_test_SOURCES = util_css_test.cc
util_css_test_LDADD   = $(JUTIL_LA) $(JSYS_LA) $(JSONC_LIBS)

util_page_test_SOURCES = util_page_test.cc
util_page_test_LDADD   = $(JUTIL_LA)

net_cookies_test_SOURCES = net_cookies_test.cc
net_cookies_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

net_web_test_SOURCES = net_web_test.cc httpserver.hh
net_web_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

sys_cutoff_test_SOURCES = sys_cutoff_test.cc
sys_cutoff_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

sys_password_test_SOURCES = sys_password_test.cc
sys_password_test_LDADD   = $(JSYS_LA)

sys_address_test_SOURCES = sys_address_test.cc
sys_address_test_LDADD   = $(JSYS_LA) $(OPENSSL_LIBS)

# What jynx shows and where somebody is in it, which knows of no terminal.
app_reader_test_SOURCES = app_reader_test.cc $(top_srcdir)/jlib/apps/browser/pictures.cc \
                          $(top_srcdir)/jlib/apps/browser/reader.cc
app_reader_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

# jynx on a terminal of its own.  JYNX overrides the path, as JUANACO does.
app_browse_test_SOURCES = app_browse_test.cc certificate.hh confined.hh httpserver.hh keychain.hh pty.hh vt.hh
app_browse_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_mail_test_SOURCES = app_mail_test.cc $(top_srcdir)/jlib/apps/mail/account.cc \
                        $(top_srcdir)/jlib/apps/mail/message.cc $(top_srcdir)/jlib/apps/mail/parts.cc
app_mail_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_account_live_test_SOURCES = app_account_live_test.cc certificate.hh mailserver.hh $(top_srcdir)/jlib/apps/mail/account.cc
app_account_live_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_writing_test_SOURCES = app_writing_test.cc $(top_srcdir)/jlib/apps/mail/writing.cc $(top_srcdir)/jlib/apps/mail/letter.cc $(top_srcdir)/jlib/apps/mail/sender.cc \
                           $(top_srcdir)/jlib/apps/mail/message.cc $(top_srcdir)/jlib/apps/mail/parts.cc $(top_srcdir)/jlib/apps/browser/pictures.cc
app_writing_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_saving_test_SOURCES = app_saving_test.cc $(top_srcdir)/jlib/apps/mail/saving.cc $(top_srcdir)/jlib/apps/mail/message.cc $(top_srcdir)/jlib/apps/mail/parts.cc
app_saving_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_letter_test_SOURCES = app_letter_test.cc $(top_srcdir)/jlib/apps/mail/account.cc $(top_srcdir)/jlib/apps/mail/letter.cc $(top_srcdir)/jlib/apps/mail/sender.cc \
                          $(top_srcdir)/jlib/apps/mail/listing.cc $(top_srcdir)/jlib/apps/mail/message.cc $(top_srcdir)/jlib/apps/mail/parts.cc \
                          $(top_srcdir)/jlib/apps/browser/pictures.cc $(top_srcdir)/jlib/apps/browser/reader.cc
app_letter_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_sender_test_SOURCES = app_sender_test.cc $(top_srcdir)/jlib/apps/mail/account.cc $(top_srcdir)/jlib/apps/mail/message.cc \
                          $(top_srcdir)/jlib/apps/mail/parts.cc $(top_srcdir)/jlib/apps/mail/sender.cc
app_sender_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_jicama_test_SOURCES = app_jicama_test.cc certificate.hh httpserver.hh imapserver.hh keychain.hh pty.hh vt.hh
app_jicama_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_jmail_test_SOURCES = app_jmail_test.cc certificate.hh confined.hh mailserver.hh
app_jmail_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

app_version_test_SOURCES  = app_version_test.cc
app_version_test_CPPFLAGS = $(AM_CPPFLAGS) -DJLIB_TEST_VERSION='"$(PACKAGE_VERSION)"'
app_version_test_LDADD    = $(JSYS_LA)

app_man_test_SOURCES  = app_man_test.cc
app_man_test_CPPFLAGS = $(AM_CPPFLAGS) -DJLIB_TEST_MAN='"$(top_srcdir)/docs/man"'
app_man_test_LDADD    = $(JSYS_LA)

app_jynx_run_test_SOURCES = app_jynx_run_test.cc httpserver.hh pty.hh
app_jynx_run_test_LDADD   = $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

util_image_test_SOURCES = util_image_test.cc
util_image_test_LDADD   = $(JUTIL_LA) $(OPENSSL_LIBS)

util_encoding_test_SOURCES = util_encoding_test.cc
util_encoding_test_LDADD   = $(JUTIL_LA)

x_window_test_SOURCES = x_window_test.cc
x_window_test_LDADD   = $(JX_LA)

math_test_SOURCES = math_test.cc
math_test_LDADD   = $(JUTIL_LA)

math_value_test_SOURCES = math_value_test.cc
math_value_test_LDADD   = $(JUTIL_LA)

math_plot_alloc_test_SOURCES = math_plot_alloc_test.cc
math_plot_alloc_test_LDADD   = $(JUTIL_LA)

math_dump_test_SOURCES = math_dump_test.cc
math_dump_test_LDADD   = $(JUTIL_LA)

ai_neural_test_SOURCES = ai_neural_test.cc
ai_neural_test_LDADD   = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

app_jneural_test_SOURCES = app_jneural_test.cc
app_jneural_test_LDADD   = $(JUTIL_LA) $(JSYS_LA)

math_object_test_SOURCES = math_object_test.cc
math_object_test_LDADD   = $(JUTIL_LA)

tensor_test_SOURCES = tensor_test.cc
tensor_test_LDADD   = $(JUTIL_LA)

crypt_curve_test_SOURCES = crypt_curve_test.cc
crypt_curve_test_LDADD   = $(JUTIL_LA) $(JCRYPT_LA) $(SODIUM_LIBS)

crypt_schnorr_test_SOURCES = crypt_schnorr_test.cc
crypt_schnorr_test_LDADD   = $(JUTIL_LA) $(JCRYPT_LA) $(SODIUM_LIBS)

crypt_groth_test_SOURCES = crypt_groth_test.cc
crypt_groth_test_LDADD   = $(JUTIL_LA) $(JCRYPT_LA) $(SODIUM_LIBS)
app_jcurve_test_SOURCES  = app_jcurve_test.cc
app_jcurve_test_LDADD    = $(JSYS_LA)

crypt_gpg_test_SOURCES = crypt_gpg_test.cc gpghome.hh
crypt_gpg_test_LDADD   = $(JGPG_LA) $(GPGME_LIBS)

app_jgpg_test_SOURCES = app_jgpg_test.cc gpghome.hh
app_jgpg_test_LDADD   = $(JGPG_LA) $(JSYS_LA) $(GPGME_LIBS)

metal_gemm_test_SOURCES = metal_gemm_test.cc
metal_gemm_test_LDADD   = $(top_builddir)/jlib/metal/libjmetal.la $(METAL_LIBS)

metal_tensor_test_SOURCES = metal_tensor_test.cc
metal_tensor_test_LDADD   = $(top_builddir)/jlib/metal/libjmetal.la $(JUTIL_LA) $(JSYS_LA) $(METAL_LIBS)

metal_hyper_test_SOURCES = metal_hyper_test.cc
metal_hyper_test_LDADD   = $(top_builddir)/jlib/metal/libjmetal.la $(METAL_LIBS)

app_jchat_test_SOURCES  = app_jchat_test.cc
app_jchat_test_LDADD    = $(JSYS_LA)

# Header-only, and deliberately so: the rule about where a character ends is
# testable with no terminal, where the drawing it feeds is not.
util_utf8_test_SOURCES  = util_utf8_test.cc

# The edit format, with no model and no network: recorded replies in, a temp
# tree out (#265).  jcode.cc is compiled into the test rather than a library
# because jcode is an app, and this is the same arrangement jicuna.hh has.
app_jcode_test_SOURCES  = app_jcode_test.cc sandboxed.hh $(top_srcdir)/jlib/apps/harness/jcode.cc \
                          $(top_srcdir)/jlib/apps/harness/listing.cc \
                          $(top_srcdir)/jlib/apps/harness/rules.cc \
                          $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc
app_jcode_test_CPPFLAGS = $(AM_CPPFLAGS)
# jcode::parse reads tool calls out of a reply now (#316), so it needs
# ai::openai and therefore libjai.
app_jcode_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

# What juanaco takes for Markdown in a reply (#507), built in as jcode.cc is.
app_markup_test_SOURCES  = app_markup_test.cc $(top_srcdir)/jlib/apps/harness/markup.cc
app_markup_test_CPPFLAGS = $(AM_CPPFLAGS)

# What a model may do (#519), as a table of rules and answers.
app_rules_test_SOURCES  = app_rules_test.cc $(top_srcdir)/jlib/apps/harness/rules.cc
app_rules_test_CPPFLAGS = $(AM_CPPFLAGS)

# What bwrap is told, on a system that need not have it.
app_bwrap_test_SOURCES  = app_bwrap_test.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/rules.cc
app_bwrap_test_CPPFLAGS = $(AM_CPPFLAGS)

# What a build can get at (#520), tried by a program that is run both ways.
app_sandbox_test_SOURCES  = app_sandbox_test.cc $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc \
                            $(top_srcdir)/jlib/apps/harness/rules.cc
app_sandbox_test_CPPFLAGS = $(AM_CPPFLAGS)
# None: it is copied, and run where the ones of this build are not to be seen.
app_sandbox_test_LDADD    =

# A page from the web, for a model to read (#518).
app_fetch_test_SOURCES  = app_fetch_test.cc certificate.hh httpserver.hh $(top_srcdir)/jlib/apps/harness/fetch.cc \
                          $(top_srcdir)/jlib/apps/harness/jcode.cc $(top_srcdir)/jlib/apps/harness/listing.cc \
                          $(top_srcdir)/jlib/apps/harness/rules.cc $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc
app_fetch_test_CPPFLAGS = $(AM_CPPFLAGS)
app_fetch_test_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(OPENSSL_LIBS)

# A program that is lent a token, from inside of a sandbox (#580).
app_lend_test_SOURCES  = app_lend_test.cc $(top_srcdir)/jlib/apps/harness/jcode.cc \
                         $(top_srcdir)/jlib/apps/harness/listing.cc $(top_srcdir)/jlib/apps/harness/rules.cc \
                         $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc
app_lend_test_CPPFLAGS = $(AM_CPPFLAGS)
app_lend_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

# What Tab makes of a line (#541).
app_input_test_SOURCES  = app_input_test.cc $(top_srcdir)/jlib/apps/harness/input.cc
app_input_test_CPPFLAGS = $(AM_CPPFLAGS)

# Instructions that are loaded when they are for something (#532).
app_skill_test_SOURCES  = app_skill_test.cc $(top_srcdir)/jlib/apps/harness/skill.cc $(top_srcdir)/jlib/apps/harness/jcode.cc \
                          $(top_srcdir)/jlib/apps/harness/listing.cc $(top_srcdir)/jlib/apps/harness/rules.cc \
                          $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc
app_skill_test_CPPFLAGS = $(AM_CPPFLAGS)
app_skill_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

# What is watched while juanaco runs (#591).
app_monitor_test_SOURCES  = app_monitor_test.cc $(top_srcdir)/jlib/apps/harness/monitor.cc \
                            $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/rules.cc
app_monitor_test_CPPFLAGS = $(AM_CPPFLAGS)
app_monitor_test_LDADD    = $(JUTIL_LA) $(JSYS_LA)

# A project as it was before a prompt changed it, and back to that (#577).
app_undo_test_SOURCES  = app_undo_test.cc $(top_srcdir)/jlib/apps/harness/undo.cc
app_undo_test_CPPFLAGS = $(AM_CPPFLAGS)
app_undo_test_LDADD    = $(JSYS_LA)

# What a server has in its cache, kept for longer than it keeps it (#548).
app_warm_test_SOURCES  = app_warm_test.cc scripted.hh $(top_srcdir)/jlib/apps/harness/warm.cc
app_warm_test_CPPFLAGS = $(AM_CPPFLAGS)
app_warm_test_LDADD    = $(JAI_LA) $(JNET_LA) $(JCRYPT_LA) $(JUTIL_LA) $(JSYS_LA)

# Where juanaco keeps its sessions (#503).  A turn is stored as ai::openai
# writes one, so it needs libjai.
app_session_test_SOURCES  = app_session_test.cc $(top_srcdir)/jlib/apps/harness/session.cc \
                            $(top_srcdir)/jlib/apps/harness/monitor.cc $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc \
                            $(top_srcdir)/jlib/apps/harness/rules.cc
app_session_test_CPPFLAGS = $(AM_CPPFLAGS)
app_session_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

# What a setting may be, and what a request carries because of it (#511, #521).
app_settings_test_SOURCES  = app_settings_test.cc $(top_srcdir)/jlib/apps/harness/settings.cc $(top_srcdir)/jlib/apps/harness/colours.cc \
                             $(top_srcdir)/jlib/apps/harness/rules.cc \
                             $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc \
                             $(top_srcdir)/jlib/apps/harness/monitor.cc
app_settings_test_CPPFLAGS = $(AM_CPPFLAGS)
app_settings_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

# What juanaco is drawn in, and that it can be read (#531).
app_colours_test_SOURCES  = app_colours_test.cc $(top_srcdir)/jlib/apps/harness/colours.cc
app_colours_test_CPPFLAGS = $(AM_CPPFLAGS)

# Which server juanaco's key is for (#704).
app_keeping_test_SOURCES  = app_keeping_test.cc $(top_srcdir)/jlib/apps/harness/keeping.cc $(top_srcdir)/jlib/apps/harness/settings.cc \
                            $(top_srcdir)/jlib/apps/harness/colours.cc $(top_srcdir)/jlib/apps/harness/rules.cc \
                            $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc \
                            $(top_srcdir)/jlib/apps/harness/monitor.cc
app_keeping_test_CPPFLAGS = $(AM_CPPFLAGS)
app_keeping_test_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

# What a first start writes, and what it makes of what is typed (#663).
app_setup_test_SOURCES  = app_setup_test.cc scripted.hh $(top_srcdir)/jlib/apps/harness/setup.cc $(top_srcdir)/jlib/apps/harness/keeping.cc $(top_srcdir)/jlib/apps/harness/settings.cc \
                            $(top_srcdir)/jlib/apps/harness/colours.cc $(top_srcdir)/jlib/apps/harness/rules.cc \
                            $(top_srcdir)/jlib/apps/harness/sandbox.cc $(top_srcdir)/jlib/apps/harness/bwrap.cc $(top_srcdir)/jlib/apps/harness/lend.cc \
                            $(top_srcdir)/jlib/apps/harness/monitor.cc
app_setup_test_CPPFLAGS = $(AM_CPPFLAGS)
app_setup_test_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA)

# jcode end to end: the program, against a scripted endpoint, with no model.
app_jcode_run_test_SOURCES = app_jcode_run_test.cc scripted.hh
app_jcode_run_test_LDADD   = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) \
                             $(JSYS_LA)

# jicuna's endpoint with a fake engine: the real server, the real client, the
# real wire format, and a scripted model (#236).
app_jicuna_test_SOURCES  = app_jicuna_test.cc
app_jicuna_test_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
app_jicuna_test_LDADD    = $(JAI_LA) $(JNET_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

ai_chat_test_SOURCES  = ai_chat_test.cc
ai_chat_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_sampler_test_SOURCES  = ai_sampler_test.cc
ai_sampler_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_tokenizer_test_SOURCES  = ai_tokenizer_test.cc llama3_tokens.hh llama3_splits.hh \
                             gemma_tokens.hh \
                             qwen_splits.hh qwen_tokens.hh
ai_tokenizer_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_model_test_SOURCES  = ai_model_test.cc reference_logits.hh
ai_model_test_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
ai_model_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

ai_anthropic_test_SOURCES = ai_anthropic_test.cc scripted.hh
ai_anthropic_test_LDADD = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)
ai_openai_test_SOURCES  = ai_openai_test.cc
ai_openai_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_engine_test_SOURCES  = ai_engine_test.cc
ai_engine_test_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
ai_engine_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

ai_gguf_test_SOURCES  = ai_gguf_test.cc  kquant_values.hh
ai_gguf_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_gguf_bounds_test_SOURCES  = ai_gguf_bounds_test.cc
ai_gguf_bounds_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA)

ai_transformer_test_SOURCES  = ai_transformer_test.cc confined.hh
ai_transformer_test_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
ai_transformer_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)

ai_backend_test_SOURCES  = ai_backend_test.cc confined.hh
ai_backend_test_CPPFLAGS = $(AM_CPPFLAGS) $(METAL_CPPFLAGS)
ai_backend_test_LDADD    = $(JAI_LA) $(JUTIL_LA) $(JSYS_LA) $(METAL_LA)
