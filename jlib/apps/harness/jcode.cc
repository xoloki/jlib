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

#include <jlib/apps/harness/jcode.hh>
#include <jlib/apps/harness/listing.hh>

#include <jlib/util/json.hh>
#include <climits>
#include <jlib/sys/sys.hh>

#include <jlib/util/util.hh>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <unordered_map>

#include <limits.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

namespace jlib {
namespace apps {
namespace jcode {

namespace {

/** Longer than any name a model means, and shorter than a paragraph. */
const std::size_t NAME_LIMIT = 250;

/**
 * The filename both prompts show when there is no real one to show (#465).
 *
 * **A model copies it.** Measured: shown this as the example and given one
 * file in a subdirectory, Qwen2.5-Coder-7B wrote `path/to/filename.cc`
 * verbatim in nine hunk replies of ten -- for `ringbuffer.hh` as well -- and
 * every one was refused for its name. So the prompt shows the real file
 * instead when exactly one was sent, and clean() knows this one for what it
 * is when the prompt still had to show it.
 */
const std::string PLACEHOLDER = "path/to/filename.cc";

/** Its directory, which a model sends back in front of a real name. */
const std::string PLACEHOLDER_DIR = "path/to/";

/**
 * The prompt's example, or the name in it: `path/to/filename.cc`, and the
 * same with no directory or another extension, because a model adapts the
 * one and drops the other. Only ever asked of a name no file sent has.
 */
bool placeholder(const std::string& name) {
    std::string rest = name;

    if(rest.compare(0, PLACEHOLDER_DIR.size(), PLACEHOLDER_DIR) == 0)
        rest = rest.substr(PLACEHOLDER_DIR.size());

    if(rest.compare(0, 8, "filename") != 0) return false;

    return rest.size() == 8 ||
           (rest[8] == '.' && rest.find('/') == std::string::npos);
}

/** Whether a line is a fence: three or more backticks, or three tildes. */
bool fenced(const std::string& line, std::string& info) {
    const std::string s = util::trim(line);

    std::size_t n = 0;

    const char c = s.empty() ? '\0' : s[0];

    if(c != '`' && c != '~') return false;

    while(n < s.size() && s[n] == c) n++;

    if(n < 3) return false;

    // ```cpp on an opening fence; a closing one carries nothing, but models
    // put things there too and it costs nothing to ignore them.
    info = util::trim(s.substr(n));

    return true;
}

/**
 * Whether a fence's own language contradicts the file it would be written to.
 *
 * **The model said both things**: ```sh on the fence and, by omission, a `.c`
 * file. One of them is wrong and it is not jcode's job to decide which -- but
 * it is jcode's job not to write a shell snippet over a source file, which is
 * what happened (#364): forty-one lines of C became one line of `make`,
 * because an illustration was the last fenced block in the reply.
 *
 * **Narrow on purpose.** Only a *recognised* language against a *recognised*
 * extension can disagree. An info string nobody here knows, or none at all,
 * says nothing and stays lenient -- models fence source with no info string
 * constantly and that has to keep working.
 *
 * The table is what has actually been seen rather than a survey of Markdown:
 * shells and build output because that is what a model illustrates a command
 * with, and the source languages because those are what it would overwrite.
 */
bool fence_contradicts(const std::string& info, const std::string& name) {
    if(info.empty()) return false;

    // A fence may carry more than a language -- ```c title=x -- and the
    // language is the first word.
    std::string lang = util::trim(info);

    const std::string::size_type sp = lang.find_first_of(" \t");

    if(sp != std::string::npos) lang = lang.substr(0, sp);

    for(std::size_t i = 0; i < lang.size(); i++)
        lang[i] = char(std::tolower((unsigned char)lang[i]));

    const std::string::size_type dot = name.find_last_of('.');

    if(dot == std::string::npos) return false;     // no extension to disagree

    std::string ext = name.substr(dot + 1);

    for(std::size_t i = 0; i < ext.size(); i++)
        ext[i] = char(std::tolower((unsigned char)ext[i]));

    struct { const char* lang; const char* exts; } known_langs[] = {
        { "sh",         "sh bash zsh" },
        { "bash",       "sh bash" },
        { "zsh",        "sh zsh" },
        { "shell",      "sh bash zsh" },
        { "console",    "sh bash zsh" },
        { "session",    "sh bash zsh" },
        { "make",       "mk" },
        { "makefile",   "mk" },
        { "diff",       "diff patch" },
        { "patch",      "diff patch" },
        { "json",       "json" },
        { "yaml",       "yaml yml" },
        { "yml",        "yaml yml" },
        { "xml",        "xml" },
        { "python",     "py" },
        { "py",         "py" },
        { "c",          "c h" },
        { "cpp",        "cc cpp cxx hh hpp h" },
        { "c++",        "cc cpp cxx hh hpp h" },
        { "cc",         "cc cpp cxx hh hpp h" },
        { "objc",       "m h" },
        { "objcpp",     "mm hh h" },
    };

    for(const auto& k : known_langs) {
        if(lang != k.lang) continue;

        // Recognised language: does the extension appear in its set?
        const std::string set = std::string(" ") + k.exts + " ";

        return set.find(" " + ext + " ") == std::string::npos;
    }

    return false;     // a language nobody here knows says nothing
}

/**
 * The name a model meant, and what had to be assumed to get there.
 *
 * Every strip here is a model failure aider recorded first; each one appends
 * to `why` so that the caller can see what was decided on its behalf.
 */
std::string clean(std::string name, const std::vector<std::string>& known,
                  std::vector<std::string>& why)
{
    const std::string raw = name;

    name = util::trim(name);

    // **filename.cc** -- markdown bold, which a model adds when it is being
    // helpful about structure.
    if(name.size() > 2 && name.front() == '*' && name.back() == '*') {
        while(!name.empty() && name.front() == '*') name.erase(0, 1);
        while(!name.empty() && name.back() == '*') name.pop_back();

        why.push_back("the filename was in bold: " + raw);
    }

    // `filename.cc` -- inline code, ditto.
    if(name.size() > 1 && name.front() == '`' && name.back() == '`') {
        while(!name.empty() && name.front() == '`') name.erase(0, 1);
        while(!name.empty() && name.back() == '`') name.pop_back();

        why.push_back("the filename was in backticks: " + raw);
    }

    // # filename.cc -- a heading.
    if(!name.empty() && name.front() == '#') {
        while(!name.empty() && name.front() == '#') name.erase(0, 1);

        name = util::trim(name);

        why.push_back("the filename was a heading: " + raw);
    }

    // filename.cc: -- the model introducing it rather than naming it.
    if(!name.empty() && name.back() == ':') {
        name.pop_back();

        why.push_back("the filename ended in a colon: " + raw);
    }

    name = util::trim(name);

    // **A line with a space in it, before a fence, is prose.**
    //
    // Models narrate between blocks -- "Sorry, better:" was the line that
    // caught this -- and the last line before a fence is then a sentence
    // rather than a name. Taking it produced an edit to a file called
    // "Sorry, better", which is worse than declining: the caller sees a
    // plausible-looking result and the real target is untouched.
    //
    // A filename with a space in it does exist, so an exact match against
    // something that was sent wins over the heuristic. Nothing else does.
    if(name.find_first_of(" \t") != std::string::npos &&
       std::find(known.begin(), known.end(), name) == known.end())
    {
        // The strips that led here described a filename that is not one, so
        // they would only mislead.  The reason it was dropped is the guess
        // worth keeping, and the caller gets that from the fallback below.
        why.clear();

        return std::string();
    }

    // A paragraph is not a filename.  aider draws this line at 250 and the
    // number matters less than having one.
    if(name.size() > NAME_LIMIT) {
        why.push_back("a line of " + std::to_string(name.size()) +
                      " characters before a fence is prose, not a filename");

        return std::string();
    }

    if(name.empty() || std::find(known.begin(), known.end(), name) != known.end())
        return name;

    // **The prompt's own example, sent back whole** (#465). There is no such
    // file, and with only one file sent there is no question which was
    // meant; with several there is, and the name is left to match nothing.
    if(placeholder(name)) {
        if(known.size() == 1) {
            why.push_back("\"" + name + "\" is the name in the prompt's "
                          "example, not a file; only one file was sent: " +
                          known[0]);

            return known[0];
        }

        return name;
    }

    // **Or its directory, in front of a real name.** Shown `path/to/`, a
    // model sends it back: `path/to/hello.cc` for a file at the root, and
    // measured, `path/to/quant.hh` for `jlib/ai/quant.hh`.
    std::string rest = name;

    const bool example = rest.compare(0, PLACEHOLDER_DIR.size(),
                                      PLACEHOLDER_DIR) == 0;

    if(example) rest = rest.substr(PLACEHOLDER_DIR.size());

    // **And the end of a path that was sent**, whole components at a time:
    // `quant.hh` or `ai/quant.hh` for `jlib/ai/quant.hh`, never `i/quant.hh`,
    // and only when one file ends that way. This took the basename alone
    // and compared it against the paths sent, which is why `path/to/quant.hh`
    // was refused: every path sent had a directory in front.
    //
    // **What is deliberately not done** is the other half of what that rule
    // did: take a basename behind *any* directory. `src/hello.cc` for
    // `hello.cc` became `hello.cc` -- and `src/hello.cc` may be the file the
    // model means to create. Only `path/to/` is known to be no directory at
    // all.
    std::vector<std::string> ends;

    for(const std::string& k : known)
        if(k == rest ||
           (k.size() > rest.size() && k[k.size() - rest.size() - 1] == '/' &&
            k.compare(k.size() - rest.size(), rest.size(), rest) == 0))
            ends.push_back(k);

    if(ends.size() != 1) return name;

    if(example)
        why.push_back("\"" + PLACEHOLDER_DIR + "\" is the directory in the "
                      "prompt's example, not a real one; took \"" + ends[0] +
                      "\", the file sent whose path ends \"" + rest + "\"");
    else
        why.push_back("no file called \"" + name + "\" was sent; took \"" +
                      ends[0] + "\", the one file sent whose path ends that way");

    return ends[0];
}

}

std::vector<std::string> reply::guesses() const {
    std::vector<std::string> all;

    for(const edit& e : edits)
        for(const std::string& g : e.guesses) all.push_back(e.name + ": " + g);

    return all;
}

// ---------------------------------------------------------------- the prompt

namespace {

/**
 * The worst bytes-per-token ratio measured, which is the safe one.
 *
 * TinyLlama's 32k vocabulary on jlib's densest header (math/matrix.hh) --
 * every other pairing tried was looser, so every other pairing is
 * over-estimated by this, which is the direction that does not lose the head
 * of a conversation.  See the note on estimate_tokens().
 */
const double BYTES_PER_TOKEN = 2.80;

}

double bytes_per_token() { return BYTES_PER_TOKEN; }

std::size_t estimate_tokens(const std::string& text) {
    if(text.empty()) return 0;

    // Rounded up: a fragment of a token is a token.
    return std::size_t(double(text.size()) / BYTES_PER_TOKEN) + 1;
}

std::string system_prompt(const std::vector<tool>& tools, format want,
                          const std::string& example, bool markup)
{
    // The real file when there is one to show, because the example is what
    // a model copies (#465); see PLACEHOLDER.
    const std::string shown = example.empty() ? PLACEHOLDER : example;

    // **Registering a tool is not the same as telling the model it has one.**
    //
    // Measured: with read_file and search registered but unmentioned here, a
    // model asked about a header it had not been given answered "Please
    // provide the contents of util.h" -- which is the rule three lines below
    // doing exactly what it says. The template renders the tool list, and the
    // instructions still won.
    std::string asking;

    if(!tools.empty()) {
        asking = "\nYou can ask for what you need before answering. Rather "
                 "than asking the user for a file or for where something is "
                 "defined, call one of these and then answer with what it "
                 "told you: ";

        for(std::size_t i = 0; i < tools.size(); i++)
            asking += (i ? ", " : "") + tools[i].name;

        // **The markup is named here because the model's own is not stable.**
        //
        // Measured against Qwen2.5-Coder-7B at Q4_K_M: asked with no system
        // turn it answers `<function_call>` inside a fenced xml block; asked
        // with the one above it answers bare JSON and no markers at all. Its
        // template asked for `<tool_call>` in both cases.
        //
        // Bare JSON is the one thing that cannot be accepted by the reader:
        // jcode sends whole files, so a reply containing a .json file would
        // have it read as a call and swallowed out of the content. Naming the
        // markup is the half of the contract this end controls -- the same
        // arrangement as the filename-and-fence rules above, and for the same
        // reason.
        if(!markup) asking += ".\n";
        else asking += ".\n\nTo call one, answer with exactly this and nothing "
                  "else:\n\n<tool_call>\n{\"name\": \"the tool\", "
                  "\"arguments\": {\"...\": \"...\"}}\n</tool_call>\n";
    }

    // Deliberately close to what aider asks for, because that is the format
    // jicuna was verified against end to end and the one models have been
    // trained on the shape of.  What differs is that this says what happens
    // when the rules are broken, since parse() is the other half of it and a
    // model told the consequence has a chance of avoiding it.
    if(want == format::hunks)
        return
            "You are a careful programmer working on an existing codebase.\n"
            "\n"
            "When you change a file you MUST answer with search and replace "
            "blocks, in this format and no other:\n"
            "\n" +
            shown + "\n"
            "<<<<<<< SEARCH\n"
            "the lines exactly as they are now\n"
            "=======\n"
            "what they should be instead\n"
            ">>>>>>> REPLACE\n"
            "\n"
            "- the filename goes on a line of its own, exactly as it was "
            "given to you\n"
            "- **the SEARCH text must be character for character what is in "
            "the file now**, including indentation: it is looked for, not "
            "interpreted, and a block that does not match is not applied\n"
            "- give enough lines for the SEARCH text to appear exactly once "
            "in the file; a block that matches twice is not applied either\n"
            "- use one block per change, and as many blocks as you need\n"
            "- do not return the whole file, and do not abbreviate with "
            "\"...\": only the lines you are changing\n"
            "- to make a new file, use one block with nothing in SEARCH and "
            "all of the file below the =======\n"
            "- if a change is not needed, or the request is unclear, say so "
            "in prose and return no blocks at all\n" + asking;

    return
        "You are a careful programmer working on an existing codebase.\n"
        "\n"
        "When you change a file you MUST return its entire new contents, in "
        "this format and no other:\n"
        "\n" +
        shown + "\n"
        "```\n"
        "the whole file, from its first line to its last\n"
        "```\n"
        "\n"
        "- the filename goes on a line of its own, exactly as it was given to "
        "you: no bold, no backticks, no heading, no trailing colon, and no "
        "path you were not given\n"
        "- the fence is three backticks, alone on its line\n"
        "- never abbreviate with \"...\" or \"rest of file unchanged\": what "
        "you return replaces the file, so anything you leave out is deleted\n"
        "- return a file only if you changed it\n"
        "- if a change is not needed, or the request is unclear, say so in "
        "prose and return no file at all\n" + asking;
}

plan lay_out(const std::string& request, const std::vector<source>& files,
             std::size_t budget, const std::vector<tool>& tools, format want,
             const source& instructions, bool markup)
{
    plan out;

    // **The example names the file, when there is one** (#465). With
    // several, it does not: a model copies the example's name, and given the
    // first file's name, a block meant for the second would be written to the
    // first -- a whole-file one over it. `path/to/filename.cc` is a name no
    // file has, so copying it costs a refusal rather than a file.
    const std::string system =
        system_prompt(tools, want, files.size() == 1 ? files[0].name
                                                     : std::string(), markup);

    // The two that are never dropped, costed first: without the system turn
    // the reply is in no format at all, and without the request there is
    // nothing to answer.
    std::size_t used = estimate_tokens(system) + estimate_tokens(request);

    std::string body;

    for(const source& f : files) {
        // A listing costs its content plus the envelope around it, and the
        // envelope is not free on a short file.
        const std::string one = f.name + "\n```\n" + f.content +
                                (f.content.empty() || f.content.back() == '\n'
                                 ? "" : "\n") + "```\n\n";

        const std::size_t cost = estimate_tokens(one);

        if(used + cost > budget) {
            // **Whole files, never truncated.**  Half a file in a prompt is
            // worse than no file: a model completes it rather than noticing,
            // and the reply then rewrites what it never saw.
            out.dropped.push_back(f.name + " (" + std::to_string(cost) +
                                  " tokens; " + std::to_string(used) +
                                  " of " + std::to_string(budget) +
                                  " already used)");

            continue;
        }

        body += one;
        used += cost;

        out.sent.push_back(f.name);
    }

    // **The project's instructions, after the files** (#492), and whole or
    // not at all for the reason a file is. Said to be the project's, so that
    // a model reading "always answer in British English" does not take it
    // for a change to the format above.
    std::string told = system;

    if(!instructions.content.empty()) {
        const std::string block =
            "\n\nThe project's own instructions follow, from " +
            instructions.name + ". They are about the project; the reply "
            "format above still applies.\n\n" + instructions.content;

        const std::size_t cost = estimate_tokens(block);

        if(used + cost > budget)
            out.dropped.push_back(instructions.name + ", the project's "
                                  "instructions (" + std::to_string(cost) +
                                  " tokens; " + std::to_string(used) + " of " +
                                  std::to_string(budget) + " already used)");
        else {
            told += block;
            used += cost;

            out.instructed = instructions.name;
        }
    }

    out.turns.push_back(std::make_pair(std::string("system"), told));

    out.turns.push_back(std::make_pair(std::string("user"),
                                       body.empty()
                                           ? request
                                           : body + request));

    out.estimate = used;

    return out;
}

std::string estimate_drift(std::size_t estimated, std::size_t actual) {
    if(!actual) return std::string();

    const double out_by = double(estimated) - double(actual);

    const double pct = out_by * 100.0 / double(actual);

    std::ostringstream said;

    said << "estimated " << estimated << " prompt tokens, the server counted "
         << actual << " (";

    if(out_by == 0) said << "exact";
    else said << (out_by > 0 ? "over" : "under") << " by "
              << std::size_t(out_by > 0 ? out_by : -out_by) << ", "
              << std::size_t(pct > 0 ? pct + 0.5 : -pct + 0.5) << "%";

    said << ")";

    return said.str();
}

const char* spell(outcome o) {
    switch(o) {
    case outcome::written:   return "written";
    case outcome::unchanged: return "unchanged";
    case outcome::created:   return "created";
    case outcome::refused:   return "refused";
    }

    return "refused";
}

const char* spell(ending e) {
    switch(e) {
    case ending::answered: return "answered";
    case ending::bounded:  return "it would not stop asking for tools";
    case ending::refused:  return "refused";
    case ending::failed:   return "failed";
    }

    return "?";
}

std::string declare(const std::vector<tool>& tools) {
    if(tools.empty()) return std::string();

    util::json::array::ptr out = util::json::array::create();

    for(std::size_t i = 0; i < tools.size(); i++) {
        util::json::object::ptr fn = util::json::object::create();

        fn->add(std::string("name"), tools[i].name);

        if(!tools[i].description.empty())
            fn->add(std::string("description"), tools[i].description);

        // Parsed and re-emitted rather than spliced as text, so a schema that
        // is not JSON is caught here -- where the tool was declared -- rather
        // than by the far end as a malformed request.
        //
        // Safe to hand over: `create` owns what it parses and `add` takes that
        // ownership. The hazard is the other direction, handing `add` an
        // object *borrowed* from something else, which is the double free
        // #311 found in the `functions` wrapper.
        fn->add(std::string("parameters"),
                util::json::object::create(tools[i].parameters.empty()
                                               ? "{\"type\":\"object\"}"
                                               : tools[i].parameters));

        util::json::object::ptr one = util::json::object::create();

        one->add(std::string("type"), std::string("function"));
        one->add(std::string("function"), fn);

        out->add(one);
    }

    return out->str();
}

std::string under(const std::string& root, const std::string& name) {
    char rootbuf[PATH_MAX];

    if(!::realpath(root.c_str(), rootbuf)) return std::string();

    const std::string resolved_root(rootbuf);

    // Resolved whole, not by parent: a read has no reason to accept a name
    // that does not exist, and the file itself is what must be inside.
    const std::string full = name.empty() || name[0] == '/'
                                 ? name : root + "/" + name;

    char buf[PATH_MAX];

    if(!::realpath(full.c_str(), buf)) return std::string();

    const std::string resolved(buf);

    if(resolved == resolved_root) return resolved;

    // The separator matters: /rootlike must not pass for being under /root.
    if(resolved.size() > resolved_root.size() &&
       resolved.compare(0, resolved_root.size(), resolved_root) == 0 &&
       resolved[resolved_root.size()] == '/')
        return resolved;

    return std::string();
}

namespace {

/** The argument a call gave, or empty. */
std::string argument(const std::string& json, const std::string& key) {
    try {
        util::json::object::ptr o = util::json::object::create(json);

        return o->get(key).str_or(std::string());
    }
    catch(std::exception&) { return std::string(); }
}

/** Whether a call said yes to `key`: a small model may write it as a word. */
bool flag_asked(const std::string& json, const std::string& key) {
    try {
        util::json::object::ptr o = util::json::object::create(json);

        return o->get(key).bool_or(false) || o->get(key).str_or(std::string()) == "true";
    }
    catch(std::exception&) { return false; }
}

/** The names a call gave under `key`: a list, or one by itself. */
std::vector<std::string> names_asked(const std::string& json, const std::string& key) {
    std::vector<std::string> out;

    try {
        util::json::object::ptr o = util::json::object::create(json);

        if(!o->get(key).present()) return out;

        if(o->kind(key) != util::json::object::type_array) {
            out.push_back(o->get(key).str_or(std::string()));

            return out;
        }

        util::json::object::arrayptr all = o->arr(key);

        for(std::size_t i = 0; i < all->size(); i++) out.push_back(all->get(i).str_or(std::string()));
    }
    catch(std::exception&) {}

    return out;
}

/** How much of `s` to keep for at most `n` bytes without cutting through a
 *  character, which would not be UTF-8 and so not be JSON either. */
std::size_t whole_characters(const std::string& s, std::size_t n) {
    if(n >= s.size()) return s.size();

    while(n && ((unsigned char)s[n] & 0xc0) == 0x80) n--;

    return n;
}

/**
 * The line a call asked for under `key`: false if there is something there
 * that is not a line number, and `n` untouched if there is nothing.
 */
bool line_asked(const std::string& json, const std::string& key, std::size_t& n) {
    try {
        util::json::object::ptr o = util::json::object::create(json);

        if(!o->get(key).present()) return true;

        const std::int64_t v = o->get(key).int_or(0);

        if(v < 1) return false;

        n = std::size_t(v);

        return true;
    }
    catch(std::exception&) { return true; }
}

/**
 * Lines `first` to `last` of a file, as many as `cap` holds, and which they
 * were (#510). The whole of a file that fits, asked for whole, is the file
 * and nothing else.
 */
std::string lines_of(const std::string& text, std::size_t first, std::size_t last,
                     bool ranged, std::size_t cap)
{
    if(!ranged && text.size() <= cap) return text;

    std::vector<std::size_t> starts;

    for(std::size_t at = 0; at < text.size(); ) {
        starts.push_back(at);

        const std::size_t nl = text.find('\n', at);

        at = nl == std::string::npos ? text.size() : nl + 1;
    }

    const std::size_t total = starts.size();

    starts.push_back(text.size());

    if(last < first)
        return "error: the last line asked for, " + std::to_string(last) +
               ", is before the first, " + std::to_string(first);

    if(first > total)
        return "error: line " + std::to_string(first) + " was asked for and the "
               "file has " + std::to_string(total);

    last = std::min(last, total);

    const std::size_t from = starts[first - 1];

    std::size_t to = first - 1;    // how many lines are shown up to

    while(to < last && starts[to + 1] - from <= cap) to++;

    const std::string of = " of " + std::to_string(total);
    const std::string next = "; to go on, ask again with first = ";

    // Not one of them fits.
    if(to < first) {
        const std::string line = text.substr(from, starts[first] - from);

        const std::size_t keep = whole_characters(line, cap);

        return line.substr(0, keep) + "\n[truncated: line " +
               std::to_string(first) + of + " is " + std::to_string(line.size()) +
               " bytes, showing " + std::to_string(keep) +
               (first < last ? next + std::to_string(first + 1) : std::string()) + "]";
    }

    std::string out = text.substr(from, starts[to] - from);

    if(out.back() != '\n') out += "\n";

    const std::string shown = "lines " + std::to_string(first) + " to " +
                              std::to_string(to) + of;

    return out + (to < last ? "[truncated: " + shown + next + std::to_string(to + 1)
                            : "[" + shown) + "]";
}

/** What a search found, as many whole matches as `cap` holds. */
std::string matches_of(const std::string& found, std::size_t cap) {
    if(found.size() <= cap) return found;

    const std::size_t nl = found.rfind('\n', cap - 1);

    const std::string shown =
        nl == std::string::npos ? found.substr(0, whole_characters(found, cap)) + "\n"
                                : found.substr(0, nl + 1);

    return shown + "[truncated: " +
           std::to_string(std::count(shown.begin(), shown.end(), '\n')) + " of " +
           std::to_string(std::count(found.begin(), found.end(), '\n')) +
           " matches; a longer string finds fewer]";
}

/**
 * git, run in `root` with `args`.
 *
 * **With `core.fsmonitor` off, every time.** It names a program that git runs
 * whenever it reads the index, which `check-ignore` does as much as `grep`,
 * and it is read from the project's own config: somebody else's choice of
 * program, if somebody else's hands made the directory.
 */
std::vector<std::string> git_in(const std::string& root,
                                const std::vector<std::string>& args)
{
    std::vector<std::string> out{ "git", "--no-pager", "--no-optional-locks",
                                  "-c", "core.fsmonitor=false", "-C", root };

    out.insert(out.end(), args.begin(), args.end());

    return out;
}

/**
 * Whether `root` is part of a project git keeps, so that git knows which of
 * its files are the project's (#510). Not when git ignores `root` itself:
 * it would then say that nothing in it matches, whatever was there.
 */
bool kept_by_git(const std::string& root) {
    std::string out, err;

    try {
        if(sys::run(git_in(root, { "rev-parse", "--is-inside-work-tree" }), out, err) != 0 ||
           out.compare(0, 4, "true") != 0)
            return false;

        return sys::run(git_in(root, { "check-ignore", "-q", root }), out, err) == 1;
    }
    catch(std::exception&) { return false; }
}

/** `path`, which is in `root`, from there. */
std::string from_root(const std::string& root, const std::string& path) {
    return path.size() > root.size() + 1 ? path.substr(root.size() + 1) : std::string();
}

/**
 * Whether `may` lets `what` be done, a person being asked if that is what it
 * takes: empty, or what to tell the model. **Something it can act on**: that
 * it was refused and by whom, so that it goes on without and does not try the
 * same thing another way.
 */
std::string refused(const guard& may, rules::act what, const std::string& target,
                    rules::ruling r, const std::string& brief = std::string(), const std::string& note = std::string())
{
    // Allowed to run in a sandbox is not allowed to run without one.
    const bool loose = what == rules::act::run && may.how.box.on && !sandbox::missing().empty();

    if(loose && r.says == rules::answer::allow) {
        r.says = rules::answer::ask;
        r.why = "it would not be confined: " + sandbox::missing();
    }

    const std::string doing = std::string(what == rules::act::read ? "reading " :
                                          what == rules::act::edit ? "editing " :
                                          what == rules::act::fetch ? "fetching from " : "running ") +
                              "\"" + target + "\"" + (what == rules::act::outside ? " outside of the sandbox" : "");

    if(r.says == rules::answer::deny)
        return "error: " + doing + " is not allowed here (" + r.why + "). Go on without it.";

    // **And nothing is remembered as agreed to**: the next prompt may be one that
    // asks.
    if(may.bypass) return std::string();

    rules::memory& known = *may.memory;

    // **A build can send out what a model has read**, so once it has read
    // something that may be a secret a build is asked about, whatever was
    // allowed before: once, and again when there is something new to run.
    // And a page's address can carry one, each time: there is nothing new to it
    // that would tell one from the next.
    const bool leak = !known.secrets.empty() && ((what == rules::act::run && !known.built) || what == rules::act::fetch || r.out);

    if(leak) {
        r.says = rules::answer::ask;
        r.why = known.secrets.back() + " was read in this session" +
                (r.out ? ", and this could send it anywhere" : what == rules::act::fetch ? ", and an address can carry it out" :
                (!loose && may.how.box.on && may.how.box.reach != sandbox::network::all
                     ? "" : ", and a build could send it anywhere"));
    }

    if(r.says == rules::answer::allow) return std::string();

    const std::string one = std::string(rules::spell(what)) + " " + target;

    if(!leak && !loose && known.granted.count(one)) return std::string();

    if(!may.ask)
        return "error: " + doing + " needs somebody's permission, and there is nobody to ask. "
               "Go on without it.";

    const consent c = may.ask(what, brief.empty() ? target : brief,
                              r.why + (r.why.empty() || note.empty() ? "" : "; ") + note, !leak && !loose);

    if(c == consent::yes || c == consent::always) {
        if(leak) known.built = known.built || (what == rules::act::run && !r.out);
        else if(c == consent::always && !loose) known.granted.insert(one);

        if(may.remembered && (leak || c == consent::always)) may.remembered();

        return std::string();
    }

    return "error: the user was asked, and said no to " + doing + ". Go on without it, or say "
           "what you need it for.";
}

/** For as long as it is there, something is being run. */
struct being_run {
    const guard& may;

