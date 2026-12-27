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

#include <jlib/apps/browser/typing.hh>

#include <jlib/apps/harness/input.hh>
#include <jlib/apps/harness/terminal.hh>

namespace jlib {
namespace apps {
namespace browser {

void edit(int c, std::string& s, std::size_t& at) {
    const auto cut = [&](std::size_t from) {
        s.erase(from, at - from);
        at = from;
    };

    const auto before = [&] {
        std::size_t i = at;
        while(i > 0 && (s[--i] & 0xc0) == 0x80) {}
        return i;
    };

    const auto after = [&] {
        std::size_t i = at;
        if(i < s.size()) i++;
        while(i < s.size() && (s[i] & 0xc0) == 0x80) i++;
        return i;
    };

    switch(c) {
    case terminal::BACKSPACE: case 127: case 8: cut(before()); break;
    case terminal::DELETE: s.erase(at, after() - at); break;
    case terminal::LEFT: case 2: at = before(); break;
    case terminal::RIGHT: case 6: at = after(); break;
    case terminal::HOME: case 1: at = 0; break;
    case terminal::END: case 5: at = s.size(); break;
    case terminal::WORD_LEFT: at = juanaco::word_left(s, at); break;
    case terminal::WORD_RIGHT: at = juanaco::word_right(s, at); break;
    case terminal::WORD_RUBOUT: cut(juanaco::word_left(s, at)); break;
    case 23: cut(juanaco::rubout_left(s, at)); break;
    case 21: cut(0); break;
    case 11: s.erase(at); break;

    default:
        if(c >= 32 && c < 256) s.insert(at++, 1, char(c));
    }
}

}
}
}
