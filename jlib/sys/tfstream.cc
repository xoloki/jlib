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

#include <jlib/sys/tfstream.hh>

#include <cerrno>
#include <cstdlib>
#include <cstring>

#include <sys/stat.h>
#include <sys/types.h>
#include <fcntl.h>
#include <unistd.h>

const std::string BASE_PATH = "/tmp";

namespace {

/** Give the owner these bits, which the umask may have taken. */
void allow(const std::string& path, mode_t bits) {
    struct stat st;

    if(!stat(path.c_str(), &st) && (st.st_mode & bits) != bits)
        chmod(path.c_str(), (st.st_mode & 07777) | bits);
}

}

namespace jlib {
    namespace sys {

        tfstream::tfstream() : std::fstream()// m_file.c_str(),std::ios_base::in | std::ios_base::out | std::ios_base::trunc )
        {
            const char* tmp = std::getenv("TMPDIR");
            m_dir = std::string(tmp ? tmp : BASE_PATH.c_str()) + "/.jlibXXXXXX";

            // Makes a directory of a name nobody can guess, mode 0700.
            if(!mkdtemp(m_dir.data())) {
                const std::string why = std::strerror(errno);
                throw exception("couldn't create a directory "+m_dir+": "+why);
            }

            allow(m_dir, S_IRWXU);
            m_file = m_dir + "/file";

            open(m_file.c_str(),std::ios_base::in | std::ios_base::out | std::ios_base::trunc );

            if(!is_open()) {
                // The destructor does not run for this.
                unlink(m_file.c_str());
                rmdir(m_dir.c_str());
                throw exception("couldn't open "+m_file);
            }

            // For whoever opens it again by its path.
            allow(m_file, S_IRUSR | S_IWUSR);
        }

        tfstream::~tfstream() {
            unlink(m_file.c_str());
            rmdir(m_dir.c_str());
        }

        long tfstream::size() {
            struct stat mystat;
            stat(m_file.c_str(), &mystat);
            return mystat.st_size;
        }

        stfstream::~stfstream() {
            unsigned int sz = size();
            if(sz > 0) {
                char* buf = new char[sz];
                for(unsigned int i=0;i<10;i++) {
                    std::memset(buf,i,sz);
                    this->seekp(0,std::ios_base::beg);
                    this->write(buf,sz);
                }
                delete [] buf;
            }
        }
        
    }
}