    being_run(const guard& g, const std::string& what) : may(g) { if(may.running) may.running(what); }
    ~being_run() { if(may.running) may.running(""); }

    being_run(const being_run&) = delete;
    being_run& operator=(const being_run&) = delete;
};

/** `text` on one line, with nothing that a terminal obeys, and not too long. */
std::string in_a_line(const std::string& text, std::size_t most) {
    std::string out;

    for(const char c : text) out += static_cast<unsigned char>(c) < ' ' || c == 0x7f ? ' ' : c;

    const std::size_t from = out.find_first_not_of(' ');

    if(from == std::string::npos) return "";

    out = out.substr(from, out.find_last_not_of(' ') - from + 1);

    return out.size() <= most ? out : out.substr(0, whole_characters(out, most)) + "...";
}

/** Why a command is to run outside of the sandbox, or empty where it is not to:
 *  a model that says `false` has not given a reason. */
std::string why_outside(const std::string& args) {
    const std::string said = in_a_line(argument(args, "outside"), 160);

    return said == "false" || said == "null" ? "" : said;
}

/** `text`, cut to `cap` and saying so when it was. */
std::string capped(const std::string& text, std::size_t cap) {
    if(text.size() <= cap) return text;

    // Said in the result rather than left to be noticed. A model shown a
    // silently shortened file believes it read the whole thing, which is a
    // worse answer than a refusal.
    const std::size_t keep = whole_characters(text, cap);

    return text.substr(0, keep) + "\n[truncated: " +
           std::to_string(text.size()) + " bytes, showing " +
           std::to_string(keep) + "]";
}

}

const char* spell(settled s) {
    switch(s) {
    case settled::built:   return "the build passes";
    case settled::bounded: return "out of attempts";
    case settled::stalled: return "the model stopped changing anything";
    case settled::nothing: return "nothing was written";
    case settled::unbuilt: return "written, and not built";
    case settled::failed:  return "the conversation failed";
    }

    return "?";
}

attempts until_built(std::vector<ai::message> turns,
                     const std::vector<tool>& tools,
                     const exchange& send,
                     const writer& write,
                     const builder& build,
                     const std::vector<std::string>& known,
                     unsigned int max_attempts,
                     const bounds& within,
                     const watcher& seen)
{
    attempts out;

    // What the last attempt put on disk, so an attempt that repeats itself
    // can be recognised.  Compared by content rather than by name: a model
    // that sends back the same bytes has nothing more to offer, whatever it
    // calls them.
    std::vector<std::pair<std::string, std::string> > before;

    // Whether any attempt has put something there, which is then to be built.
    bool wrote = false;

    // What was let go of in one attempt is not there in the next.
    bounds room = within;

    // How the last edit came out, when the model has been told and has the word.
    settled so_far = settled::nothing;
    std::string so_far_detail;

    while(out.made < max_attempts) {
        out.made++;

        const conversation talk =
            converse(turns, tools, send, room, seen);

        room.earlier.erase(room.earlier.begin(), room.earlier.begin() + std::ptrdiff_t(talk.let_go));

        out.let_go += talk.let_go;
        out.turns_gone += talk.turns_gone;

        out.calls.insert(out.calls.end(), talk.calls.begin(), talk.calls.end());

        // Whichever way this attempt ends, it is the conversation so far
        // (#461) -- the build's complaint is added below only when it is
        // about to be sent.
        out.turns = talk.turns;
        out.cut = talk.cut;

        if(talk.why != ending::answered) {
            out.why = settled::failed;
            out.detail = std::string(spell(talk.why)) +
                         (talk.detail.empty() ? "" : ": " + talk.detail);

            return out;
        }

        const reply parsed = gather(talk.replies, known);

        if(!parsed.edits.empty() || !parsed.refusals.empty()) out.tried = true;

        std::vector<std::pair<std::string, std::string> > now;

        for(const edit& e : parsed.edits) {
            std::string all = e.content;

            // Which has none of its own, so that any two changes to a file
            // were the same one.
            for(const hunk& h : e.hunks) all += h.search + '\0' + h.replace + '\0';

            now.push_back(std::make_pair(e.name, all));
        }

        // Sorted, because the same edits in a different order are the same
        // edits and a model has no reason to keep one.
        std::sort(now.begin(), now.end());

        // What is there, sent again, once it has been told that it is: that is no
        // more to do, and nothing to go round with.
        if(so_far != settled::nothing && !now.empty() && now == before) {
            out.why = so_far;
            out.detail = so_far_detail;

            return out;
        }

        if(!parsed.edits.empty() && !before.empty() && now == before) {
            out.why = settled::stalled;
            out.detail = "attempt " + std::to_string(out.made) +
                         " sent the same files as the one before it";

            return out;
        }

        before = now;

        // **The writer sees every reply, including one with nothing in it.**
        // Saying what was refused is part of what it does, and a reply that
        // stopped mid-file is all refusal and no edit -- returning early here
        // meant the one thing worth telling the user was never printed.
        const delivered put = write(parsed);

        wrote = wrote || put.wrote;

        // **What was refused goes back, with why** (#572), and before a build,
        // which has half of a change to look at. Else the model has every reason
        // to think that it is there, and says how to use it.
        if(!put.refused.empty() && out.made < max_attempts) {
            std::string all = "Not all of that was written.\n\nRefused, so it is not there:\n\n";

            for(const std::string& l : put.refused) all += "- " + l + "\n";

            if(!put.written.empty()) {
                all += "\nWritten, and not to be sent again:\n\n";

                for(const std::string& l : put.written) all += "- " + l + "\n";
            }

            all += "\nSend what was refused again, put right, in the same format as before; or if it is "
                   "not wanted after all, say so and send nothing.";

            turns = talk.turns;

            ai::message said;

            said.role = "user";
            said.content = all;

            turns.push_back(said);

            continue;
        }

        // **It had been told that what it wrote is there, and had no more to
        // write.** So that was the end of it, and this is what it says of it.
        if(so_far != settled::nothing && parsed.edits.empty()) {
            out.why = so_far;
            out.detail = so_far_detail;

            return out;
        }

        if(!wrote) {
            out.why = settled::nothing;
            out.detail = parsed.edits.empty()
                             ? "the model returned no files"
                             : "nothing was taken from that reply";

            return out;
        }

        const built check = build();

        out.last = check.output;

        if(check.passed || !check.ran) {
            so_far = check.passed ? settled::built : settled::unbuilt;
            so_far_detail = check.passed ? std::string() : check.output;

            if(!check.ran) out.last.clear();

            const bool spent = room.rounds && talk.rounds >= room.rounds;

            // One that answers and calls nothing has said all that it will. One
            // that works by its tools takes an edit for a step, and has the
            // next one to do (#607): it was left there, its tests not run and
            // nothing said of how it came out.
            if(out.calls.empty() || !talk.cut.empty() || spent) {
                out.why = so_far;
                out.detail = so_far_detail;

                return out;
            }

            if(room.rounds) room.rounds -= talk.rounds;

            ai::message said;

            said.role = "user";
            said.content = "[From juanaco: what you sent was written, and is there now";

            for(std::size_t i = 0; i < put.written.size(); i++) said.content += (i ? ", " : ": ") + put.written[i];

            said.content += std::string(check.passed ? ". The build passes" : "") +
                            ".]\n\nGo on with what is left to do for this request. If nothing is, say in a line or two how it came out.";

            turns = talk.turns;
            turns.push_back(said);

            // Attempts are for what did not work.
            out.made--;

            continue;
        }

        so_far = settled::nothing;

        // **The compiler's answer, back to the model.**  A user turn rather
        // than a tool result: the model did not ask for this, and a `tool`
        // turn with no call before it is the orphan #336 is about.
        turns = talk.turns;

        ai::message said;

        // **In the same form as before, not "the whole file"** (#476). This
        // asked for the whole file again from the day it was written, when
        // whole files were the only format -- and in hunks mode that asks the
        // model to abandon the format it was told to use, on exactly the
        // retry where staying in it matters.
        said.role = "user";
        said.content = "That did not work. The build says:\n\n" +
                       (within.context
                            ? capped(check.output, std::size_t(double(within.context) / 4 * BYTES_PER_TOKEN))
                            : check.output) +
                       "\n\nSend the change again with this fixed, in the "
                       "same format as before.";

        turns.push_back(said);
    }

    out.why = settled::bounded;
    out.detail = "stopped after " + std::to_string(max_attempts) +
                 " attempt(s) with the build still failing";

    return out;
}

std::string permitted(const guard& may, rules::act what, const std::string& target,
                      const rules::ruling& r, const std::string& brief)
{
    return refused(may, what, target, r, brief);
}

std::vector<std::string> files_of(const std::string& root) {
    std::vector<std::string> out;

    const std::string top = under(root, ".");

    if(!kept_by_git(top)) return listing::walk(top, 20000);

    std::string got, err;

    try {
        if(sys::run(git_in(top, { "ls-files", "-coz", "--exclude-standard" }), got, err) != 0) return out;
    }
    catch(std::exception&) { return out; }

    std::istringstream names(got);

    for(std::string f; std::getline(names, f, '\0'); ) out.push_back(f);

    return out;
}

void has_seen(const guard& may, const std::string& root, const std::string& name) {
    const std::string at = under(root, name);

    if(at.empty()) return;

    const std::string real = from_root(under(root, "."), at);

    if(!may.gate.secret(real, at) && !may.gate.secret(name, at)) return;

    std::vector<std::string>& known = may.memory->secrets;

    // Read again it is no news, and the build agreed to since is still that.
    if(std::find(known.begin(), known.end(), real) != known.end()) return;

    known.push_back(real);
    may.memory->built = false;

    if(may.remembered) may.remembered();
}

std::string say_call(const ran& c) {
    if(!c.failed.empty()) return c.name + " failed: " + c.failed;

    // The one that somebody reads each time, so without what JSON puts in it.
    if(c.name == "fetch" && c.known && !argument(c.arguments, "url").empty())
        return "fetch " + argument(c.arguments, "url").substr(0, 400);

    if(c.name == "run" && c.known) {
        const std::string command = argument(c.arguments, "command");

        const bool out = !why_outside(c.arguments).empty();
        const bool writes = out || flag_asked(c.arguments, "writes");

        // All of one that is about to be asked about: this is where it is seen.
        const std::size_t most = writes ? command.size() : std::min<std::size_t>(command.size(), 400);

        if(!command.empty())
            return std::string("run ") + (out ? "(OUTSIDE the sandbox) " : writes ? "(writes) " : "") +
                   command.substr(0, whole_characters(command, most)) + (most < command.size() ? " ..." : "");
    }

    return c.name + (c.arguments.empty() ? std::string() : " " + c.arguments) +
           (c.known ? "" : " -- no such tool");
}

builder build_with(const std::vector<tool>& tools, const std::string& build) {
    return [tools, build]() -> built {
        built b;

        // With no command there is nothing that could fail.
        if(build.empty()) { b.passed = true; return b; }

        b.ran = false;
        b.output = "the rules do not allow `" + build + "`";

        for(const tool& t : tools) {
            if(t.name != "build") continue;

            b.output = t.run("{}");
            b.ran = b.output.compare(0, 5, "exit ") == 0;
            b.passed = b.output.compare(0, 7, "exit 0\n") == 0;
        }

        return b;
    };
}

std::vector<tool> toolbox(const std::string& root, const std::string& build,
                          std::size_t cap)
{
    return toolbox(root, build, cap, guard());
}

namespace {

/** What is closed to a program that runs in the project, for `reads` one that
 *  only reads, which nobody is asked about. */
void close_to(sandbox::manner& how, const guard& may, const std::string& root, bool reads) {
    const std::string top = under(root, ".");

    // **Our own rules by what is there, for one that may write**: a project's
    // tests make a `.pem` and read it back. What git is told to leave alone,
    // and is not in a directory of such, is what somebody put there.
    how.unread.clear();

    if(!reads && kept_by_git(top)) {
        std::string got, err;

        try {
            if(sys::run(git_in(top, { "ls-files", "-oiz", "--exclude-standard", "--directory" }), got, err) == 0) {
                std::istringstream names(got);

                for(std::string f; std::getline(names, f, '\0'); ) {
                    if(!f.empty() && f.back() == '/') f.pop_back();

                    // One that was agreed to is opened again below.
                    if(may.gate.judge(rules::act::read, f, top + "/" + f).says == rules::answer::allow) continue;

                    how.unread.push_back(rules::close_path(top + "/" + f));

                    for(const rules::closure& c : rules::keep_above(top, f)) how.unread.push_back(c);
                }
            }
        }
        catch(std::exception&) { reads = true; }
    }
    else reads = true;

    for(const rules::closure& c : may.gate.closed(rules::act::read, top, *may.memory, reads))
        how.unread.push_back(c);

    how.unwritten = may.gate.closed(rules::act::edit, top, *may.memory);
}

/** What is closed to one that nothing confines: **what a `deny` of the user's
 *  names, and that whatever else is let go** (#635). */
void close_denied(sandbox::manner& how, const guard& may, const std::string& root) {
    const std::string top = under(root, ".");

    how.unread = may.gate.denied(rules::act::read, top);
    how.unwritten = may.gate.denied(rules::act::edit, top);
    how.closed_all_the_same = true;
}

/** What a model is told of where one that failed was run, on a line of its own,
 *  or nothing. */
std::string where_it_ran(const sandbox::manner& how) {
    const std::string said = sandbox::explain(how);

    return said.empty() ? said : said + "\n";
}

/** `text` in at most `cap` bytes, and of a longer one the end as well: that is
 *  where it says what went wrong. */
std::string both_ends(const std::string& text, std::size_t cap) {
    if(text.size() <= cap) return text;

    const std::size_t head = whole_characters(text, cap / 3);
    std::size_t tail = text.size() - (cap - cap / 3);

    // From the start of a line, if there is one near.
    const std::size_t line = text.find('\n', tail);

    if(line != std::string::npos && line - tail < 400) tail = line + 1;
    else while(tail < text.size() && (static_cast<unsigned char>(text[tail]) & 0xc0) == 0x80) tail++;

    return text.substr(0, head) + "\n[" + std::to_string(tail - head) + " bytes left out of " +
           std::to_string(text.size()) + "]\n" + text.substr(tail);
}

/** Why `command` is not one to be run, or empty. */
std::string not_a_command(const std::string& command) {
    if(command.find_first_not_of(" \t\n") == std::string::npos) return "no command given";

    // **What somebody is asked about is what is run**, so nothing that would
    // show it as something else: a control character, or one that turns the
    // direction of the text round.
    for(std::size_t i = 0; i < command.size(); i++) {
        const unsigned char c = static_cast<unsigned char>(command[i]);

        const bool turns = command.compare(i, 2, "\xe2\x80") == 0 && i + 2 < command.size()
            ? static_cast<unsigned char>(command[i + 2]) >= 0xaa && static_cast<unsigned char>(command[i + 2]) <= 0xae
            : command.compare(i, 2, "\xe2\x81") == 0 && i + 2 < command.size() &&
              static_cast<unsigned char>(command[i + 2]) >= 0xa6 && static_cast<unsigned char>(command[i + 2]) <= 0xa9;

        if((c < ' ' && c != '\n' && c != '\t') || c == 0x7f || turns)
            return "the command has a control character in it";
    }

    return "";
}

/**
 * What a command was said to need outside of the project (#568), as the
 * filesystem has it: what somebody is asked about is where a link goes and not
 * what it is called.
 *
 * @param made whether it may be something that is not there yet
 * @return what is wrong with one of them, or empty
 */
std::string outside(const std::vector<std::string>& named, const std::string& top, bool made,
                    std::vector<std::string>& into)
{
    for(const std::string& name : named) {
        std::string path = name;

        if(!name.empty() && name[0] != '/' && name[0] != '~') path = top + "/" + name;
        else {
            const std::string wrong = sandbox::parse_path(name, path);

            if(!wrong.empty()) return "\"" + name + "\" is not a path";
        }

        char at[PATH_MAX];
        std::string real;

        if(::realpath(path.c_str(), at)) real = at;
        else {
            const std::size_t slash = path.rfind('/');

            if(!made || slash == std::string::npos || !::realpath(path.substr(0, slash ? slash : 1).c_str(), at))
                return "there is no \"" + name + "\"";

            real = std::string(at) + "/" + path.substr(slash + 1);
        }

        for(const std::string& own : rules::own_directories())
            if(real == own || real.compare(0, own.size() + 1, own + "/") == 0)
                return "\"" + name + "\" is juanaco's own, and is not allowed";

        // In the project it is the rules that say.
        if(real != top && real.compare(0, top.size() + 1, top + "/") != 0) into.push_back(real);
    }

    return "";
}

/** The paths outside of the project that were given for the session. */
std::vector<std::string> given_before(const guard& may) {
    std::vector<std::string> out;

    for(const std::string& g : may.memory->granted)
        if(g.compare(0, 6, "read /") == 0) out.push_back(g.substr(5));

    return out;
}

/** A path as somebody would write it. */
std::string with_tilde(const std::string& path) {
    const char* const h = std::getenv("HOME");
    char at[PATH_MAX];

    if(!h || h[0] != '/' || !::realpath(h, at)) return path;

    const std::string home = at;

    return path == home ? "~" : path.compare(0, home.size() + 1, home + "/") == 0 ? "~" + path.substr(home.size()) : path;
}

/**
 * Whether a command has git change something, as well as can be told by reading
 * it: `git add` and `git checkout`, and not `git status` or `git log`.
 *
 * **Nothing hangs on its being right.** One that it takes for less than it is
 * finds `.git` closed, and one that it takes for more is asked about.
 */
bool changes_git(const std::string& command) {
    static const std::set<std::string> reads{
        "status", "log", "diff", "show", "grep", "ls-files", "ls-tree", "blame", "annotate", "describe", "shortlog",
        "rev-parse", "rev-list", "cat-file", "merge-base", "name-rev", "for-each-ref", "show-ref", "diff-tree",
        "diff-index", "diff-files", "check-ignore", "check-attr", "count-objects", "whatchanged", "cherry", "var",
        "help", "version", "--version" };

    // What these do depends on what comes after, and with nothing they tell.
    static const std::map<std::string, std::set<std::string> > tells{
        { "branch", { "-a", "-r", "-v", "-vv", "--list", "--show-current", "--all" } }, { "stash", { "list", "show" } },
        { "tag", { "-l", "--list" } }, { "remote", { "-v" } }, { "reflog", { "show" } }, { "worktree", { "list" } } };

    const std::vector<std::string> parts = rules::parts_of(command);

    // The first is all of it, and the rest are what it is made of.
    for(std::size_t i = 1; i < parts.size(); i++) {
        std::istringstream in(parts[i]);
        std::vector<std::string> words;

        for(std::string w; in >> w; ) words.push_back(w);

        const auto at = std::find(words.begin(), words.end(), "git");

        if(at == words.end()) continue;

        // `xargs git add`, `sudo git`, `echo git`.
        if(at != words.begin()) return true;

        std::size_t k = 1;

        while(k < words.size() && words[k][0] == '-' && !reads.count(words[k]))
            k += words[k] == "-C" || words[k] == "-c" ? 2 : 1;

        if(k >= words.size() || reads.count(words[k])) continue;

        const auto told = tells.find(words[k]);

        if(told == tells.end()) return true;

        // `git stash` by itself puts things away.
        if(k + 1 == words.size() ? words[k] == "stash" : !told->second.count(words[k + 1])) return true;
    }

    return false;
}

/**
 * Whether a command starts a rebase, or goes on with one. What is left to do is
 * a list in `.git` that can have commands in it, so it is closed in the sandbox:
 * better not begun than left in the middle.
 */
bool rebases(const std::string& command) {
    const std::vector<std::string> parts = rules::parts_of(command);

    for(std::size_t i = 1; i < parts.size(); i++) {
        std::istringstream in(parts[i]);
        std::vector<std::string> words;

        for(std::string w; in >> w; ) words.push_back(w);

        if(words.empty() || words[0] != "git") continue;

        std::size_t k = 1;

        while(k < words.size() && words[k][0] == '-') k += words[k] == "-C" || words[k] == "-c" ? 2 : 1;

        if(k < words.size() && (words[k] == "rebase" || words[k] == "am")) return true;
    }

    return false;
}

/**
 * Whether all that a command does is what git loses nothing by: to stage, to
 * make a branch and to go to one, which git does not do over changes that are
 * not in it. So that `leave::automatic` can have `.git` open for it.
 *
 * **That hangs on this being right**, so it takes only what it knows, for each
 * part of the line: `git switch x; rm -rf .git/objects` is about git as well.
 */
bool git_loses_nothing(const std::string& command) {
    // What puts something in a place of its own choosing, or has a part that is
    // only known once it runs.
    std::string rest = command;

    for(const char* const quiet : { "2>&1", ">/dev/null", "> /dev/null" })
        for(std::size_t at; (at = rest.find(quiet)) != std::string::npos; ) rest.replace(at, std::strlen(quiet), " ");

    if(rest.find_first_of("><`$(){}\\'\"*?[") != std::string::npos) return false;

    static const std::set<std::string> tells{ "echo", "head", "tail", "wc", "grep", "true", "ls", "pwd", "cat" };

    const std::vector<std::string> parts = rules::parts_of(rest);

    for(std::size_t i = 1; i < parts.size(); i++) {
        std::istringstream in(parts[i]);
        std::vector<std::string> words;

        for(std::string w; in >> w; ) words.push_back(w);

        if(words.empty() || tells.count(words[0])) continue;

        // With an option before the command it could be told to run something.
        if(words[0] != "git" || words.size() < 2) return false;

        if(!changes_git(parts[i])) {
            if(words[1][0] == '-') return false;

            continue;
        }

        const std::string& what = words[1];
        std::size_t names = 0;
        bool makes = false;

        for(std::size_t k = 2; k < words.size(); k++) {
            if(words[k] == "-c" || words[k] == "--create" || words[k] == "-b") makes = true;
            // `-f`, `-C`, `--discard-changes`, `-D`: by what is known and not by
            // what is not.
            else if(words[k][0] == '-' && !(what == "add" && (words[k] == "-A" || words[k] == "-u" || words[k] == "-v" || words[k] == "--"))) return false;
            else if(words[k][0] != '-') names++;
        }

        // `git checkout x` is a branch or a file, and over a file it is all lost.
        if(what == "add" ? !makes : what == "switch" ? names >= 1 : what == "checkout" ? makes && names >= 1 :
           what == "branch" ? !makes && names >= 1 : false) continue;

        return false;
    }

    return true;
}

/** What a model is told of programs that are lent something. */
std::string lent(const guard& may, bool held) {
    std::string all;

    if(held) for(const lend::loan& l : may.loans) if(lend::missing({ l }).empty()) all += (all.empty() ? "" : ", ") + l.program;

    return all.empty() ? "" : " There is " + all + " in it, with the user's own access, which is not in the environment: "
                              "call it anywhere in a command, with writes false. Each call is checked by itself, "
                              "and the user may be asked.";
}

/**
 * What came of a command in the sandbox, for somebody who is then asked whether
 * it may run outside: the one thing in that question that is not the model's
 * word.
 */
std::string how_it_went(const sandbox::outcome& o) {
    std::string told, last;
    std::istringstream in(o.output);

    for(std::string l; std::getline(in, l); ) {
        if(l.find_first_not_of(" \t\r") == std::string::npos) continue;

        std::string low = l;

        for(char& c : low) if(c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');

        for(const char* const sign : { "not permitted", "permission denied", "read-only file system", "network is unreachable", "sandbox",
                                       "could not resolve", "name resolution" })
            if(told.empty() && low.find(sign) != std::string::npos) told = l;

        last = l;
    }

    if(told.empty() && o.status) told = last;

    return std::string("inside it ") + (o.late ? "ran out of time" : "ended with " + std::to_string(o.status)) +
           (told.empty() ? "" : ": " + in_a_line(told, 120));
}

/**
 * Run it, having been agreed to, and answer as the tool does. **The one way that
 * anything is run by**: a command, the build that a model asks for, and the one
 * that is made after an edit.
 *
 * @param command what it is known by
 */
std::string perform(const std::vector<std::string>& argv, const std::string& command, const std::string& root,
                    sandbox::manner how, const guard& may, bool confined)
{
    // As it comes, and not all of it.
    const std::size_t enough = 12;

    std::size_t lines = 0;
    std::string line;

    const auto tell = [&](const std::string& some) {
        if(!may.show) return;

        for(const char c : some) {
            if(c != '\n') { if(line.size() < 400) line += c; continue; }

            if(lines++ < enough) may.show(line);

            line.clear();
        }
    };

    how.heard = tell;

    try {
        const being_run now(may, command);

        sandbox::find_compiler(root, how);

        const sandbox::outcome o = sandbox::run(argv, root, how);

        if(!line.empty()) tell("\n");
        if(may.show && lines > enough) may.show("... " + std::to_string(lines - enough) + " more lines");

        if(confined) {
            std::map<std::string, std::string>& tried = may.memory->tried;

            if(tried.size() >= 64) tried.clear();

            tried[command] = how_it_went(o);

            if(may.remembered) may.remembered();
        }

        return "exit " + std::to_string(o.status) + "\n" +
               (o.late ? "[It was stopped after " + std::to_string(how.most.count()) + " seconds]\n" : "") +
               (o.status && !o.late ? where_it_ran(how) : "") +
               both_ends(o.output, 32 * 1024);
    }
    catch(std::exception& e) {
        return std::string("error: could not run it: ") + e.what();
    }
}

/** What a model is told of running outside. */
std::string about_outside(const guard& may) {
    std::string all;

    for(const std::string& p : may.gate.allowed(rules::act::outside)) all += (all.empty() ? "`" : ", `") + in_a_line(p, 100) + "`";

    return " Some things cannot work in there: Docker, the GPU, a program that has a sandbox of its own, looking at "
           "other processes, installing, and most of the home directory. For one of these, or when a command failed "
           "for being in there, set outside to why: it then runs as the user would run it, and the user is asked "
           "first. Try it inside before, unless it is one of these. It is no help for a failure of any other kind, "
           "and tests that were skipped for being in a sandbox are worth a mention. Ask for it only for the part "
           "that needs it, and do the rest inside: the user reads all of what is to run there before saying yes." +
           (all.empty() ? "" : " Not asked about, by the user's rules: " + all + ", each as a command of its own.");
}

/** The tool that runs a command (#543). */
tool command_tool(const std::string& root, const guard& may, const std::string& build) {
    tool t;

    const bool held = may.how.box.on && sandbox::missing().empty();

    t.name = "run";
    t.description = std::string("Run a command with bash in the project root, and answer with its exit status and "
                                "output. ") +
        (held ? "It runs in a sandbox with no network. Unless writes is true it can change nothing, except in "
                "$TMPDIR, and runs without the user being asked. Set writes to true for what has to change "
                "files, build, run tests, or stage or switch branches with git: the user is then asked first."
              : may.bypass ? "It runs as the user would run it: in no sandbox, with the network and all of the user's "
                             "files, and nobody is asked first. What it does outside of the project cannot be undone, so "
                             "change nothing there that was not asked for."
              : "The user is asked first.") +
        (held && !build.empty() ? " The project is built with `" + build + "`: by itself, and with writes, that is not asked about." : "") +
        lent(may, held) + (held ? about_outside(may) : "") +
        " For reading a file or finding a string, read_file and search are better.";
    t.parameters = std::string(
        R"({"type":"object","properties":{"command":{"type":"string",)"
        R"("description":"the command, as it would be typed"},)"
        R"("writes":{"type":"boolean","description":"it changes files, builds, or runs tests; default false"},)") +
        (held ? R"("also_reads":{"type":"array","items":{"type":"string"},"description":)"
                R"("paths outside of the project that it has to read; the user is asked"},)"
                R"("also_writes":{"type":"array","items":{"type":"string"},"description":)"
                R"("paths outside of the project that it has to write; the user is asked"},)"
                R"("outside":{"type":"string","description":"why it has to run outside of the sandbox, in a few words"},)" : "") +
        R"("seconds":{"type":"integer","description":"the most it may take, 120 if not given, at most 3600"}},)"
        R"("required":["command"]})";

    t.run = [root, may, held](const std::string& args) -> std::string {
        const std::string command = argument(args, "command");
        const std::string wrong = not_a_command(command);

        if(!wrong.empty()) return "error: " + wrong;

        std::size_t seconds = std::string::npos;

        if(!line_asked(args, "seconds", seconds)) return "error: seconds is a whole number, from 1";

        if(seconds == std::string::npos) seconds = 120;

        const std::string top = under(root, ".");

        // On one line, for a question and for a rule in `granted`.
        std::string shown;

        for(const char c : command) shown += c == '\n' ? std::string(" \\n ") : std::string(1, c == '\t' ? ' ' : c);

        const bool here = shown.size() <= 160 && command.find('\n') == std::string::npos;
        const std::string brief = here ? shown : shown.substr(0, whole_characters(shown, 100)) + " ... (all of it is above)";
        // Which nobody has to see where nobody is asked.
        const bool too_long = !may.bypass && (command.size() > 4000 || std::count(command.begin(), command.end(), '\n') > 40);

        const std::string TOO_LONG = "error: nothing of it was run, no line and no file that it would have written: it is too "
                                     "long to ask the user about. Put it in a file, as an edit, and run that.";

        // **Where nothing holds it** (#628): asked about each time, whatever is
        // done without asking else, but for what a rule of the user's names.
        const std::string reason = why_outside(args);

        if(held && reason == "true")
            return "error: outside is not a yes or no: say in it why the command cannot run in the sandbox";

        if(held && !reason.empty()) {
            const rules::ruling r = may.gate.judge(rules::act::outside, command);

            if(r.says == rules::answer::ask && too_long) return TOO_LONG;

            const auto before = may.memory->tried.find(command);

            // What is known first, and then what the model says of it.
            const std::string no = refused(may, rules::act::outside, shown, r, brief,
                (before == may.memory->tried.end() ? "it was not tried inside" : before->second) + "; it says: " + reason);

            if(!no.empty()) return no;

            may.memory->built = false;

            if(may.changing) may.changing();

            sandbox::manner how = may.how;

            how.box.on = false;
            close_denied(how, may, root);
            how.where = top;
            how.most = std::chrono::seconds(std::min<std::size_t>(seconds, 3600));

            return perform({ "/bin/bash", "-c", command }, command, root, how, may, false);
        }

        std::vector<std::string> reads, makes;

        // Where nothing is closed there is nothing to open.
        if(held) {
            std::string bad = outside(names_asked(args, "also_reads"), top, false, reads);

            if(bad.empty()) bad = outside(names_asked(args, "also_writes"), top, true, makes);
            if(!bad.empty()) return "error: " + bad;
        }

        const bool writes = !held || flag_asked(args, "writes") || !makes.empty();

        if(held && writes && rebases(command))
            return "error: nothing of it was run: a rebase cannot be done in the sandbox, since what is left of it to do is a list "
                   "in .git that git would run outside. If it has to be done, ask for it with \"outside\"";

        const auto secret = [&](const std::string& path) { return may.gate.secret(path.substr(1), path); };

        // Where there is no sandbox all of it is outside, and a rule about that is
        // a rule about this.
        const rules::ruling loose = may.gate.judge(rules::act::outside, command);
        const rules::act as = !held && loose.says == rules::answer::allow ? rules::act::outside : rules::act::run;

        rules::ruling r = may.gate.judge(rules::act::run, command);

        // Leave to do what can only change the project is none where nothing
        // holds it to that.
        if(as == rules::act::outside || (!held && loose.says == rules::answer::deny)) r = loose;
        else if(!held && r.says == rules::answer::allow && r.why == rules::BY_LEAVE)
            r = { rules::answer::ask, "nothing would confine it, and auto is only for what is confined" };

        if(!writes) {
            // Asked about only where a rule of the user's says so.
            if(r.says == rules::answer::ask && r.why.empty()) r.says = rules::answer::allow;

            const std::string no = r.says == rules::answer::allow ? std::string()
                                                                  : refused(may, rules::act::run, shown, r);

            if(!no.empty()) return no;

            // **By the path and not by the command**: who has given it a
            // directory has given it for the next one too, if it was with `a`.
            for(const std::string& path : reads) {
                bool open = false;

                for(const std::vector<std::string>* const given : { &may.how.box.read, &may.how.box.write })
                    for(const std::string& g : *given)
                        open = open || path == g || path.compare(0, g.size() + 1, g + "/") == 0;

                for(const std::string& g : given_before(may))
                    open = open || path == g || path.compare(0, g.size() + 1, g + "/") == 0;

                if(open) continue;

                const std::string why = std::string(secret(path) ? "it may hold a secret, and is " : "") + "for `" +
                    (shown.size() > 100 ? shown.substr(0, whole_characters(shown, 100)) + " ..." : shown) + "`";

                const std::string kept = refused(may, rules::act::read, path, { rules::answer::ask, why },
                                                 with_tilde(path));

                if(!kept.empty()) return kept;
            }
        }
        else {
            // Opened by the user in the config, and so for every command: it is
            // named again by a model that cannot know that. But not a secret in
            // it, which nobody has said that it may see.
            const auto opened = [&](const std::string& path, bool to_write) {
                for(const std::vector<std::string>* const given : { &may.how.box.write, &may.how.box.read }) {
                    if(to_write && given == &may.how.box.read) continue;

                    for(const std::string& g : *given) {
                        std::error_code failed;
                        const std::string at = std::filesystem::weakly_canonical(g, failed).string();

                        if(!failed && (path == at || path.compare(0, at.size() + 1, at + "/") == 0)) return !secret(path);
                    }
                }

                return false;
            };

            reads.erase(std::remove_if(reads.begin(), reads.end(), [&](const std::string& p) { return opened(p, false); }), reads.end());
            makes.erase(std::remove_if(makes.begin(), makes.end(), [&](const std::string& p) { return opened(p, true); }), makes.end());

            // What it is to be given outside is a part of what is agreed to.
            std::string given;

            for(const std::string& path : reads)
                given += (given.empty() ? ", and read " : ", ") + with_tilde(path) + (secret(path) ? " (it may hold a secret)" : "");

            for(std::size_t i = 0; i < makes.size(); i++)
                given += (i ? ", " : ", and write ") + with_tilde(makes[i]) + (secret(makes[i]) ? " (it may hold a secret)" : "");

            // Which no rule about the command alone has in mind. And what is
            // left to be done unasked is what git can bring back, and not git.
            // Said, or who has chosen not to be asked wonders at which of the
            // words it was.
            // Nor can anything, with a snapshot of all of it.
            if(r.why == rules::BY_LEAVE && changes_git(command) && !git_loses_nothing(command) &&
               !(may.changing && may.changing()))
                r = { rules::answer::ask, "it has git change something that could be lost, which auto does not cover" };
            else if(!given.empty() && r.says == rules::answer::allow)
                r = { rules::answer::ask, r.why == rules::BY_LEAVE ? "it goes outside of the project, which auto does not cover" : "" };

            // **All of it is seen by whoever says yes.** It is on the screen as
            // the call that was made, see say_call(), and a question has a few
            // rows, so a long one is not there again. Where nobody is asked it
            // may be as long as it likes.
            if(r.says == rules::answer::ask && too_long) return TOO_LONG;

            const std::string no = refused(may, as, shown + given, r, brief + given);

            if(!no.empty()) return no;

            // It may have changed what a build runs.
            may.memory->built = false;

            if(may.changing) may.changing();
        }

        sandbox::manner how = may.how;

        how.reads_only = !writes;
        // Read, and so in the conversation from here on.
        for(const std::string& path : reads)
            if(secret(path) && std::find(may.memory->secrets.begin(), may.memory->secrets.end(), path) ==
                                   may.memory->secrets.end()) {
                may.memory->secrets.push_back(path);
                may.memory->built = false;

                if(may.remembered) may.remembered();
            }

        for(const std::string& path : given_before(may)) reads.push_back(path);

        how.box.read.insert(how.box.read.end(), reads.begin(), reads.end());
        how.box.write.insert(how.box.write.end(), makes.begin(), makes.end());

        how.commits = writes && changes_git(command);
        how.where = top;
        how.shares_scratch = true;
        how.most = std::chrono::seconds(std::min<std::size_t>(seconds, 3600));

        if(held) close_to(how, may, root, !writes);
        else {
            how.box.on = false;
            close_denied(how, may, root);
        }

        // With nothing to hold it there is no telling the two apart.
        if(!held) how.kept_back.clear();

        // A program that is lent something is not run in there, but a stand-in
        // that asks here for each call.
        sandbox::manner theirs = how;

        if(held && !may.loans.empty()) close_to(theirs, may, root, true);

        lend::desk desk(held ? may.loans : std::vector<lend::loan>(), top, theirs, [&](const std::vector<std::string>& call) {
            const std::string all = lend::spell(call);
            const bool here = all.size() <= 160 && all.find('\n') == std::string::npos;

            rules::ruling said = may.gate.judge_call(all);

            const std::string hidden = not_a_command(all);

            if(!hidden.empty()) return "juanaco: " + hidden;

            if(said.says != rules::answer::allow && !here && may.say) {
                may.say("it calls:");

                std::istringstream lines(all);

                for(std::string l; std::getline(lines, l); ) may.say("  " + l);
            }

            return permitted(may, rules::act::run, all, said, here ? all :
                all.substr(0, whole_characters(all, all.find('\n') < 100 ? all.find('\n') : 100)) + " ... (all of it is above)");
        });

        if(!desk.path().empty()) {
            how.front = desk.path();
            how.meanwhile = [&desk]() { desk.serve(); };
        }

        return perform({ "/bin/bash", "-c", command }, command, root, how, may, held);
    };

    return t;
}

}

tool build_tool(const std::string& root, const std::string& build, const guard& given) {
    guard may = given;

    may.gate.name_build(build);

    std::vector<std::string> argv;

    {
        std::istringstream words(build);
        std::string one;

        while(words >> one) argv.push_back(one);
    }

    const bool held = may.how.box.on && sandbox::missing().empty();

    if(argv.empty() || may.gate.judge(rules::act::run, build).says == rules::answer::deny ||
       (!held && may.gate.judge(rules::act::outside, build).says == rules::answer::deny)) return tool();

    tool t;

    t.name = "build";
    t.description = "Run the project's build command (" + build + ") and answer with its output.";
    t.parameters = R"({"type":"object","properties":{}})";

    t.run = [argv, build, may, root, held](const std::string&) -> std::string {
        const std::string no = refused(may, rules::act::run, build, may.gate.judge(rules::act::run, build));

        if(!no.empty()) return no;

        if(may.changing) may.changing();

        // Yes to one that is not confined is yes to that.
        sandbox::manner how = may.how;

        // In the project, as a command is, wherever this was started.
        how.where = under(root, ".");

        if(held) close_to(how, may, root, false);
        else {
            how.box.on = false;
            close_denied(how, may, root);
        }

        return perform(argv, build, root, how, may, held);
    };

    return t;
}

std::vector<tool> toolbox(const std::string& root, const std::string& build,
                          std::size_t cap, const guard& given)
{
    std::vector<tool> out;

    guard may = given;

    may.gate.name_build(build);

    {
        tool t;

        t.name = "read_file";
        t.description = "Read a file from the project, by a path relative to "
                        "the project root. The whole of it, or with first and "
                        "last only those lines; a file too long for one answer "
                        "says which lines it showed.";
        t.parameters =
            R"({"type":"object","properties":{"path":{"type":"string",)"
            R"("description":"path relative to the project root"},)"
            R"("first":{"type":"integer","description":"first line to read, from 1"},)"
            R"("last":{"type":"integer","description":"last line to read"}},)"
            R"("required":["path"]})";

        t.run = [root, cap, may](const std::string& args) -> std::string {
            const std::string name = argument(args, "path");

            if(name.empty()) return "error: no path given";

            const std::size_t none = std::string::npos;

            std::size_t first = none, last = none;

            if(!line_asked(args, "first", first) || !line_asked(args, "last", last))
                return "error: first and last are line numbers, from 1";

            const std::string at = under(root, name);

            // The refusal is the *result*, not an exception: a model that
            // asked for something it may not have should be told so and get
            // another turn, rather than having the conversation end.
            if(at.empty())
                return "error: \"" + name + "\" is not a readable file under "
                       "the project root";

            // By the name it was asked for and by what that is: either may
            // be a symlink to the other.
            const std::string real = from_root(under(root, "."), at);

            const std::string no = refused(may, rules::act::read, real,
                rules::stricter(may.gate.judge(rules::act::read, real, at),
                                may.gate.judge(rules::act::read, name, at)));

            if(!no.empty()) return no;

            std::ifstream in(at.c_str(), std::ios::binary);

            if(!in) return "error: cannot read \"" + name + "\"";

            std::ostringstream buf;

            buf << in.rdbuf();

            has_seen(may, root, name);

            return lines_of(buf.str(), first == none ? 1 : first, last,
                            first != none || last != none, cap);
        };

        out.push_back(t);
    }

    {
        tool t;

        t.name = "search";
        // **That some are left out is said here, always, and not in a
        // result.** Said there it would answer the question: a model could ask
        // whether a secret has an `a` in it, and then an `ab`.
        t.description = "Find a string in the project's files, leaving out what "
                        "git ignores and files that may hold secrets, which "
                        "are not mentioned. Answers with path:line:text for "
                        "each match.";
        t.parameters =
            R"({"type":"object","properties":{"text":{"type":"string",)"
            R"("description":"the string to look for"}},"required":["text"]})";

        t.run = [root, cap, may](const std::string& args) -> std::string {
            const std::string want = argument(args, "text");

            if(want.empty()) return "error: nothing to search for";

            char rootbuf[PATH_MAX];

            if(!::realpath(root.c_str(), rootbuf))
                return "error: the project root does not resolve";

            // **-F, because this searches for a string and says so.**
            //
            // Without it grep reads the pattern as a basic regular
            // expression, and a model looking for code writes code: asked for
            // `void reverse(char* s)` it matched nothing at all, because
            // `char*` there means "cha and then zero or more r". Every
            // interesting search a coding model makes contains `*`, `(`, `.`
            // or `[`, and every one of them silently found nothing.
            //
            // `--` as well, so a pattern starting with a dash is a pattern
            // rather than a flag, and through sys::run rather than a shell.
            std::vector<std::string> argv{ "grep", "-rnIF", "--null", "--exclude-dir=.git",
                                           "--", want, std::string(rootbuf) };

            // **git's own grep where there is git** (#510), because the
            // other reads .git and every build directory, and what they hold
            // crowded the source out of the result: of 39K found for one
            // word, none was from the source. `--untracked` is the file made
            // a minute ago. Like the other it does not follow a symlink.
            //
            // The settings are the ones that would change what it prints,
            // since those are the user's and may be anything.
            if(kept_by_git(rootbuf))
                argv = git_in(rootbuf, { "-c", "core.quotePath=false",
                                         "-c", "grep.fullName=false",
                                         "grep", "-nIFz", "--untracked", "--no-color",
                                         "--no-column", "--no-recurse-submodules",
                                         "-e", want, "--", "." });

            std::string got, err;

            try {
                const int status = sys::run(argv, got, err);

                // grep answers 1 for "no matches", which is an answer.
                if(status > 1)
                    return "error: search failed: " +
                           (err.empty() ? std::to_string(status) : err);
            }
            catch(std::exception& e) {
                return std::string("error: could not search: ") + e.what();
            }

            if(got.empty()) return "no matches";

            // Paths come back absolute because grep was given an absolute
            // root; shown relative, which is what the model may ask for.
            const std::string prefix = std::string(rootbuf) + "/";

            std::string shown;

            // Asked for with a NUL after the name, which cannot be in one, as
            // a colon can: which file a line is from decides whether it is
            // shown.
            std::map<std::string, bool> open;
            std::map<std::string, std::size_t> kept_back;

            std::istringstream lines(got);
            std::string line;

            while(std::getline(lines, line)) {
                if(line.compare(0, prefix.size(), prefix) == 0)
                    line = line.substr(prefix.size());

                const std::size_t nul = line.find('\0');

                if(nul == std::string::npos) continue;

                const std::string file = line.substr(0, nul);

                if(!open.count(file))
                    open[file] = may.gate.judge(rules::act::read, file, prefix + file).says ==
                                 rules::answer::allow;

                if(!open[file]) { kept_back[file]++; continue; }

                // git has one after the number as well.
                std::replace(line.begin(), line.end(), '\0', ':');

                shown += line + "\n";
            }

            for(const auto& f : open) if(f.second) has_seen(may, root, f.first);

            // To the person and not to the model; see the description.
            if(may.say)
                for(const auto& k : kept_back)
                    may.say("a search left out " + std::to_string(k.second) +
                            (k.second == 1 ? " match in " : " matches in ") + k.first);

            return shown.empty() ? "no matches" : matches_of(shown, cap);
        };

        out.push_back(t);
    }

    {
        tool t;

        t.name = "list_files";
        t.description = "List the project's files, or with path those in one "
                        "directory of it, and with match only those of a name "
                        "or a pattern. Leaves out what git ignores. When there "
                        "are too many, a directory is shown with how many files "
                        "are in it.";
        t.parameters =
            R"({"type":"object","properties":{"path":{"type":"string",)"
            R"("description":"a directory, relative to the project root"},)"
            R"("match":{"type":"string","description":"*.hh is a name anywhere, )"
            R"(src/**/*.cc a path; * stays in one directory and ** does not"}}})";

