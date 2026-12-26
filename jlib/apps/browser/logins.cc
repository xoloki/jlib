/* -*- mode: C++ c-basic-offset: 4 -*-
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
 */

#include <jlib/apps/browser/logins.hh>

#include <jlib/sys/keychain.hh>

namespace jlib {
namespace apps {
namespace browser {

namespace {

class in_keychain : public net::cookies::keeper {
public:
    std::vector<std::string> sites() override { return m_all.names(); }

    std::string get(const std::string& site) override { return m_all.get(site).value_or(""); }
    void put(const std::string& site, const std::string& what) override { m_all.put(site, what); }
    void forget(const std::string& site) override { m_all.forget(site); }

private:
    sys::keychain m_all{"jynx"};
};

}

std::shared_ptr<net::cookies::keeper> logins() {
    return sys::keychain::there() ? std::make_shared<in_keychain>() : nullptr;
}

}
}
}
