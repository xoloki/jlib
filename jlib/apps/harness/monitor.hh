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

#ifndef JLIB_APPS_HARNESS_MONITOR_HH
#define JLIB_APPS_HARNESS_MONITOR_HH

/**
 * @file monitor.hh
 *
 * Commands that run for as long as juanaco does, and whose output wakes a model
 * that is idle (#591): a review was filed, something elsewhere has ended.
 *
 * **Each line that one prints is an event**, and those that come close together
 * are one prompt, since each prompt sends the whole conversation. An empty line
 * is none, so that a script can find out whether anybody is still there by
 * writing one.
 *
 * ## Whose words they are
 *
 * What a monitor prints is made of what others wrote, a file's name to begin
 * with. So a model is told that it is not the user, between two lines that the
 * text cannot know, as a page from the web is. And that is advice: what holds is
 * that nothing is allowed for having come of one. It is no answer to a question
 * and it changes no rule.
 *
 * ## What it may do
 *
 * It watches, so it is run as a command that only reads is (#543), where there
 * is a sandbox: it changes nothing and has no network. What it is to see outside
 * of the project is opened by `sandbox-read`. The command is the user's own, but
 * a script that it names may be one that a model can write to.
 *
 * ## Between two sessions
 *
 * What came while nobody watched would be news to nobody. So up to when a model
 * has been told is kept, and given to the command as `JUANACO_SINCE`, in seconds
 * as `date +%s` has them. `tools/monitor/new-files.sh` goes by it.
 */

#include <jlib/apps/harness/sandbox.hh>

#include <chrono>
#include <deque>
#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace monitor {

/** `monitor = reviews sh watch.sh DIR`: a name, and a command with no shell. */
struct spec {
    std::string name;
    std::vector<std::string> argv;
};

/** @return what is wrong with it, or empty */
std::string parse(const std::string& text, spec& into);

struct event {
    std::string from;   ///< the monitor's name
    std::string text;   ///< a line, with nothing in it that a terminal obeys
};

/** `reviews: a line`, as it is shown. */
std::string spell(const event& e);

/** What a model is given for them. @param dropped how many more there were */
std::string prompt(const std::vector<event>& events, std::size_t dropped);

/** Whether `text` is what prompt() made, and if so the lines in it. */
bool made(const std::string& text, std::vector<std::string>& lines);

/** What a prompt is called: itself, or the first event in one of these. */
std::string title(const std::string& text);

class watchers {
public:
    typedef std::chrono::steady_clock clock;

    /**
     * @param all  one for each, by its name
     * @param root the project, where they are run
     * @param how  what is closed to them; the rest is seen to here
     * @param dir  where to keep up to when a model was told, made if need be;
     *             empty for nowhere
     */
    watchers(const std::vector<spec>& all, const std::string& root, const sandbox::manner& how, const std::string& dir);

    /** Ends them all. */
    ~watchers();

    watchers(const watchers&) = delete;
    watchers& operator=(const watchers&) = delete;

    /**
     * Start it, unless it is running.
     *
     * **One of each for a project**: with another juanaco there two would hear
     * the same, and both would set to work on it.
     *
     * @return why not, or empty
     */
    std::string start(const std::string& name);

    /** End it. @return why not, or empty */
    std::string stop(const std::string& name);

    /** What has come since, to be shown: events, and that one has ended. To be
     *  called several times a second. */
    std::vector<std::string> look();

    /** Whether there is something for a model, and nothing more has come for a
     *  moment. */
    bool ready() const;

    std::size_t waiting() const { return m_waiting.size() + m_dropped; }

    /** What prompt() makes of all that waits, which then does not; and that a
     *  model has been told up to now is kept. */
    std::string take();

    /** A line for each: what it is, and how it does. */
    std::vector<std::string> describe() const;

    bool empty() const { return m_all.empty(); }

private:
    struct one;

    one* find(const std::string& name) const;

    std::vector<std::unique_ptr<one> > m_all;
    std::string m_root, m_dir;
    sandbox::manner m_how;
    std::deque<event> m_waiting;
    std::size_t m_dropped = 0;
    clock::time_point m_last;
};

}
}
}

#endif // JLIB_APPS_HARNESS_MONITOR_HH