        t.run = [root, cap, may](const std::string& args) -> std::string {
            const std::string name = argument(args, "path");
            const std::string want = argument(args, "match");

            const std::string top = under(root, ".");
            const std::string at = under(root, name.empty() ? "." : name);

            struct stat st;

            if(at.empty() || ::stat(at.c_str(), &st) != 0)
                return "error: \"" + name + "\" is not under the project root";

            if(!S_ISDIR(st.st_mode)) return "error: \"" + name + "\" is a file; read_file reads it";

            rules::rule ignored;

            if(!want.empty() && !rules::parse(rules::answer::allow, "read " + want, "", ignored).empty())
                return "error: \"" + want + "\" is not a pattern for files in the project; "
                       "*.hh is one, and src/*.cc";

            const std::string base = at == top ? std::string() : from_root(top, at) + "/";

            // Each once: git gives a file that is in conflict once for each
            // side of it.
            std::set<std::string> found;

            // Far more than a project has, and a bound on being pointed at
            // somebody's home directory.
            const std::size_t most = 200000;

            bool all = true;

            if(kept_by_git(top)) {
                std::string got, err;

                try {
                    if(sys::run(git_in(top, { "ls-files", "-coz", "--exclude-standard", "--",
                                              base.empty() ? "." : ":(literal)" + base }), got, err) != 0)
                        return "error: could not list the files: " + err;
                }
                catch(std::exception& e) {
                    return std::string("error: could not list the files: ") + e.what();
                }

                std::istringstream names(got);

                // Still there, which one that was deleted and not committed
                // is not. A repository inside this one is a name with a `/`.
                for(std::string f; std::getline(names, f, '\0'); )
                    if(::lstat((top + "/" + f).c_str(), &st) == 0) {
                        if(!f.empty() && f.back() == '/') f.pop_back();

                        found.insert(f);
                    }
            }
            else {
                for(const std::string& f : listing::walk(at, most)) found.insert(base + f);

                all = found.size() < most;
            }

            std::vector<std::string> shown;

            // What is denied is not there, as in a search. That there is a
            // `.env` is not its secret, and reading it asks.
            for(const std::string& f : found)
                if((want.empty() || rules::matches(want, f)) &&
                   may.gate.judge(rules::act::read, f, top + "/" + f).says != rules::answer::deny)
                    shown.push_back(f);

            if(shown.empty()) return want.empty() ? "no files" : "no files match";

            // Less than a file may be: it is asked for early, and is in the
            // way for the rest of the conversation.
            return listing::outline(shown, base, std::min(cap, std::size_t(8 * 1024))) +
                   (all ? "" : "\n[there are more than could be looked at]");
        };

