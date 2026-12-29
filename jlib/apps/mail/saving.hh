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

#ifndef JLIB_APPS_MAIL_SAVING_HH
#define JLIB_APPS_MAIL_SAVING_HH

#include <string>

namespace jlib {
namespace apps {
namespace mail {

/**
 * The name of a file, out of what a mail calls it.
 *
 * Whoever sent it chose that. So there is no directory in it, it is neither
 * hidden nor an option of some program, there is nothing in it that a terminal
 * obeys or that turns text around, and what kind of file it says it is can be
 * seen at its end.
 *
 * @param type "image/png", for one that has no name
 */
std::string file_name(const std::string& called, const std::string& type = "");

/**
 * Put some bytes in a file that was not there. If there is one of that name
 * this is "name (2).pdf", or the next that is free.
 *
 * It is for its owner alone and is no program. macOS is told that it came from
 * somewhere else, as it is by a browser, and looks at it before it opens it.
 *
 * @param directory is made if there is none
 * @param name      of file_name()
 * @return its name, with the directory
 * @throws std::runtime_error, and there is no file then
 */
std::string save(const std::string& directory, const std::string& name, const std::string& bytes);

}
}
}

#endif // JLIB_APPS_MAIL_SAVING_HH
