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

#ifndef JLIB_UTIL_PAGE_HH
#define JLIB_UTIL_PAGE_HH

#include <jlib/util/css.hh>
#include <jlib/util/html.hh>

#include <cstddef>
#include <string>
#include <vector>

namespace jlib {
namespace util {

/**
 * A page as something to read (#398).
 *
 *     const html::document d = html::parse(bytes);
 *
 *     css::styles s;
 *     for(const css::source& from : css::sources(d)) s.add(from.text);
 *
 *     const page::content c = page::read(d, s.of(d), { .base = url });
 *
 *     page::text(page::lines(c, 80));      // for a person
 *     page::markdown(c).text;              // for a model
 *
 * ## In two steps, because there are two readers
 *
 * read() takes a page apart into a list: paragraphs, headings, code, tables,
 * each knowing what list or quotation it is in. lines() makes that lines of a
 * width, for a terminal, and markdown() makes it Markdown. Neither of them has
 * seen the page, and there is nothing about a terminal in any of this.
 *
 * ## What a page says is a stranger's
 *
 * It is text to be shown, and that is all it can be. A control character is
 * not text: an escape in a page would otherwise be an instruction to the
 * terminal it is printed in. Nor are the characters that say which way to
 * read, which can put a line in another order than it is in, or those that are
 * never drawn, which can hold words a person does not see and a model does.
 * Nor are the private ones, which are pictures in a font the page has and
 * nobody else. None of them comes out of read().
 *
 * ## What it does not know
 *
 * Where anything is. Whether two blocks are side by side is a matter of layout,
 * and here they are one after the other, in the order the page has them. But for
 * two things. A few short ones that a page says are a row, a menu that is, are
 * put on one line. And what a page says is to one side of what comes after it,
 * lines() puts there if it can: see box.
 */
namespace page {

/** How some text looks, as bits. */
enum look : unsigned {
    PLAIN = 0, BOLD = 1, ITALIC = 2, CODE = 4, STRUCK = 8,

    /** It is not text of the page's, but what the page says of a picture. */
    PICTURE = 16
};

/**
 * Some text that all looks the same.
 *
 * A newline in it is one the page asked for. U+00A0 is a space that a line may
 * not be broken at, until lines() or markdown() has made it an ordinary one.
 */
struct piece {
    std::string text;
    unsigned looks = PLAIN;
    int link = -1;              ///< in content::links, or -1
    int field = -1;             ///< in content::fields, or -1: what shown() says of it
    int picture = -1;           ///< in content::pictures, or -1: what the page says of it

    bool like(const piece& o) const {
        return looks == o.looks && link == o.link && field == o.field && picture == o.picture;
    }
};

typedef std::vector<piece> pieces;

/** Something blocks are in that shows down their left side. */
struct container {
    enum class kind { quote, item, indented };

    kind type = kind::item;
    std::string marker;         ///< an item's: a bullet, "3.", or empty for none
    int within = -1;            ///< the container this one is in, or -1
};

/**
 * A part of a page that is there for getting about in, and is on every page of
 * its site: what HTML calls landmarks.
 *
 * Said and not acted on. Nothing here leaves one out, or folds it: that is for
 * whoever shows it, and only options::main has an opinion.
 */
struct region {
    enum class kind {
        navigation, header, footer, aside,

        /** What somebody has said before, in a mail. read() makes none. */
        quotation
    };

    kind type = kind::navigation;
    std::string label;          ///< what the page calls it, if it does
    int within = -1;            ///< the region this one is in, or -1
};

/**
 * Some blocks that are to one side of what comes after them: what floats, in
 * CSS. The box of facts beside an encyclopedia's article.
 *
 * One at a time, and only of the page itself: not one in another, nor in a list
 * or a quotation, nor one with so little in it that it is part of a sentence.
 */
struct box {
    bool left = false;          ///< and otherwise on the right
};

struct cell {
    pieces text;
    int columns = 1;
    bool heading = false;
};

struct block {
    enum class kind { paragraph, heading, code, table, rule, space };