        out.push_back(t);
    }

    // **Only when one was named.**  A jcode given no --build has no way to run
    // anything at all, which is the default this arc is under instruction to
    // keep. And not beside a shell: with two ways to do one thing a model has to
    // choose, and what is right for one has to be put right for the other.
    if(!build.empty() && !may.commands) {
        const tool t = build_tool(root, build, may);

        if(!t.name.empty()) out.push_back(t);
    }

    if(may.commands) out.push_back(command_tool(root, may, build));

    return out;
}

namespace {

/** What a turn costs to send, by the same estimate as everything else. */
std::size_t cost_of(const ai::message& m) {
    std::size_t c = estimate_tokens(m.content) + 4;   // the role's markup

    for(const auto& t : m.tool_calls)
        c += estimate_tokens(t.name) + estimate_tokens(t.arguments);

    return c;
}

std::string both_ends(const std::string& text, std::size_t cap);

/** How the line begins that tells a model that there are no more tools. */
const char* const NO_MORE = "\n\n[No more tools will be run for this request: ";

}

conversation converse(std::vector<ai::message> turns,
                      const std::vector<tool>& tools,
                      const exchange& send,
                      const bounds& within,
                      const watcher& seen)
{
    conversation out;

    const std::string declared = declare(tools);

    // What has been asked and answered, and how many times.
    std::map<std::string, unsigned int> before;

    // How much of `within.context` there is, and how much is kept for the
    // answer. What the server counted, where it counts.
    std::size_t used = 0;
    const std::size_t answer = within.context / 8;

    // The least that a result is worth having in. With less a call is not run.
    const std::size_t least = within.context / 64;

    std::vector<std::size_t> earlier = within.earlier;

    // **Before a call is refused** (#600). A quarter at once, since each time
    // is one that the server has the conversation to read again from its start.
    const auto make_room = [&](std::size_t need) {
        // Exactly full is full, as it is below, where it would be the end.
        if(!within.context || used + need + answer < within.context) return;

        while(!earlier.empty() && used + need + answer > within.context - within.context / 4) {
            const std::size_t n = std::min(earlier.front(), turns.size() - 1);
            std::size_t freed = 0;

            for(std::size_t i = 1; i <= n; i++) freed += cost_of(turns[i]);

            turns.erase(turns.begin() + 1, turns.begin() + 1 + std::ptrdiff_t(n));

            // What was thought is tied to all that was before it (#548), and
            // would be refused with less. All of it or none.
            for(ai::message& m : turns) m.blocks.clear();

            earlier.erase(earlier.begin());

            used -= std::min(used, freed);
            out.let_go++;
            out.turns_gone += n;
        }
    };

    const auto left = [&]() { return within.context > used + answer ? within.context - used - answer : 0; };

    // Rounds in a row in which nothing that was asked for fitted.
    unsigned int starved = 0;

    for(;;) {
        out.rounds++;

        ai::openai::answer a;

        try { a = send(turns, declared); }
        catch(std::exception& e) {
            out.turns = turns;
            out.why = ending::failed;
            out.detail = e.what();

            return out;
        }

        // **Calls written as text, lifted here when the server did not**
        // (#499). system_prompt() asks for `<tool_call>` markup, because
        // Qwen's own is not stable, and jicuna lifts it out of the model's
        // text on the server side. A server that offers the tools natively
        // leaves the model two instructions, and Claude has answered both
        // ways on the same request: natively once, and in the markup the
        // prompt asked for the next time -- which ended the conversation
        // here, because only structured calls continue it. The same
        // calls_in() jicuna uses, so a reply means the same either way;
        // against jicuna this finds nothing, the server having taken them.
        //
        // Not where the reply goes back as it came: what is taken out of it here
        // would be in it there.
        if(a.calls.empty() && !tools.empty() && a.blocks.empty()) {
            std::string rest;

            std::vector<ai::openai::call> lifted =
                ai::openai::calls_in(a.content, rest);

            if(!lifted.empty()) {
                a.calls = lifted;
                a.content = rest;
            }
        }

        // The model's own turn, carrying the calls it made -- see converse()
        // in the header for why the calls and not only their results.
        ai::message said;

        said.role = "assistant";
        said.content = a.content;

        // **Told that there are no more, and it asked.** Its calls are left
        // out of the conversation, having no results that a next prompt could
        // have after them; see #336.
        if(!out.cut.empty() && !a.calls.empty()) {
            out.replies.push_back(a.content);

            if(!a.content.empty()) turns.push_back(said);

            out.turns = turns;
            out.why = ending::bounded;
            out.detail = out.cut + ", and it was told to answer with what it had";

            return out;
        }

        // **Every call has an id before it is recorded** (#499), because its
        // result has to name it and the two must agree. The server's when it
        // sent one; otherwise invented here, unique across the conversation
        // -- the turn count is -- rather than left to calls_json, whose
        // `call_N` restarts at every turn and is invisible to the result.
        for(std::size_t i = 0; i < a.calls.size(); i++)
            if(a.calls[i].id.empty())
                a.calls[i].id = "call_" + std::to_string(turns.size()) + "_" +
                                std::to_string(i);

        for(std::size_t i = 0; i < a.calls.size(); i++)
            said.tool_calls.push_back({ a.calls[i].id, a.calls[i].name,
                                        a.calls[i].arguments });

        said.blocks = a.blocks;

        turns.push_back(said);

        // Every reply, not only the last: one that asks for a tool can carry
        // an edit too (#469), and gather() is what reads them.
        out.replies.push_back(a.content);

        if(a.calls.empty()) {
            out.turns = turns;
            out.text = a.content;
            out.why = ending::answered;

            return out;
        }

        if(a.prompt_tokens) used = a.prompt_tokens + a.completion_tokens;
        else {
            used = estimate_tokens(declared);

            for(const ai::message& m : turns) used += cost_of(m);
        }

        std::string round;
        bool fitted = false;

        for(std::size_t i = 0; i < a.calls.size(); i++) {
            const ai::openai::call& c = a.calls[i];

            ran did;

            did.name = c.name;
            did.arguments = c.arguments;

            std::string result;

            make_room(least);

            // **Not run, and it is told so.** It was run and then told of an
            // error, and went on as if it had not been: a model whose build had
            // passed said that nothing was written.
            if(within.context && left() < least) {
                result = "error: this was not run. There is no room left in this conversation for what it would "
                         "answer. Say what you have, and what is still to be done.";
                round += c.name + '\0' + c.arguments + '\0' + "no room" + '\0';

                did.known = true;
                did.failed = "not run, there being no room left for what it would answer";

                if(seen) seen(did);

                out.calls.push_back(did);

                ai::message back;

                back.role = "tool";
                back.content = result;
                back.tool_call_id = c.id;

                turns.push_back(back);

                used += estimate_tokens(result);

                continue;
            }

            const tool* found = 0;

            for(std::size_t j = 0; j < tools.size(); j++)
                if(tools[j].name == c.name) { found = &tools[j]; break; }

            did.known = found != 0;

            if(seen) seen(did);

            if(!found)
                // Sent back rather than dropped: a model waiting for an answer
                // it will never get asks again, forever, and the bound above
                // becomes the only thing that stops it.
                result = "error: no tool called \"" + c.name + "\"";
            else {
                try { result = found->run(c.arguments); }
                catch(std::exception& e) {
                    did.failed = e.what();

                    if(seen) seen(did);

                    result = std::string("error: ") + e.what();
                }
            }

            // **Held to the room there is** (#501). `context` was kept to by
            // the files and the conversation, and a result went in whatever
            // its length: one prompt of 32,768 sent 83,071 bytes of them.
            const std::size_t takes = estimate_tokens(result);

            make_room(takes);

            if(within.context && takes > left()) {
                // It ran, so it says that, and how it ended. Half of what there
                // is, or the next one would have none.
                result = "[It was run, and what it answered is too long for what is left of this conversation: about " +
                         std::to_string(takes) + " tokens, with room for about " + std::to_string(left()) +
                         ". This is some of it, from both ends. Ask for less, such as some of the lines, or answer with "
                         "what you have.]\n" + both_ends(result, std::size_t(double(left()) / 2 * BYTES_PER_TOKEN));

                // Not the number, which is less each time it asks.
                round += c.name + '\0' + c.arguments + '\0' + "too long" + '\0';
            }
            else {
                round += c.name + '\0' + c.arguments + '\0' + result + '\0';
                fitted = true;
            }

            used += estimate_tokens(result);

            out.calls.push_back(did);

            ai::message back;

            back.role = "tool";
            back.content = result;
            back.tool_call_id = c.id;

            turns.push_back(back);
        }

        starved = fitted ? 0 : starved + 1;

        if(within.rounds && out.rounds >= within.rounds)
            out.cut = "it had used its " + std::to_string(within.rounds) +
                      (within.rounds == 1 ? " round" : " rounds") + " of tools";
        else if(++before[round] >= 3)
            out.cut = "it had asked for the same thing three times and been told the same";
        else if(within.context && (used + answer >= within.context || starved >= 3))
            out.cut = "the conversation had come to the " + std::to_string(within.context) +
                      " tokens it may be";

        // In the last result and not as a turn of its own: after a result it
        // is the model's turn, and some servers hold to that.
        if(!out.cut.empty())
            turns.back().content += NO_MORE + out.cut +
                                    ". Answer now with what you have, and say what you did not get to.]";
        else if(within.heard) {
            const std::string said = within.heard(within.context ? left() : std::string::npos);

            if(!said.empty()) {
                turns.push_back({ "user", said });
                used += cost_of(turns.back());

                // The same call can have another reason now.
                before.clear();
                starved = 0;
            }
        }
    }
}

