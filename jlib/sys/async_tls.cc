/* -*- mode: C++ c-basic-offset: 4  -*-
 *
 * Copyright (c) 2026 Joey Yandle <xoloki@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * SPDX-License-Identifier: Apache-2.0
 *
 */
#include <jlib/sys/async_tls.hh>
#include <jlib/sys/sys.hh>

#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

#include <sstream>

namespace jlib {
namespace sys {

namespace {

/**
 * Whatever OpenSSL has to say about the last failure on this thread.
 *
 * @param err errno as it was right after the call, or 0 if it was not kept
 */
std::string why(SSL* ssl, const std::string& what, int ret, int err = 0) {
    std::ostringstream o;

    o << what << " failed";

    switch(SSL_get_error(ssl, ret)) {
    case SSL_ERROR_ZERO_RETURN: o << ": the connection was closed";      break;
    case SSL_ERROR_SYSCALL:
        o << ": an I/O error";
        if(err != 0) o << ", " << std::strerror(err);
        break;
    case SSL_ERROR_SSL:         o << ": a protocol error";               break;
    default: break;
    }

    unsigned long e;
    char buf[128];

    while((e = ERR_get_error()) != 0) {
        ERR_error_string_n(e, buf, sizeof buf);

        o << "; " << buf;
    }

    return o.str();
}

/**
 * Whether a write failed since there is nobody at the other end any more.
 *
 * One that times out is a client whose laptop was shut. It could be the network
 * of the server, and then it is all of them at once.
 */
bool gone(int err) {
#ifdef __APPLE__
    // What macOS says of a socket that is just being taken down.
    if(err == EPROTOTYPE) return true;
#endif
    return err == ECONNRESET || err == EPIPE || err == ETIMEDOUT;
}

}

/** The reader half.  Its whole content is the loop in want(). */
class tls_reader : public async_reader {
public:
    explicit tls_reader(async_tls& t) : m_tls(t) {}

    task<bool> fill() {
        if(m_closed) co_return false;

        for(;;) {
            ERR_clear_error();

            // **Tried first, not after a wait.**  SSL_read answers out of the
            // SSL's own plaintext buffer when there is any, so the "does the
            // SSL hold data the reactor cannot see" question never has to be
            // asked separately -- and SSL_pending is never called.
            const int n = SSL_read(m_tls.m_ssl, buf(), int(buf_size()));

            if(n > 0) {
                filled(static_cast<std::size_t>(n));

                co_return true;
            }

            const int e = SSL_get_error(m_tls.m_ssl, n);

            if(e == SSL_ERROR_ZERO_RETURN) {
                // close_notify: the peer finished and said so, which is a
                // clean end and distinguishable from a truncation.
                ended();

                co_return false;
            }

            if(e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                if(!co_await m_tls.want(e, "SSL_read")) co_return false;

                continue;
            }

            ended();

            co_return false;
        }
    }

private:
    async_tls& m_tls;
};

/** The writer half. */
class tls_writer : public async_writer {
public:
    explicit tls_writer(async_tls& t) : m_tls(t) {}

    using async_writer::write;