    kind type = kind::paragraph;

    pieces text;                ///< of any but a table and a rule
    int level = 0;              ///< a heading's; or how many lines, of a space

    /**
     * How much of a heading's text is the heading, in bytes, if a page has
     * something else on the same line after it: a link to edit it, say. 0 if
     * all of it is.
     */
    std::size_t own = 0;

    std::string language;       ///< code's, if the page says

    /** Of code: whether a line that there is no room for goes on in the next. */
    bool folds = false;

    std::vector<std::vector<cell> > rows;

    int within = -1;            ///< in content::containers, or -1
    int region = -1;            ///< in content::regions, or -1
    int box = -1;               ///< in content::boxes, or -1
    bool apart = false;         ///< whether there is a gap above it

    /** What a link to a part of this page may call this one. */
    std::vector<std::string> names;
};

/** Something to be filled in, or pressed: a control of a form. */
struct field {
    enum class kind {
        text,                   ///< a line of it: a name, a number, a date
        password, lines, hidden, checkbox, radio, choice, submit, image,
        reset, button, file
    };

    struct option {
        std::string value;
        std::string text;
        bool on = false;
        bool disabled = false;
    };

    kind type = kind::text;
    int form = -1;              ///< in content::forms, or -1

    std::string name;
    std::string value;          ///< to be sent, and so just as the page has it
    std::string label;          ///< what the page calls it, or what it is for
    std::string hint;           ///< what is in it until something is

    bool search = false;        ///< it is to look for something on the site
    bool on = false;            ///< a checkbox's, or a radio button's
    bool several = false;       ///< of a choice's: whether they may be on at once
    bool disabled = false;
    std::vector<option> options;

    /** A button's own, instead of its form's. */
    std::string action;
    std::string method;
};

/**
 * A picture that a page has, and where it is. Nobody has fetched it.
 *
 * Not one that says it is a pixel or two across, which is there to count who
 * is reading and not to be seen.
 *
 * One whose URL is a `cid:` came with the page, in the same mail.
 */
struct picture {
    std::string url;
    std::string text;           ///< what the page says of it, if it does
};

struct form {
    std::string action;         ///< a whole URL
    std::string method;         ///< "get" or "post", or what else the page says
    std::string encoding;       ///< `enctype`, if the page says
};

struct content {
    std::string where;                  ///< options::base, as it was given
    std::string title;
    std::string language;

    /**
     * What it says of itself for a search engine or a link to it to show, in
     * its head and nowhere that it is read. A thousand characters at the most.
     */
    std::string description;

    std::vector<block> blocks;
    std::vector<container> containers;
    std::vector<region> regions;
    std::vector<box> boxes;
    std::vector<std::string> links;     ///< whole ones, each once

    /**
     * Every control there is, in the page's order. Those that are not shown as
     * well, since a browser sends them.
     */
    std::vector<field> fields;
    std::vector<form> forms;

    std::vector<picture> pictures;
};

struct options {
    /** Where the page is, for the sake of its links. */
    std::string base;

    /**
     * Only its main part, if it says which that is: its `<main>`, or its only
     * `<article>`. If it does not, or there is nothing in it, all of it.
     *
     * Without the navigation that is in that, a row of tabs or a list of pages
     * like it, unless there is nothing else.
     */
    bool main = false;