namespace {

/**
 * `text` without a code fence around it: true, with what was inside and the
 * fence's language, when its first line opens a fence and its last closes
 * one (#478). The text inside keeps its own final newline.
 */
bool unfence(const std::string& text, std::string& inside, std::string& lang) {
    std::vector<std::string> lines;

    {
        std::istringstream in(text);
        std::string line;

        while(std::getline(in, line)) lines.push_back(line);
    }

    std::string open, close;

    if(lines.size() < 2 || !fenced(lines.front(), open) ||
       !fenced(lines.back(), close))
        return false;

    inside.clear();

    for(std::size_t k = 1; k + 1 < lines.size(); k++) inside += lines[k] + "\n";

    lang = open;

    return true;
}

/** The first line of a hunk's search text, for a refusal worth reading. */
std::string first_line_of(const std::string& s) {
    const std::string::size_type at = s.find('\n');

    const std::string one = at == std::string::npos ? s : s.substr(0, at);

    return one.size() > 60 ? one.substr(0, 60) + "..." : one;
}

}

namespace {

/**
 * Search/replace blocks, lifted out before the whole-file parser runs.
 *
 * The same arrangement tool calls get, and for the same reason: to the
 * whole-file parser these markers are prose, so it would skip them in silence
 * and report a reply with nothing in it. Lifting them first lets both formats
 * stay lenient without either having to know about the other.
 *
 * Recognised leniently -- a line beginning `<<<<<<<`, one that trims to
 * `=======`, one beginning `>>>>>>>`. Models put varying words after the
 * angle brackets and aider's own prompt shows two spellings.
 *
 * @param[out] left the text with the blocks removed
 */
std::vector<edit> hunks_in(const std::string& text, std::string& left,
                           const std::vector<std::string>& known,
                           std::vector<std::string>& why)
{
    std::vector<edit> out;

    left.clear();

    std::istringstream in(text);

    std::string line, previous, name;

    // Lines held back because they might turn out to be a filename: the one
    // before an opening marker belongs to the block, not to the prose.
    std::string pending;

    // Whether one is held at all. **An empty line is a line too**: this used
    // to test `pending` for being empty, so an empty line was held and never
    // let go, and every one in the reply was gone before the whole-file
    // parser saw it -- every file jcode wrote whole, from #365 until #464
    // found it, lost every empty line it had, and kept only the blank lines
    // that held a space. Nothing that judged an edit by its non-blank lines
    // could see it, and nothing did.
    bool held = false;

    while(std::getline(in, line)) {
        const std::string trimmed = util::trim(line);

        if(trimmed.compare(0, 7, "<<<<<<<") != 0) {
            if(held) left += pending + "\n";

            pending = line;
            held = true;

            if(!trimmed.empty()) previous = trimmed;

            continue;
        }

        // The line before the marker is the filename, when there was one.
        std::string who = util::trim(pending);

        pending.clear();
        held = false;

        // What was assumed to arrive at *this block's* name, which is
        // attached to the edit it names -- see below.
        std::vector<std::string> said;

        // **Cleaned by the same function the whole-file parser uses** (#457).
        // This took the line raw, so every envelope clean() absorbs -- bold,
        // backticks, a heading, a trailing colon, and the `path/to/` prefix
        // pasted back out of the prompt's own example -- was refused in
        // hunks and accepted in whole. Measured against a real model: the
        // prefix one is not exotic, it is what Qwen2.5-Coder-7B sent for a
        // one-line edit, and the edit was refused at containment.
        //
        // clean() also carries the careful version of "a space means prose",
        // which this had open-coded as `find(' ')` -- the careful one lets an
        // exact match against a file that was sent win over the heuristic,
        // so a filename with a space in it survives.
        if(!who.empty()) who = clean(who, known, said);

        if(who.empty()) {
            if(!name.empty())
                said.push_back("no filename before the search block; used the "
                               "one before it: " + name);
            else if(known.size() == 1) {
                name = known[0];

                said.push_back("no filename before the search block; only one "
                               "file was sent: " + name);
            }

            who = name;
        }

        if(who.empty()) {
            // Nothing to attach it to. The text is kept rather than dropped.
            left += line + "\n";

            continue;
        }

        name = who;

        hunk h;

        bool in_replace = false, closed = false;

        while(std::getline(in, line)) {
            const std::string t = util::trim(line);

            if(!in_replace && t == "=======") { in_replace = true; continue; }

            if(t.compare(0, 7, ">>>>>>>") == 0) { closed = true; break; }

            (in_replace ? h.replace : h.search) += line + "\n";
        }

        // **An unterminated block is not an edit.** The same hazard the
        // whole-file parser refuses a half-file for: what is in hand is the
        // beginning of a change, and applying it would be applying half.
        if(!closed) {
            why.push_back(name + ": a search block that never closed was "
                                 "dropped");

            continue;
        }

        // Attach to the edit for this file, so several hunks on one file are
        // one edit applied in order.
        edit* at = 0;

        for(std::size_t i = 0; i < out.size(); i++)
            if(out[i].name == name) { at = &out[i]; break; }

        if(!at) { out.push_back(edit()); at = &out.back(); at->name = name; }

        at->hunks.push_back(h);

        // **Against the edit they are about.** Every guess went into one list
        // that parse() pinned to the *first* edit, so with two files a guess
        // about the second was recorded against the first -- and
        // `edit::guesses` is documented as what was assumed to arrive at
        // *that* edit's name. Once each: three hunks on one file whose name
        // was bolded three times are one guess, not three.
        for(const std::string& g : said)
            if(std::find(at->guesses.begin(), at->guesses.end(), g) ==
               at->guesses.end())
                at->guesses.push_back(g);
    }

    if(held) left += pending + "\n";

    return out;
}

}