    task<void> write(const char* data, std::size_t n) {
        std::size_t sent = 0;

        while(sent < n) {
            ERR_clear_error();

            // SSL_MODE_ENABLE_PARTIAL_WRITE is off, so this writes all of what
            // it is given or none -- and after WANT_WRITE OpenSSL requires the
            // **same buffer and the same length** on the retry, which is why
            // the arguments are recomputed from `sent` and not advanced by a
            // partial count.  sslstream.hh's sync() carries the same note.
            // See async_fd_writer::write, which has had this since it was
            // written: the plain half was guarded and the TLS half was not.
            // Around the call and no more, as there: it is of this thread, which
            // does something else while this waits.
            int took, err = 0;

            {
                sigpipe_guard guard;

                errno = 0;
                took = SSL_write(m_tls.m_ssl, data + sent, int(n - sent));
                err = errno;
            }

            if(took > 0) {
                sent += static_cast<std::size_t>(took);

                continue;
            }

            const int e = SSL_get_error(m_tls.m_ssl, took);

            if(e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
                if(!co_await m_tls.want(e, "SSL_write")) {
                    // `closed`, not `exception`: the peer went away. Until
                    // #438 this was the base type, and jhttpd sorted it by
                    // text -- against a pattern written for async_writer's
                    // wording, "octets *were* still to be written". One word
                    // apart, so it missed and was logged as a server failure.
                    throw async_tls::closed(
                        "the peer closed with " + std::to_string(n - sent) +
                        " octets still to be written");
                }

                continue;
            }

            // close_notify, which the read path above treats as a clean end
            // and says so. A write cannot end quietly -- the octets did not
            // go, and the caller has to know -- but it is still the peer
            // finishing properly rather than anything failing here.
            //
            // So is one that drops the connection without a word, as a browser
            // does whose tab is closed (#691).
            //
            // Any other SYSCALL and SSL fall through to `exception` and stay at
            // error, which is the point of distinguishing them: this must not
            // become a blanket demotion of everything async_tls can throw.
            if(e == SSL_ERROR_ZERO_RETURN || (e == SSL_ERROR_SYSCALL && gone(err)))
                throw async_tls::closed(why(m_tls.m_ssl, "SSL_write", took, err));

            throw async_tls::exception(why(m_tls.m_ssl, "SSL_write", took, err));
        }

        co_return;
    }

private:
    async_tls& m_tls;
};

async_tls::async_tls(reactor& r, int fd, const std::string& verify_host,
                     cancel_token t)
    : m_reactor(r), m_fd(fd), m_token(t), m_verify_host(verify_host)
{
    // A client with no context of its own still gets one per connection, as
    // the blocking path does -- see the note in tls.hh about SSL_CERT_FILE
    // being read when the context is built.
    m_ctx = tls_context::client();

    set_nonblocking();

    m_reader.reset(new tls_reader(*this));
    m_writer.reset(new tls_writer(*this));
}

async_tls::async_tls(reactor& r, int fd, tls_server_t, tls_context ctx,
                     cancel_token t)
    : m_reactor(r), m_fd(fd), m_token(t), m_ctx(std::move(ctx)), m_accept(true)
{
    if(m_ctx.empty()) throw exception("a server handshake with no certificate");

    set_nonblocking();

    m_reader.reset(new tls_reader(*this));
    m_writer.reset(new tls_writer(*this));
}

async_tls::~async_tls() {
    if(m_ssl != 0) SSL_free(m_ssl);

    // Put the descriptor back as it was found.  This does not own it -- it
    // neither opened nor closes it -- so leaving it non-blocking would be a
    // side effect on somebody else's descriptor.
    if(m_saved_flags != -1) ::fcntl(m_fd, F_SETFL, m_saved_flags);
}

void async_tls::set_nonblocking() {
    const int flags = ::fcntl(m_fd, F_GETFL, 0);

    if(flags == -1) throw exception("could not read the descriptor's flags");

    m_saved_flags = flags;

    if(::fcntl(m_fd, F_SETFL, flags | O_NONBLOCK) == -1)
        throw exception("could not make the descriptor non-blocking");
}

task<bool> async_tls::want(int ssl_error, const char* what) {
    // WANT_WRITE on a read is not a mistake: a TLS 1.2 renegotiation or a
    // 1.3 KeyUpdate makes a read produce protocol output.
    const reactor::event_type e =
        ssl_error == SSL_ERROR_WANT_WRITE ? reactor::WRITE : reactor::READ;

    (void)what;

    co_await until_ready(m_reactor, m_fd, e, m_token);

    co_return true;
}

task<void> async_tls::handshake() {
    if(m_up) co_return;

    ERR_clear_error();

    try { m_ssl = m_ctx.new_ssl(); }
    catch(tls_context::exception& e) { throw exception(e.what()); }

    if(SSL_set_fd(m_ssl, m_fd) != 1)
        throw exception(why(m_ssl, "SSL_set_fd", 0));

    if(!m_accept && !m_verify_host.empty()) {
        // The same verification the blocking path does, and for the same
        // reason: verifying the chain without checking the name accepts any
        // valid certificate from any server the trust store covers.
        try { expect_host(m_ssl, m_verify_host); }
        catch(tls_context::exception& e) { throw exception(e.what()); }
    }

    for(;;) {
        ERR_clear_error();

        int r, err = 0;

        {
            sigpipe_guard guard;

            errno = 0;
            r = m_accept ? SSL_accept(m_ssl) : SSL_connect(m_ssl);
            err = errno;
        }

        if(r == 1) {
            m_up = true;

            co_return;
        }

        const int e = SSL_get_error(m_ssl, r);

        if(e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            co_await want(e, m_accept ? "SSL_accept" : "SSL_connect");

            continue;
        }

        throw exception(why(m_ssl, m_accept ? "SSL_accept" : "SSL_connect", r, err));
    }
}

async_reader& async_tls::reader() { return *m_reader; }

async_writer& async_tls::writer() { return *m_writer; }

task<void> async_tls::shutdown() {
    if(m_ssl == 0 || !m_up) co_return;

    for(;;) {
        ERR_clear_error();

        int r;

        {
            sigpipe_guard guard;

            r = SSL_shutdown(m_ssl);
        }

        // 1 is a complete two-way shutdown; 0 means ours went out and the
        // peer's has not come back, which is enough -- waiting for theirs is
        // what hangs on a peer that has already gone.
        if(r >= 0) co_return;

        const int e = SSL_get_error(m_ssl, r);

        if(e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            co_await want(e, "SSL_shutdown");

            continue;
        }

        co_return;
    }
}

}
}