    /**
     * Whether to say that there is a picture where the page says nothing of
     * it, for somebody who may ask to see it.
     */
    bool pictures = false;
};

content read(const html::document& page, const css::computed& styles,
             const options& o = options());

/**
 * Text that was not a page to begin with: a text file, or JSON. One block of
 * code, in which nothing is anything but what it says.
 */
content plain(const std::string& text, const std::string& language = "");

/**
 * What a page or a mail was made of, for somebody to see what is in it.
 *
 * So nothing is left out without saying so. What plain() drops, since it cannot
 * be seen or does something to a terminal, is there as `<U+202E>`, in bold, by
 * which it is told from one that somebody wrote. Long lines are folded: there
 * are pages that are all in one.
 *
 * @param text in UTF-8, or whatever it is, and then with U+FFFD for what is not
 * @param most how many bytes to show, with 64 more for each line. How many are
 *             not shown is said at the end
 */
content source(const std::string& text, std::size_t most = 8 << 20);

/** What a field looks like in the text: `[red ▾]`, `[x]`. */
std::string shown(const field& f);

/** What sending a form comes to. */
struct submission {
    std::string url;
    bool post = false;
    std::string body;           ///< application/x-www-form-urlencoded, of a POST
    std::string problem;        ///< why it cannot be sent, or empty
};

/**
 * Send a form: 4.10.22.3 of the HTML standard, up to where something would go
 * over a wire.
 *
 * jlib: always in UTF-8, whatever the page was in or says that it accepts. And
 * no files, nor `multipart/form-data`, which is a problem and says so.
 *
 * @param fields  the page's, as they have been filled in
 * @param form    which one, in content::forms
 * @param pressed the button that was, in content::fields, or -1
 */
submission submit(const content& c, const std::vector<field>& fields, int form, int pressed = -1);

/** One line, no wider than was asked, unless it is of code. */
struct line {
    pieces text;
    std::size_t from = 0;       ///< which block

    /**
     * What a box has beside it, if it is that high up. Not in `text`, since a
     * line of the one does not go on from a line of the other.
     */
    pieces beside;
    bool boxed = false;         ///< whether there is a box here at all
    std::size_t beside_from = 0;
    std::size_t text_at = 0;    ///< the columns that they start at
    std::size_t beside_at = 0;

    /** Whether the next is the same line of code, with nothing in between. */
    bool goes_on = false;
};

/**
 * Lines, for a terminal.
 *
 * Code is not folded, unless it is block::folds: a line of it broken in two is
 * two lines of code. Nor is
 * a table squeezed to where its words do not fit, and is a list instead.
 *
 * A box is beside the text that comes after it if both can be read there, there
 * is text enough to go beside, and nothing in it is too wide. If not, it comes
 * before the text, as it does in the page.
 *
 * @param width how wide text is to be
 * @param room  how wide there is room for, if that is more: a box may use it
 */
std::vector<line> lines(const content& c, std::size_t width, std::size_t room = 0);

/** A line with what is beside it where it belongs, and a box's edge between. */
struct joined {
    pieces all;

    /** Which of them are the line's own, from the first to past the last. */
    std::size_t text = 0, text_end = 0;

    /** And which the box's. */
    std::size_t beside = 0, beside_end = 0;
};

joined join(const line& l);

/** The characters alone, and what is beside them. */
std::string text(const std::vector<line>& all);

struct portion {
    std::string text;

    /** Where to go on from for the rest, or 0 if there is none. */
    std::size_t next = 0;
};

/** The `#name` of a link to somewhere on the same page, or empty if it is not. */
std::string part_of(const content& c, const std::string& link);

/** Where Markdown has the addresses of its links. */
enum class addresses {
    whole,                      ///< `[text](https://x.org/a)`

    /**
     * `[text][12]`, which is Markdown for one that is somewhere else: here
     * content::links, counted from 1. They are half of a page with many, and
     * nobody reads them. A link to the same page is only its text then.
     */
    numbered
};

/**
 * Markdown, for a model or to be kept. A block of kind::space, which read()
 * does not make, is nothing in it.
 *
 * What is in a `<pre>` is there to the byte, but for what read() lets nobody
 * have. Little else is escaped: a star and a backtick, and what would begin a
 * line as something else. A link to somewhere on the same page is only `#name`,
 * the rest of it being known.
 *
 * @param from the block to begin at
 * @param most how many bytes there may be. It stops before the block that
 *             would be too many, and gives at least one
 */
portion markdown(const content& c, std::size_t from = 0,
                 std::size_t most = std::string::npos,
                 addresses links = addresses::whole);

}
}
}

#endif // JLIB_UTIL_PAGE_HH