reply parse(const std::string& text, const std::vector<std::string>& known) {
    reply out;

    // **Lifted out before the edit parser sees the text**, because to that
    // parser a `<tool_call>` block is prose: it would be skipped in silence
    // and the reply would look like one containing nothing.
    //
    // What is left is parsed as usual, so a model that wrote a file *and*
    // asked for a call gets both read.
    std::string rest = text;

    out.calls = ai::openai::calls_in(text, rest);

    // Then the search/replace blocks, for the same reason and in the same
    // way: what the whole-file parser cannot read it would skip in silence.
    std::vector<std::string> hunk_guesses;

    std::string after_hunks;

    out.edits = hunks_in(rest, after_hunks, known, hunk_guesses);

    if(!out.edits.empty()) {
        // A reply is in one format or the other. Having found hunks, the rest
        // is prose -- and running the whole-file parser over it would read a
        // fenced example as a file to write.
        // What is left in the shared list is about blocks that produced no
        // edit at all -- one that never closed -- so there is no edit of its
        // own to carry it, and the first one does. Name guesses are not here
        // any more: hunks_in attaches each to the edit it is about.
        for(std::size_t i = 0; i < hunk_guesses.size(); i++)
            out.edits[0].guesses.push_back(hunk_guesses[i]);

        return out;
    }

    std::istringstream in(after_hunks);

    std::string line;

    // The last non-blank line seen outside a block: the filename, when the
    // model followed the format.
    std::string candidate;

    // The last name that worked, for a block that arrives without one -- a
    // model correcting itself usually repeats the file it was already on.
    std::string previous;

    bool inside = false;

    // Whether this block's filename was inferred, and what language its
    // opening fence declared.  Together they are how an illustration is told
    // from an edit; see fence_contradicts.
    bool guessed = false;

    std::string opened_with;

    std::string name;
    std::string content;
    std::vector<std::string> why;

    while(std::getline(in, line)) {
        // getline strips the newline; keep the file's own line endings out of
        // the comparison by trimming only for the fence test.
        std::string info;

        if(fenced(line, info)) {
            if(!inside) {
                why.clear();

                name = clean(candidate, known, why);

                // Stated or inferred, which decides how much this trusts the
                // block below -- see fence_contradicts.
                guessed = name.empty();

                if(name.empty()) {
                    if(!previous.empty()) {
                        name = previous;

                        why.push_back("no filename before the fence; used the "
                                      "one before it: " + previous);
                    }
                    else if(known.size() == 1) {
                        name = known.front();

                        why.push_back("no filename before the fence; only one "
                                      "file was sent: " + known.front());
                    }
                }

                // The **opening** fence's language.  fenced() fills `info` on
                // the closing line too, where it is almost always empty, so
                // the one that matters has to be kept.
                opened_with = info;

                inside = true;
                content.clear();

                continue;
            }

            // Closing.
            if(name.empty()) {
                out.refusals.push_back({ std::string(),
                                         "a fenced block with no filename "
                                         "before it, and nothing to infer one "
                                         "from" });
            }
            // **A guessed filename and a contradicting language is not an
            // edit.**  The model illustrated something -- a command, a patch,
            // a config -- and jcode was about to write it over a source file
            // because that file was the only one sent. #364.
            else if(guessed && fence_contradicts(opened_with, name)) {
                out.refusals.push_back({ name,
                                         "a ```" + opened_with + " block with "
                                         "no filename before it, which cannot "
                                         "be the contents of \"" + name +
                                         "\" -- read as an illustration "
                                         "rather than an edit" });
            }
            else {
                edit e;

                e.name = name;
                e.content = content;
                e.guesses = why;

                out.edits.push_back(e);

                previous = name;
            }

            inside = false;
            candidate.clear();

            continue;
        }

        if(inside) {
            content += line;
            content += "\n";

            continue;
        }

        if(!util::trim(line).empty()) candidate = line;
    }

    // **The one that matters.**  A reply that stopped inside a block was cut
    // short -- the context wall, an interrupted generation, a dropped
    // connection -- and what is in hand is the beginning of a file.  Writing
    // it would leave a corrupted file where a whole one was.
    if(inside) {
        out.refusals.push_back({ name,
                                 "the reply ended inside a fenced block, so "
                                 "this file is only as complete as the reply "
                                 "was; nothing was written" });
    }

    // **One block per file wins, and it is the last.**
    //
    // A reply that illustrates before it answers produces several blocks for
    // the same name -- measured, a model asked to fix three functions wrote
    // six snippets and then the file, and jcode announced seven writes of
    // util.c. apply() wrote them in order, so the file ended as the last one
    // anyway; what the other six bought was six announcements of a write that
    // did not survive, and six passes over the disk.
    //
    // The last is kept because that is what the sequence already produced,
    // and because a model correcting itself mid-reply means the correction.
    // The superseded ones are refusals rather than silence: a reply needing
    // this is not in the format that was asked for, and the user should see
    // how far off it was.
    std::vector<edit> kept;

    for(std::size_t i = 0; i < out.edits.size(); i++) {
        std::size_t later = out.edits.size();

        for(std::size_t j = i + 1; j < out.edits.size(); j++)
            if(out.edits[j].name == out.edits[i].name) { later = j; break; }

        if(later == out.edits.size()) { kept.push_back(out.edits[i]); continue; }

        out.refusals.push_back({ out.edits[i].name,
                                 "a later block in the same reply gave this "
                                 "file again, so this one was superseded" });
    }

    out.edits.swap(kept);

    return out;
}

namespace {

/** "no filename before ...": the guess that a block had no name of its own. */
bool nameless(const edit& e) {
    for(const std::string& g : e.guesses)
        if(g.find("no filename before") != std::string::npos) return true;

    return false;
}

std::string of(unsigned int k, unsigned int n) {
    return "reply " + std::to_string(k) + " of " + std::to_string(n);
}

}

reply gather(const std::vector<std::string>& replies,
             const std::vector<std::string>& known)
{
    if(replies.size() == 1) return parse(replies[0], known);

    reply out;

    const unsigned int n = static_cast<unsigned int>(replies.size());

    for(unsigned int k = 1; k <= n; k++) {
        const reply one = parse(replies[k - 1], known);

        const bool last = k == n;

        // Refusals keep which reply they were about, when it was not the
        // last: "the reply ended inside a fenced block" means something
        // different two rounds before the end.
        for(refusal f : one.refusals) {
            if(!last) f.why = "in " + of(k, n) + ": " + f.why;

            out.refusals.push_back(f);
        }

        out.calls.insert(out.calls.end(), one.calls.begin(), one.calls.end());

        for(edit e : one.edits) {
            // A quote of the code a model is about to ask about, given the
            // only name there was; see the header.
            if(!last && nameless(e)) {
                out.refusals.push_back({ e.name,
                                         "a block with no filename of its own, "
                                         "in " + of(k, n) + ", which went on to "
                                         "ask for a tool -- read as the model "
                                         "showing what it was looking up, not "
                                         "as an edit" });

                continue;
            }

            e.in_reply = k;
            e.of_replies = n;

            // **One block per file wins, and it is the last**, across the
            // conversation as inside one reply.
            for(auto at = out.edits.begin(); at != out.edits.end();) {
                if(at->name != e.name) { ++at; continue; }

                out.refusals.push_back({ at->name,
                                         of(k, n) + " gave this file again, so "
                                         "the block from " +
                                         of(at->in_reply, n) +
                                         " was superseded" });

                at = out.edits.erase(at);
            }

            out.edits.push_back(e);
        }
    }

    return out;
}

namespace {

/**
 * What stands where a result was (#550).
 *
 * **That it was there, and was read.** This said that the result was "not
 * repeated: call again", and a model had nothing else to go by: that is what
 * its call had answered. A careful one concluded that it had never seen the
 * file, said that what it had told somebody about it was made up, and read it
 * all again. It had been right.
 */
std::string result_note(const std::string& bytes, bool read) {
    return "[the result was here, " + bytes + " bytes, and you " +
           (read ? "had read it when you wrote what follows; it was taken out afterwards to save "
                   "room. Call again for it as it is now]"
                 : "were stopped before you could read it. Call again for it]");
}

/** The first turn after the last thing the model said: a result from there on
 *  never reached it, the prompt having been stopped. */
std::size_t unread_from(const std::vector<ai::message>& turns) {
    std::size_t at = turns.size();

    while(at && turns[at - 1].role != "assistant") at--;

    return at;
}

/** And where an edit was, for a person too, who sees it in a resumed
 *  session. */
std::string edit_note(const std::string& name, bool wrote) {
    return "[a complete edit to " + name + " was here, and was " + (wrote ? "" : "not ") +
           "written to the file; it was taken out afterwards to save room]";
}

/**
 * A reply with its edit blocks replaced by a line saying what each was --
 * see remember(). What counts as an edit is what parse() counts: in a reply
 * with search/replace blocks those, and its fences are prose; otherwise its
 * fences. A block's name is the line before it, cleaned, or the block's
 * before it, or the only file sent.
 */
std::string elide(const std::string& text,
                  const std::vector<std::string>& written,
                  const std::vector<std::string>& known)
{
    std::vector<std::string> lines;

    {
        std::istringstream in(text);
        std::string line;

        while(std::getline(in, line)) lines.push_back(line);
    }

    // **One format or the other, as parse() reads it.** A fence in a reply
    // that has hunks is an aside -- and taking it for an edit would give it
    // the hunk's file and replace the aside with a line about that file.
    bool hunks = false;

    for(const std::string& l : lines)
        if(util::trim(l).compare(0, 7, "<<<<<<<") == 0) hunks = true;

    std::vector<std::string> kept;

    std::string last;

    for(std::size_t i = 0; i < lines.size();) {
        std::string info;

        const bool hunk = util::trim(lines[i]).compare(0, 7, "<<<<<<<") == 0;
        const bool fence = !hunks && fenced(lines[i], info);

        if(!hunk && !fence) { kept.push_back(lines[i++]); continue; }

        std::size_t end = i + 1;

        if(hunk)
            while(end < lines.size() &&
                  util::trim(lines[end]).compare(0, 7, ">>>>>>>") != 0)
                end++;
        else
            while(end < lines.size() && !fenced(lines[end], info)) end++;

        // A block that never closed was not an edit, and is kept as it came.
        if(end >= lines.size()) {
            while(i < lines.size()) kept.push_back(lines[i++]);

            break;
        }

        std::size_t at = kept.size();

        while(at > 0 && util::trim(kept[at - 1]).empty()) at--;

        std::vector<std::string> why;

        std::string name = at > 0 ? clean(kept[at - 1], known, why)
                                  : std::string();

        const bool named = !name.empty();

        if(!named) name = !last.empty() ? last
                        : known.size() == 1 ? known[0] : std::string();

        if(name.empty()) {
            // Code with no file to belong to is an illustration, and prose.
            for(; i <= end; i++) kept.push_back(lines[i]);

            continue;
        }

        if(named) kept.erase(kept.begin() + std::ptrdiff_t(at - 1), kept.end());

        const bool wrote =
            std::find(written.begin(), written.end(), name) != written.end();

        const std::string note = edit_note(name, wrote);

        // Three hunks on one file are one edit, said once.
        if(kept.empty() || kept.back() != note) kept.push_back(note);

        last = name;
        i = end + 1;
    }

    std::string out;

    for(std::size_t k = 0; k < kept.size(); k++)
        out += kept[k] + (k + 1 < kept.size() ? "\n" : "");

    return out;
}

}

std::vector<ai::message> remember(const std::vector<ai::message>& ended,
                                  const std::string& request,
                                  const std::vector<std::string>& written,
                                  const std::vector<std::string>& known)
{
    std::vector<ai::message> out;

    bool first = true;

    const std::size_t unread = unread_from(ended);

    for(const ai::message& m : ended) {
        if(m.role == "system") continue;

        ai::message k = m;

        // Tied to what is taken out here, and it is over (#548).
        k.blocks.clear();

        // That was about this prompt, and the next one has its tools.
        if(m.role == "tool") k.content = m.content.substr(0, m.content.rfind(NO_MORE));

        if(m.role == "user" && first) {
            k.content = request;
            first = false;
        }
        else if(m.role == "assistant")
            k.content = elide(m.content, written, known);
        // **A refusal is kept**: it is a line, it does not go stale the way a
        // file does, and without it the same thing is asked for again.
        else if(m.role == "tool" && m.content.compare(0, STAYS.size(), STAYS) != 0 &&
                !(k.content.compare(0, 7, "error: ") == 0 && k.content.size() < 500))
            k.content = result_note(std::to_string(k.content.size()),
                                    std::size_t(&m - &ended[0]) < unread);

        out.push_back(k);
    }

    return out;
}

