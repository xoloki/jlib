/* -*- mode: C++ c-basic-offset: 4  -*-
 *
 * Copyright (c) 2000 Joey Yandle <xoloki@gmail.com>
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

#ifndef JLIB_SYS_PROXYSTREAM_HH
#define JLIB_SYS_PROXYSTREAM_HH

#include <jlib/sys/socketstream.hh>
#include <jlib/util/http.hh>
#include <jlib/util/util.hh>

#include <openssl/ssl.h>

#include <istream>
#include <sstream>

namespace jlib {
namespace sys {

template< typename charT, typename traitT = std::char_traits<charT> >
class basic_proxybuf : public basic_socketbuf<charT,traitT> {
public:
    typedef charT 					            char_type;
    typedef traitT 					            traits_type;
    typedef typename traits_type::int_type 		int_type;
    typedef typename traits_type::pos_type 		pos_type;
    typedef typename traits_type::off_type 		off_type;
    
    static const unsigned int BUF_SIZE = 1024;
    
    basic_proxybuf(const std::string& host, u_int port,
                   const std::string& phost, u_int pport,
                   double timeout = -1, double io_timeout = 0,
                   const std::shared_ptr<cutoff>& cut = nullptr)
        : basic_socketbuf<charT,traitT>(phost,pport,timeout,io_timeout,address_check(),cut),
        m_proxy_host(host),
        m_proxy_port(port)
    {
        open_proxy();
    }
    
    virtual ~basic_proxybuf() {
        if(getenv("JLIB_SYS_SOCKET_DEBUG"))
            std::cerr << "basic_proxybuf::~basic_proxybuf()"<<std::endl;
        this->close();
    }
    
protected:
    void open_proxy() {
        std::ostringstream os, con;

        os << m_proxy_host << ":" << m_proxy_port;
        con << "CONNECT " << os.str() << " HTTP/1.1\r\n"
            << "Host: " << os.str() << "\r\n"
            << "\r\n";

        const std::string connect(con.str());

        if(getenv("JLIB_SYS_PROXY_DEBUG"))
            std::cerr << connect << std::flush;

        this->sputn(connect.data(), connect.length());

        // this->sync(), not sync().
        //
        // basic_socketbuf is a dependent base, so unqualified lookup does not
        // find its members -- and there is a ::sync() in <unistd.h>, which
        // takes no arguments, returns void, and flushes the machine's
        // filesystem buffers.  So this compiled, called that, and never sent
        // the request.  The proxy support has never worked; the line above it
        // gets this->sputn right, so someone knew and missed one.
        this->sync();

        // The whole of the response head, to the blank line, read and parsed
        // by util::http.
        //
        // This used to be twenty lines here: read until two '\n' have gone by,
        // then find(' ') and look at the character after it.  Two things were
        // wrong with the version before *that* -- it threw the head away, so a
        // proxy sending headers of its own (most do: Proxy-agent, Connection)
        // left the rest of them in the stream to be read as protocol data, and
        // a refused tunnel was indistinguishable from a granted one.  Both were
        // fixed here, and then the same reader had to be written again for the
        // HTTP client, which is one too many.
        //
        // An istream over this streambuf, because read_head() takes a stream
        // and this *is* the stream -- nothing is copied, and there is no second
        // buffer to get out of step with the first.
        std::istream is(this);

        util::http::Response answer;

        try {
            // A 2xx answer to CONNECT has no body whatever its fields say
            // (9110 9.3.6): what follows the blank line is the tunnel.  Saying
            // so here means a Content-Length the proxy had no business sending
            // cannot make anything try to read one.
            answer = util::http::parse_head(util::http::read_head(is), true);
        }
        catch(util::http::error& e) {
            throw typename basic_socketbuf<charT,traitT>::exception(
                std::string("the proxy's answer to CONNECT: ") + e.what());
        }

        if(getenv("JLIB_SYS_PROXY_DEBUG"))
            std::cerr << answer.status() << " " << answer.reason() << std::endl;

        // RFC 9110 9.3.6: any 2xx means the tunnel is up, and anything else
        // means it is not.  "HTTP/1.1 200 Connection established".
        if(!answer.ok()) {
            std::ostringstream why;

            why << "the proxy refused CONNECT: " << answer.status()
                << " " << answer.reason();

            throw typename basic_socketbuf<charT,traitT>::exception(why.str());
        }
    }

    std::string m_proxy_host;
    uint m_proxy_port;
};
        
template<typename charT, typename traitT=std::char_traits<charT> >
class basic_proxystream : public basic_socketstream<charT,traitT> {
public:
    basic_proxystream()
        : basic_socketstream<charT,traitT>()
    {}
    
    basic_proxystream(const std::string& host, unsigned int port,
                      const std::string& phost, u_int pport,
                      double timeout = -1, double io_timeout = 0,
                      const std::shared_ptr<cutoff>& cut = nullptr)
        : basic_socketstream<charT,traitT>()
    {
        this->m_buf=new basic_proxybuf<charT,traitT>(host,port,phost,pport,timeout,io_timeout,cut);
        this->init(this->m_buf);
    }
            
    void open(const std::string& host, unsigned int port,
              const std::string& phost, u_int pport) 
    {
        if(this->m_buf != 0)
            delete this->m_buf;
        this->m_buf=new basic_proxybuf<charT,traitT>(host,port,phost,pport);
        this->init(this->m_buf);
    }

};
    
    typedef basic_proxystream< char, std::char_traits<char> > proxystream;
        
}
}


#endif // JLIB_SYS_PROXYSTREAM_HH