std::string about_earlier(bool resumed) {
    // Not that it was right: that it was not made up. A model has to be able
    // to find that it was wrong.
    return std::string("\n\nThis conversation goes back over earlier requests. What was read and what was ") +
           "changed for them has been taken out since, to save room, and a line in brackets is "
           "where it was. What you said then you said with all of it in front of you, so that "
           "you cannot see it now is no reason to doubt it, though the files may have changed "
           "since. Read a file again when you need what is in it now, and not to check that "
           "you had read it.\n" +
           (resumed ? "\nThe session was saved and has been opened again since some of it, perhaps by a newer "
                      "juanaco or with other settings. Your tools are as they are described now: what was "
                      "refused or missing before may work, so try it again before you say that it cannot be "
                      "done.\n" : "");
}

const char* const CUT_OFF = "[juanaco ended here, in the middle of this request, and has been opened again. What is above had been done; "
                            "of what came after nothing is known, so look before you go on.]";

std::string ask_for_note() {
    return "Write a note that this work can go on from. It is for yourself: after it you will have the note and the "
           "last request or two, and nothing else of this conversation, so what is not in it is gone.\n\n"
           "- What the user wants, in their own words where those matter, and first of all what they have asked for "
           "that still holds: how to work, what not to do, what to do when something happens.\n"
           "- What was decided, and why, so that it is not decided again.\n"
           "- How things are now: the branch, the files that were changed, what is written, tested, staged or "
           "committed, and the commands that worked.\n"
           "- What is still to be done, and what waits for whom.\n"
           "- What was found out that cost some effort, with names of files and numbers.\n\n"
           "Only what is so by this conversation. Where you are not sure, say so and do not guess. Leave out what "
           "is over and done with, and what can be read in the files. At most about 1,500 words. Answer with the "
           "note alone: send no files and call no tools.";
}

namespace {

const std::string SAID_MEANWHILE = "[The user sent this while you were at work on the request above, which still stands unless this says otherwise:]\n\n";

}

std::string meanwhile(const std::string& typed) { return SAID_MEANWHILE + typed; }

bool is_meanwhile(const std::string& text, std::string& typed) {
    if(text.compare(0, SAID_MEANWHILE.size(), SAID_MEANWHILE) != 0) return false;

    typed = text.substr(SAID_MEANWHILE.size());

    return true;
}

std::vector<ai::message> noted(const std::string& note) {
    return { { "user", NOTED }, { "assistant", note } };
}

void reword(std::vector<ai::message>& turns) {
    const auto between = [](const std::string& l, const std::string& from, const std::string& to,
                            std::string& what) {
        if(l.size() <= from.size() + to.size() || l.compare(0, from.size(), from) != 0 ||
           l.compare(l.size() - to.size(), to.size(), to) != 0)
            return false;

        what = l.substr(from.size(), l.size() - from.size() - to.size());

        return true;
    };

    const std::size_t unread = unread_from(turns);

    for(ai::message& m : turns) {
        std::string what;

        if(m.role == "tool") {
            if(between(m.content, "[an earlier result of ",
                       " bytes, not repeated: call again for it as it is now]", what) &&
               what.find_first_not_of("0123456789") == std::string::npos)
                m.content = result_note(what, std::size_t(&m - &turns[0]) < unread);

            continue;
        }

        if(m.role != "assistant" || m.content.find("[an edit to ") == std::string::npos) continue;

        std::string out;

        for(std::size_t at = 0; at <= m.content.size(); ) {
            const std::size_t nl = std::min(m.content.find('\n', at), m.content.size());

            std::string l = m.content.substr(at, nl - at);

            if(between(l, "[an edit to ", " was here, and was not written]", what)) l = edit_note(what, false);
            else if(between(l, "[an edit to ", " was here, and was written; it is not repeated, because the "
                                               "file has changed since]", what)) l = edit_note(what, true);

            out += l;

            if(nl < m.content.size()) out += '\n';

            at = nl + 1;
        }

        m.content = out;
    }
}

std::vector<ai::message> fit(const std::vector<std::vector<ai::message> >& earlier,
                             std::size_t budget, std::size_t& forgotten,
                             std::size_t& cost)
{
    cost = 0;

    std::size_t keep = 0;

    // Newest first, and stopping at the first that does not fit: keeping an
    // older prompt past a newer one that was dropped would hand the model a
    // conversation with a hole in the middle of it.
    for(std::size_t k = earlier.size(); k > 0; k--) {
        std::size_t one = 0;

        for(const ai::message& m : earlier[k - 1]) one += cost_of(m);

        if(cost + one > budget) break;

        cost += one;
        keep++;
    }

    forgotten = earlier.size() - keep;

    std::vector<ai::message> out;

    for(std::size_t k = forgotten; k < earlier.size(); k++)
        out.insert(out.end(), earlier[k].begin(), earlier[k].end());

    return out;
}

namespace {

/** The resolved directory a name lands in, or empty if it cannot be had. */
std::string parent_of(const std::string& root, const std::string& name) {
    const std::string full = root + "/" + name;

    const std::string::size_type at = full.find_last_of('/');

    const std::string dir = at == std::string::npos ? full : full.substr(0, at);

    char buf[PATH_MAX];

    if(!::realpath(dir.c_str(), buf)) return std::string();

    return std::string(buf);
}

bool inside_root(const std::string& resolved_root, const std::string& dir) {
    if(dir == resolved_root) return true;

    // The separator matters: /rootlike must not pass for being under /root.
    return dir.size() > resolved_root.size() &&
           dir.compare(0, resolved_root.size(), resolved_root) == 0 &&
           dir[resolved_root.size()] == '/';
}

std::string slurp(const std::string& path, bool& found) {
    std::ifstream in(path, std::ios::binary);

    found = bool(in);

    if(!found) return std::string();

    std::ostringstream all;

    all << in.rdbuf();

    return all.str();
}

}

namespace {

/** The lines of a text, each keeping its newline; a last line may have none. */
std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> out;

    std::size_t from = 0;

    while(from < text.size()) {
        const std::size_t nl = text.find('\n', from);

        if(nl == std::string::npos) { out.push_back(text.substr(from)); break; }

        out.push_back(text.substr(from, nl + 1 - from));

        from = nl + 1;
    }

    return out;
}

/** A line as placement compares it: no trailing space, tab, CR or newline. */
std::string bare(const std::string& line) {
    std::size_t n = line.size();

    while(n && (line[n - 1] == '\n' || line[n - 1] == '\r' ||
                line[n - 1] == ' ' || line[n - 1] == '\t')) n--;

    return line.substr(0, n);
}

bool blank(const std::string& line) {
    for(char c : line) if(!std::isspace(static_cast<unsigned char>(c))) return false;

    return true;
}

typedef std::vector<std::pair<std::size_t, std::size_t> > pairs_t;

/**
 * The most cells align() will spend lining two runs up: sixteen megabytes.
 *
 * Its table has a row for each line of the block's run and a column for each
 * of the file's, and a run is what lies between two lines unique to both --
 * a few lines, in code, even when the file side is the rest of a long file --
 * less whatever the two share at their start, which costs nothing. What
 * comes near this is thousands of lines alike on both sides and changed near
 * their start: a table of data, not code, and refused rather than paid for.
 */
const std::size_t ALIGN_CELLS = std::size_t(1) << 22;

/**
 * Line a run of the block, `b`, up against a run of the file, `a`, from the
 * start of each. Pairs are (line in a, line in b).
 *
 * **Between two anchors** (`to_edge` false) all of `a` is the block's to
 * account for, and the most lines in common wins, matched as early in `a` as
 * they can be -- so that two snippets pasted together show the run of the
 * file between them as the gap it is, not as a match against the copy of
 * `return y; }` in the function they left out.
 *
 * **Beyond the first or last anchor** (`to_edge`) `a` runs on to the edge of
 * the file, and only part of it is the block's: the part that ends on the
 * run's own last line -- the block's last line, or its first, which place()
 * hands over with both runs reversed -- and of those the **cheapest to
 * account for**. Each line of the file the block passes over costs one, as
 * does each line of the block that matches nothing, and the file beyond the
 * part is free; between two that cost the same, the one with more lines in
 * common. When that line is nowhere in `a`, the cheapest part of any kind,
 * and place() decides what an unmatched end means.
 *
 * Neither half is decoration. Most lines in common was the first rule here,
 * and it matched a block that added a line to a function and changed its
 * `return y;` to the `return x;` two later functions had to theirs, and wrote
 * it over the three functions in between: cheapest is what stops that.
 * Cheapest alone was the second, and it refused a function whose last two
 * lines became one, because leaving both of the block's lines unmatched cost
 * less than replacing three lines with two, and an unmatched last line is a
 * part with no known end: ending on the run's own last line is what stops
 * that.
 *
 * False, with nothing matched, when the two are too long to line up within
 * ALIGN_CELLS.
 */
bool align(const std::vector<std::size_t>& a, const std::vector<std::size_t>& b,
           bool to_edge, pairs_t& out)
{
    out.clear();

    // A start the two share is matched as it stands, which is where either
    // rule would put it anyway: a run the block reproduces is never the
    // table's to pay for.
    std::size_t same = 0;

    while(same < a.size() && same < b.size() && a[same] == b[same]) {
        out.push_back({ same, same });
        same++;
    }

    const std::size_t n = b.size() - same, m = a.size() - same;

    if(!n || !m) return true;

    if(n + 1 > ALIGN_CELLS / (m + 1)) { out.clear(); return false; }

    std::vector<unsigned> table((n + 1) * (m + 1), 0);

    auto dp = [&](std::size_t x, std::size_t y) -> unsigned& {
        return table[x * (m + 1) + y];
    };

    // The rest, from where they first differ: element x of the block's run
    // is b[same + x - 1] here, and y of the file's a[same + y - 1].
    auto same_line = [&](std::size_t x, std::size_t y) {
        return b[same + x - 1] == a[same + y - 1];
    };

    for(std::size_t x = 1; x <= n; x++)
        for(std::size_t y = 1; y <= m; y++)
            dp(x, y) = same_line(x, y) ? dp(x - 1, y - 1) + 1
                                       : std::max(dp(x - 1, y), dp(x, y - 1));

    // How much of the file's run is the block's: y lines of it, and the
    // block's x0 lines lined up within them.
    std::size_t y = 0, x0 = n;

    pairs_t rest;

    if(to_edge) {
        // k lines of the file with `matched` of them in common cost
        // (k - matched) + (n - matched).
        auto cost = [&](std::size_t k, std::size_t matched) {
            return k + n - 2 * matched;
        };

        // Ending on the block's last line, matched to the file's line k.
        std::size_t end = 0;

        for(std::size_t k = 1; k <= m; k++) {
            if(!same_line(n, k)) continue;

            const std::size_t now = dp(n - 1, k - 1) + 1;
            const std::size_t was = end ? dp(n - 1, end - 1) + 1 : 0;

            if(!end || cost(k, now) < cost(end, was) ||
               (cost(k, now) == cost(end, was) && now > was))
                end = k;
        }

        if(end) {
            rest.push_back({ same + end - 1, same + n - 1 });

            y = end - 1;
            x0 = n - 1;
        }
        else
            for(std::size_t k = 1; k <= m; k++)
                if(cost(k, dp(n, k)) < cost(y, dp(n, y)) ||
                   (cost(k, dp(n, k)) == cost(y, dp(n, y)) && dp(n, k) > dp(n, y)))
                    y = k;
    }
    else
        // The shortest stretch of the run that does as well as all of it.
        while(dp(n, y) < dp(n, m)) y++;

    for(std::size_t x = x0; x && y;) {
        if(same_line(x, y) && dp(x, y) == dp(x - 1, y - 1) + 1) {
            rest.push_back({ same + y - 1, same + x - 1 });
            x--;
            y--;
        }
        else if(dp(x - 1, y) >= dp(x, y - 1)) x--;
        else y--;
    }

    out.insert(out.end(), rest.rbegin(), rest.rend());

    return true;
}

/** `1 line`, `4 lines`. */
std::string lines(std::size_t n) {
    return std::to_string(n) + (n == 1 ? " line" : " lines");
}

/** Where a whole-file block goes in the file, or why it cannot go anywhere. */
struct placement {
    bool ok = false;
    std::string content;      ///< the file as it would be
    std::size_t from = 0;     ///< the first line replaced, from one
    std::size_t to = 0;       ///< and the last
    std::string why;          ///< when not ok
};

/**
 * Put a block where it belongs in the file, rather than over all of it (#464).
 *
 * ## The assumption this replaces
 *
 * A whole-file block was taken to *be* the whole file, and that one
 * assumption was the only way jcode could destroy one. Asked for whole files,
 * a model sometimes returns only the part it changed, and the measurement in
 * tools/edit-formats watched that turn a 1074-line openai.cc into the 22
 * lines of one function, a 203-line sampler.cc into 8, and a 297-line
 * listener.cc into the same file without its licence and `#include`s -- each
 * reported `written`, and in two of the three the change itself was right.
 *
 * So a block replaces **the part of the file it accounts for**. A well-formed
 * whole file accounts for all of it and replaces it, exactly as before; a
 * block that is one function replaces that function.
 *
 * ## How it is placed
 *
 * By the lines that occur exactly once in the file and exactly once in the
 * block, chained in order -- patience diff's idea, and for the same reason: a
 * unique line says where it is, and `}` or `return true;` says nothing. Every
 * other line of the block is then lined up against the file's, between two of
 * those anchors and beyond the first and last, by align() -- whose comment
 * says why those are two different rules, each learned from a case the other
 * got wrong. That is how a function's closing brace is found even when the
 * line before it changed, which the first version, widening each anchor over
 * identical neighbours, could not do.
 *
 * **Blank lines are invisible to all of it.** They carry no position, and
 * models add and drop them freely: an earlier version counted them, and
 * refused two correct whole-file edits because the model had collapsed a
 * blank line at the end of each.
 *
 * ## What a part of the file may do
 *
 * Change what it shows, and nothing else. At each edge, the block's own lines
 * beyond what it shares with the file either do not exist -- it is a part,
 * and the file's lines there are kept -- or are at least as many as the
 * file's there, and replace them: that is a whole file whose first or last
 * lines changed. Fewer is refused, because then where the block begins or
 * ends is not known; that is the shape of a fragment whose first line the
 * model rewrote, and of one with a new comment above the function, and
 * placing either by guesswork would corrupt the lines beside it.
 *
 * And inside, a part may not leave out a run of the file without putting
 * anything in its place. That is the seam between two snippets pasted
 * together, and deleting the code between them is the same destruction in
 * miniature. A *whole* file may leave a run out -- it reproduced everything
 * else, so the gap is a deletion -- which is how whole-file format deletes at
 * all.
 *
 * **What that costs, said out loud.** A fragment that deletes lines inside
 * the code it shows has exactly the seam's shape, and is refused: a whole
 * file or a hunk can delete, and a fragment cannot. And where a block ends
 * among lines that say nothing about where they are, it ends at the nearest,
 * and the file keeps the rest. So a whole file that deletes its last function
 * reads as one that left it out -- refused, or unchanged if that was all it
 * left out -- and one that gives one of its three closing braces a comment
 * keeps the brace as well, which is the one way placement writes a file
 * wrong. That one is a line kept rather than code lost, and not silent: the
 * question says `lines 1-19 of 20`, where a whole file says `20 to 20 lines`.
 *
 * ## The one comparison
 *
 * A block with no line in common with the file that occurs once in each
 * cannot be placed, and replaces the file only if it has at least as many
 * lines -- the edge rule above, applied to both edges at once. That is what
 * lets a one-line file be edited at all, and what refuses a block holding
 * only a new function instead of writing it over everything. It also refuses
 * a whole file rewritten shorter that keeps no line the old one had once
 * only, which is the price.
 */
placement place(const std::string& had, const std::string& want) {
    placement p;

    const std::vector<std::string> a = lines_of(had);
    const std::vector<std::string> b = lines_of(want);

    // The non-blank lines, each as a number -- one per distinct line, so that
    // lines compare as integers -- and where each one really is.
    std::unordered_map<std::string, std::size_t> id;

    auto number = [&](const std::string& line) {
        return id.emplace(bare(line), id.size()).first->second;
    };

    std::vector<std::size_t> ia, ib, na, nb;

    for(std::size_t k = 0; k < a.size(); k++)
        if(!blank(a[k])) { ia.push_back(k); na.push_back(number(a[k])); }

    for(std::size_t k = 0; k < b.size(); k++)
        if(!blank(b[k])) { ib.push_back(k); nb.push_back(number(b[k])); }

    std::vector<std::size_t> in_a(id.size(), 0), in_b(id.size(), 0);
    std::vector<std::size_t> where(id.size(), 0);

    for(std::size_t i = 0; i < na.size(); i++) { in_a[na[i]]++; where[na[i]] = i; }

    for(std::size_t x : nb) in_b[x]++;

    // (line in the file, line in the block) for every line unique to both,
    // in the block's order.
    pairs_t pairs;

    for(std::size_t j = 0; j < nb.size(); j++)
        if(in_a[nb[j]] == 1 && in_b[nb[j]] == 1) pairs.push_back({ where[nb[j]], j });

    // The longest chain of them in the file's order too: a line the block
    // moved is not evidence of where the block is.
    std::vector<std::size_t> tails;
    std::vector<std::size_t> prev(pairs.size(), pairs.size());

    for(std::size_t k = 0; k < pairs.size(); k++) {
        const auto at = std::lower_bound(tails.begin(), tails.end(), k,
                                         [&](std::size_t t, std::size_t q) {
                                             return pairs[t].first < pairs[q].first;
                                         });

        if(at != tails.begin()) prev[k] = *(at - 1);

        if(at == tails.end()) tails.push_back(k);
        else *at = k;
    }

    pairs_t anchor;

    for(std::size_t k = tails.empty() ? pairs.size() : tails.back();
        k < pairs.size(); k = prev[k])
        anchor.push_back(pairs[k]);

    std::reverse(anchor.begin(), anchor.end());

    if(anchor.empty()) {
        if(nb.size() >= na.size()) {
            p.ok = true;
            p.content = want;
            p.from = a.empty() ? 0 : 1;
            p.to = a.size();

            return p;
        }

        p.why = "this block is shorter than the file and has no line in "
                "common with it that occurs once in each, so where it goes is "
                "not known";

        return p;
    }

    // Every other line, lined up between the anchors and beyond them: the
    // file's lines a0 to a1 against the block's b0 to b1, from a0 -- or,
    // before the first anchor, from a1 backwards.
    pairs_t all;

    bool fits = true;

    auto line_up = [&](std::size_t a0, std::size_t a1, std::size_t b0,
                       std::size_t b1, bool backwards, bool to_edge) {
        std::vector<std::size_t> x(na.begin() + std::ptrdiff_t(a0),
                                   na.begin() + std::ptrdiff_t(a1));
        std::vector<std::size_t> y(nb.begin() + std::ptrdiff_t(b0),
                                   nb.begin() + std::ptrdiff_t(b1));

        if(backwards) {
            std::reverse(x.begin(), x.end());
            std::reverse(y.begin(), y.end());
        }

        pairs_t got;

        if(!align(x, y, to_edge, got)) fits = false;

        if(backwards) {
            std::reverse(got.begin(), got.end());

            for(auto& g : got) g = { a1 - 1 - g.first, b1 - 1 - g.second };
        }
        else
            for(auto& g : got) g = { a0 + g.first, b0 + g.second };

        all.insert(all.end(), got.begin(), got.end());
    };

    line_up(0, anchor.front().first, 0, anchor.front().second, true, true);

    for(std::size_t k = 0; k < anchor.size(); k++) {
        all.push_back(anchor[k]);

        const bool last = k + 1 == anchor.size();

        line_up(anchor[k].first + 1, last ? na.size() : anchor[k + 1].first,
                anchor[k].second + 1, last ? nb.size() : anchor[k + 1].second,
                false, last);
    }

    if(!fits) {
        p.why = "too many of this block's lines are alike to line it up with "
                "the file";

        return p;
    }

    const std::size_t i0 = all.front().first, j0 = all.front().second;
    const std::size_t i1 = all.back().first,  j1 = all.back().second;

    const std::size_t lead_b = j0, lead_a = i0;
    const std::size_t trail_b = nb.size() - 1 - j1, trail_a = na.size() - 1 - i1;

    if(lead_b > 0 && lead_b < lead_a) {
        p.why = (lead_b == 1 ? std::string("this block's first line is")
                             : "this block's first " + lines(lead_b) + " are") +
                " not in the file, so where it begins is not known";

        return p;
    }

    if(trail_b > 0 && trail_b < trail_a) {
        p.why = (trail_b == 1 ? std::string("this block's last line is")
                              : "this block's last " + lines(trail_b) + " are") +
                " not in the file, so where it ends is not known";

        return p;
    }

    const bool head = lead_b > 0 || lead_a == 0;     // reaches the file's start
    const bool tail = trail_b > 0 || trail_a == 0;   // and its end

    // Inside a part: two lines next to each other in the block, with a run of
    // the file between them, is a run the block left out.
    if(!(head && tail))
        for(std::size_t k = 0; k + 1 < all.size(); k++)
            if(all[k + 1].second == all[k].second + 1 &&
               all[k + 1].first > all[k].first + 1) {
                p.why = "this block leaves out " +
                        lines(all[k + 1].first - all[k].first - 1) +
                        " of the file between two parts it shows, and is not "
                        "the whole file";

                return p;
            }

    // In real lines now. At an edge the block reaches, it owns everything to
    // the file's edge, blank lines included; at an edge where it is only a
    // part, the file keeps its own lines -- and its own blank lines -- and
    // the block's are dropped there.
    const std::size_t s = head ? 0 : ia[i0];
    const std::size_t e = tail ? a.size() - 1 : ia[i1];
    const std::size_t bf = head ? 0 : ib[j0];
    const std::size_t bt = tail ? b.size() - 1 : ib[j1];

    std::string out;

    for(std::size_t k = 0; k < s; k++) out += a[k];

    for(std::size_t k = bf; k <= bt; k++) {
        out += b[k];

        // A block whose last line has no newline still needs one when the
        // file goes on after it.
        if(k == bt && !b[k].empty() && b[k].back() != '\n' && e + 1 < a.size())
            out += '\n';
    }

    for(std::size_t k = e + 1; k < a.size(); k++) out += a[k];

    p.ok = true;
    p.content = out;
    p.from = s + 1;
    p.to = e + 1;

    return p;
}

}

std::string origin(const result& r) {
    if(!r.of_replies || r.in_reply == r.of_replies) return std::string();

    return "from reply " + std::to_string(r.in_reply) + " of " +
           std::to_string(r.of_replies) + ", which also asked for a tool";
}

std::string extent(const result& r) {
    if(!r.before) return std::to_string(r.after) + " lines";

    if(r.from == 1 && r.to == r.before)
        return std::to_string(r.before) + " to " + std::to_string(r.after) +
               " lines";

    return "lines " + std::to_string(r.from) + "-" + std::to_string(r.to) +
           " of " + std::to_string(r.before);
}

std::vector<result> apply(const reply& r, const std::string& root, bool dry_run)
{
    std::vector<result> out;

    char rootbuf[PATH_MAX];

    const bool have_root = ::realpath(root.c_str(), rootbuf) != 0;

    const std::string resolved_root = have_root ? std::string(rootbuf)
                                                : std::string();

    for(const refusal& f : r.refusals)
        out.push_back({ f.name, outcome::refused, f.why, {} });

    for(const edit& e : r.edits) {
        result one;

        one.name = e.name;
        one.guesses = e.guesses;
        one.what = outcome::refused;
        one.in_reply = e.in_reply;
        one.of_replies = e.of_replies;

        if(!have_root) {
            one.why = "the root \"" + root + "\" does not resolve";

            out.push_back(one);

            continue;
        }

        if(e.name.empty() || e.name[0] == '/') {
            one.why = "an absolute path, or none at all: \"" + e.name + "\"";

            out.push_back(one);

            continue;
        }

        // Resolution rather than inspection: `..`, a symlink pointing out and
        // an absolute path are one question, and the filesystem answers it.
        // A check that reads the text instead loses to the filesystem, which
        // is what #262 was.
        const std::string dir = parent_of(resolved_root, e.name);

        if(dir.empty()) {
            one.why = "the directory for \"" + e.name + "\" does not exist";

            out.push_back(one);

            continue;
        }

        if(!inside_root(resolved_root, dir)) {
            one.why = "\"" + e.name + "\" resolves to " + dir +
                      ", which is outside " + resolved_root;

            out.push_back(one);

            continue;
        }

        // **And the file, which the directory says nothing about** (#537):
        // one that is a symlink is written where it points.
        std::string full = dir + "/" + e.name.substr(e.name.rfind('/') + 1);

        struct stat link;

        if(::lstat(full.c_str(), &link) == 0 && S_ISLNK(link.st_mode)) {
            char real[PATH_MAX];

            if(!::realpath(full.c_str(), real)) {
                one.why = "\"" + e.name + "\" is a symlink to something that is not there";

                out.push_back(one);

                continue;
            }

            if(!inside_root(resolved_root, real)) {
                one.why = "\"" + e.name + "\" is a symlink to " + real +
                          ", which is outside " + resolved_root;

                out.push_back(one);

                continue;
            }

            full = real;
        }

        one.full = full;

        bool found = false;

        const std::string had = slurp(full, found);

        // **Hunks are resolved here, against the file, not at parse time.**
        // parse() promises a reply is data and touching disk is this
        // function's job -- so a search/replace edit arrives as the changes
        // to make and becomes content exactly here.
        std::string want = e.content;

        // **A block that looks for nothing, where there is nothing, is the
        // file** (#565): what a model writes that wants to make one, and the
        // only way in this format.
        const bool makes = had.empty() && !e.hunks.empty() &&
            e.hunks[0].search.find_first_not_of(" \t\r\n") == std::string::npos;

        if(!e.hunks.empty()) {
            if(!found && !makes) {
                one.why = "\"" + e.name + "\" does not exist, so there is "
                          "nothing for a search block to match; to make it, leave SEARCH empty";

                out.push_back(one);

                continue;
            }

            want = makes ? e.hunks[0].replace : had;

            bool bad = false;

            bool unwrapped = false;

            for(std::size_t h = makes ? 1 : 0; h < e.hunks.size() && !bad; h++) {
                std::string look = e.hunks[h].search;
                std::string put = e.hunks[h].replace;

                // An empty search would match at every position; a model that
                // wrote one meant something it did not say.
                if(look.empty()) {
                    // Most likely it was to be a new file, and there is one
                    // that nobody told the model of.
                    one.why = h ? "a search block with nothing to look for"
                                : "it is there already, with " + std::to_string(had.size()) + " bytes in it that would "
                                  "be lost, and a search block with nothing to look for only makes a new file. Read it "
                                  "first; then change it by what is in it, or use another name";
                    bad = true;

                    break;
                }

                std::string::size_type at = want.find(look);

                // **A search block in a code fence** (#478): the model wrote
                // code in fences everywhere else, and did here too, inside
                // the hunk. Tried only when the text as written matches
                // nothing -- a fence can be real text, in a Markdown file or
                // a doc comment, and an exact match always wins. What is
                // inside then meets the rule every search does, just below:
                // found twice, it is refused as twice. Measured: quant-upper's
                // correct hunk was refused for the fence, and inside it the
                // search matched once.
                std::string inside, lang;

                if(at == std::string::npos && unfence(look, inside, lang) &&
                   !inside.empty()) {
                    const std::string::size_type in = want.find(inside);

                    if(in != std::string::npos) {
                        std::string put_inside, put_lang;

                        if(unfence(put, put_inside, put_lang)) put = put_inside;

                        look = inside;
                        at = in;

                        // Once an edit, however many of its hunks it was.
                        if(!unwrapped)
                            one.guesses.push_back(
                                "a search block was wrapped in a code fence (```" +
                                lang + "); took what was inside it");

                        unwrapped = true;
                    }
                }

                if(at == std::string::npos) {
                    one.why = "a search block does not match anything in \"" +
                              e.name + "\": " + first_line_of(look);
                    bad = true;

                    break;
                }

                // **Twice is a refusal, not a coin toss.** Replacing the
                // first of two identical blocks is a choice the model did not
                // know it was making, and getting it wrong edits the wrong
                // part of the file.
                if(want.find(look, at + 1) != std::string::npos) {
                    one.why = "a search block matches more than once in \"" +
                              e.name + "\": " + first_line_of(look);
                    bad = true;

                    break;
                }

                want = want.substr(0, at) + put + want.substr(at + look.size());
            }

            if(bad) { out.push_back(one); continue; }
        }

        // **A whole-file block goes where it belongs**, not over the file
        // (#464) -- resolved here, against the file, for the same reason the
        // hunks above are: it needs the file, and parse() promises not to
        // touch one. See place() for the rule and what it costs.
        if(found && e.hunks.empty()) {
            const placement at = place(had, e.content);

            if(!at.ok) {
                // A block with no filename of its own was given this one, and
                // the person deciding what to do next should know that.
                bool guessed = false;

                for(const std::string& g : e.guesses)
                    if(g.find("no filename before the fence") != std::string::npos)
                        guessed = true;

                one.why = at.why +
                          (guessed ? std::string(" -- and it had no filename of "
                                                 "its own, so this one was "
                                                 "guessed")
                                   : std::string()) +
                          "; ask for the whole file, or for search/replace hunks";

                out.push_back(one);

                continue;
            }

            want = at.content;

            one.from = at.from;
            one.to = at.to;
        }

        if(found && had == want) {
            // Not "written".  The model returned what it was given, and
            // saying it applied an edit would be the harness lie.
            one.what = outcome::unchanged;

            out.push_back(one);

            continue;
        }

        one.before = found ? lines_of(had).size() : 0;
        one.after = lines_of(want).size();

        // A hunk edit, or a new file, is described by its size; only a placed
        // block names the lines it replaced.
        if(!one.from) {
            one.from = one.before ? 1 : 0;
            one.to = one.before;
        }

        one.what = found ? outcome::written : outcome::created;

        if(!dry_run) {
            std::ofstream to(full, std::ios::binary | std::ios::trunc);

            if(!to) {
                one.what = outcome::refused;
                one.why = "could not open \"" + full + "\" to write";

                out.push_back(one);

                continue;
            }

            to << want;

            to.flush();

            if(!to) {
                one.what = outcome::refused;
                one.why = "the write to \"" + full + "\" failed";
            }
        }

        out.push_back(one);
    }

    return out;
}

delivered deliver(const reply& r, const std::string& root, const teller& say,
             const asker& ask, bool dry_run, std::vector<std::string>* written,
             const guard& may)
{
    delivered out;

    const std::string top = under(root, ".");

    for(const std::string& g : r.guesses()) say("guessed: " + g);

    // Decided first, written second: a person is asked about an edit that is
    // already known to be applicable, rather than being asked and then told
    // it was refused.
    //
    // **Qualified, both calls, and not for tidiness.** An argument of type
    // std::string puts namespace std in the lookup, and `std::apply` is a
    // perfect-forwarding template -- so for a non-const `reply` it beats
    // jcode's `const reply&` overload and fails to compile, from inside
    // <tuple>, nowhere near the call that caused it.
    const std::vector<result> dry = jcode::apply(r, root, true);

    // **And the guesses apply() made**, which parse() could not (#478): a
    // fence around a search block is only known to be one once the file has
    // been looked at. Said before anything is asked, like the rest.
    {
        const std::vector<std::string> said = r.guesses();

        for(const result& d : dry)
            for(const std::string& g : d.guesses) {
                const std::string line = d.name + ": " + g;

                if(std::find(said.begin(), said.end(), line) == said.end())
                    say("guessed: " + line);
            }
    }

    reply going;

    bool stopped = false;

    for(result d : dry) {
        if(d.what == outcome::refused) {
            // A block can be refused *because* it had no usable name, and
            // "refused : why" reads like a formatting accident.
            const std::string line = (d.name.empty() ? std::string("a block") : d.name) + ": " + d.why;

            say("refused " + line);

            // Nothing is put right in a run that writes nothing. And a block
            // that names no file is most often no edit, but some code that an
            // answer has in it: to ask for that again is to ask for ever, and
            // to pay for it. Nor one whose name was a guess of ours.
            bool named = !d.name.empty();

            for(const edit& e : r.edits)
                if(e.name == d.name)
                    for(const std::string& g : e.guesses)
                        if(g.find("no filename before the fence") != std::string::npos) named = false;

            if(!dry_run && named) out.refused.push_back(line);

            continue;
        }

        const std::string real = from_root(top, d.full);

        const rules::ruling said =
            rules::stricter(may.gate.judge(rules::act::edit, real, d.full),
                            may.gate.judge(rules::act::edit, d.name, d.full));

        if(said.says == rules::answer::deny) {
            say("refused " + d.name + ": " + said.why);

            continue;
        }

        d.rule = said.why;

        if(d.what == outcome::unchanged) {
            say(d.name + " is already what the model sent");

            continue;
        }

        // "would written" is what spell() gives, and it is not English. The
        // outcomes are named for what happened, which is the right name
        // everywhere except in front of "would".
        const char* verb = d.what == outcome::created ? "create" : "write";

        if(dry_run) {
            say(std::string("would ") + verb + " " + d.name + ", " + extent(d) +
                (origin(d).empty() ? std::string() : ", " + origin(d)));

            continue;
        }

        // **Stop is not no.** No leaves this file and goes on asking; stop
        // leaves this one and every one after it, and asks nothing more --
        // which is what Escape at a dialog means, and why a person who has
        // seen enough is not made to refuse each remaining file in turn.
        if(stopped) {
            say("left " + d.name + " alone");

            continue;
        }

        const std::string one = std::string(rules::spell(rules::act::edit)) + " " + real;

        if(said.says == rules::answer::ask && !may.bypass && !may.memory->granted.count(one)) {
            const consent c = ask ? ask(d) : consent::no;

            if(c == consent::stop) stopped = true;

            if(c == consent::always) {
                may.memory->granted.insert(one);

                if(may.remembered) may.remembered();
            }
            else if(c != consent::yes) {
                say("left " + d.name + " alone");

                continue;
            }
        }

        for(const edit& e : r.edits)
            if(e.name == d.name) going.edits.push_back(e);
    }

    if(going.edits.empty()) return out;

    if(may.changing) may.changing();

    bool wrote = false;

    for(const result& w : jcode::apply(going, root)) {
        // The size on the record, so a write that took more than it should
        // shows it even under --yes, where nobody was asked (#464).
        const bool landed = w.what == outcome::written ||
                            w.what == outcome::created;

        if(landed && written) written->push_back(w.name);
        if(landed) out.written.push_back(w.name);
        else if(w.what == outcome::refused) out.refused.push_back(w.name + ": " + w.why);

        say(std::string(spell(w.what)) + " " + w.name +
            (landed ? ", " + extent(w) : std::string()) +
            (landed && !origin(w).empty() ? ", " + origin(w) : std::string()) +
            (w.why.empty() ? std::string() : ": " + w.why));

        if(w.what == outcome::written || w.what == outcome::created)
            wrote = true;
    }

    // Something new to run, so the last yes to a build was not about it.
    if(wrote && may.memory->built) {
        may.memory->built = false;

        if(may.remembered) may.remembered();
    }

    out.wrote = wrote;

    return out;
}

}
}
}
