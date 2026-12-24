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

#ifndef JLIB_UTIL_CSS_HH
#define JLIB_UTIL_CSS_HH

#include <jlib/util/html.hh>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jlib {
namespace util {

/**
 * As much CSS as it takes to know what a page says (#398).
 *
 * Which text is shown, what begins a line, where white space counts, and
 * whether an item has a bullet, and what is to one side of the rest: `display`,
 * `visibility`, `white-space`, `list-style` and `float`. Those five and no
 * others, which is what keeps this small enough to be right. Every rule about
 * anything else is read, as it has to be, and thrown away.
 *
 *     css::styles s;
 *
 *     for(const css::source& from : css::sources(page)) s.add(from.text);
 *
 *     const css::computed c = s.of(page);
 *
 * ## Not abnf
 *
 * CSS has a published grammar, and it is a grammar of tokens: by the time it
 * says anything, `\64 iv` is already the word `div`. So there is a tokenizer
 * here, which is CSS Syntax 3's, and the grammar of selectors is pasted into
 * css_style.cc above the code that reads it.
 *
 * ## It does not fail
 *
 * Like html, and for the same reason. What cannot be understood is skipped,
 * by rules that say exactly how much, so that a stylesheet can use something
 * new and still work in what does not know it. Nothing here throws.
 */
namespace css {

// ---------------------------------------------------------------------------
// CSS Syntax Level 3

struct token {
    enum class kind {
        ident, function, at_keyword, hash, string, bad_string, url, bad_url,
        delim, number, percentage, dimension, whitespace, cdo, cdc,
        colon, semicolon, comma,
        open_square, close_square, open_round, close_round, open_curly, close_curly
    };

    kind type = kind::delim;

    /**
     * What it says, with escapes read: a name without its `@`, `#` or `(`, a
     * string without its quotes, a delim's one character. For a number, how it
     * was written.
     */
    std::string text;

    double number = 0;
    bool integer = false;       ///< written as one
    std::string unit;           ///< a dimension's

    bool identifier = false;    ///< a hash that would do for an id

    /**
     * For what opens a block, `(`, `[`, `{` or a function: where the token
     * that closes it is, or how many tokens there are if nothing does.
     */
    std::size_t close = 0;

    bool is(kind k) const { return type == k; }
    bool is(char c) const { return type == kind::delim && text.size() == 1 && text[0] == c; }
};

/**
 * A stylesheet's tokens, comments left out.
 *
 * In one flat list. CSS nests, and a tree of it would be as deep as whoever
 * wrote it liked; token::close says the same thing and cannot be too deep.
 */
typedef std::vector<token> tokens;

tokens tokenize(std::string_view css);

/** Some of a list of tokens: from `begin`, up to `end`. */
struct part {
    std::size_t begin = 0;
    std::size_t end = 0;
};

/** One thing in a stylesheet or a block. */
struct construct {
    enum class kind { declaration, at_rule, rule };

    kind type = kind::rule;

    std::string name;           ///< a declaration's or an at-rule's
    part before;                ///< a declaration's value; else what comes before the block
    part inside;                ///< the block's
    bool block = false;         ///< whether an at-rule has one
    bool important = false;
};

enum class within { stylesheet, rules, block };

/**
 * What is in `p`, 5.5.1 and 5.5.5. What the standard calls invalid is not in
 * the answer.
 *
 * @param w whether it is a whole stylesheet, the inside of an at-rule that
 *          holds rules, or a block, where there may be declarations as well
 */
std::vector<construct> contents(const tokens& all, part p, within w);

/** The `An+B` of `:nth-child()`. @return whether it is one */
bool an_plus_b(const tokens& all, part p, int& a, int& b);

// ---------------------------------------------------------------------------
// What a page looks like

/** What the page is to be shown on, which is what `@media` asks about. */
struct medium {
    /**
     * In CSS pixels. A terminal has none, and has to say something: this is
     * whether a page puts its navigation in a row or away in a menu.
     */
    double width = 1024;
    double height = 768;

    bool dark = false;

    /** Whether scripts are run. The same as html::options::scripting. */
    bool scripting = false;
};

enum class display {
    none, contents, inline_, inline_block, block, list_item,
    flex, inline_flex, grid, inline_grid, ruby, ruby_text,
    table, inline_table, table_row_group, table_header_group, table_footer_group,
    table_row, table_cell, table_caption, table_column, table_column_group
};

/** What the four properties come to, for one element. */
struct style {
    display shown = display::inline_;

    /**
     * `float`: which side of what comes after it this is on.
     *
     * jlib: also of what is positioned, which in a browser does not float, and
     * of the items of a flex or a grid, where it says so and means nothing.
     */
    enum class side { none, left, right } floats = side::none;

    /**
     * What `shown` would be if it did not float. What floats is a block,
     * whatever it was, and for a letter or a number at the end of a line it
     * matters what it was.
     */
    display otherwise = display::inline_;

    /** `visibility`. Something invisible still takes up its place. */
    bool visible = true;

    // `white-space`, which is two properties behind the one name.
    bool keep_spaces = false;       ///< and tabs, and does not run them together
    bool keep_newlines = false;
    bool wrap = true;

    /**
     * `list-style`, as far as whether there is a marker at all. A menu is a
     * list with none, and so is a table of contents that has its own numbers.
     */
    bool marker = true;
};

/** Every element's style, by element. */
typedef std::unordered_map<const html::node*, style> computed;

/** Somewhere a page keeps its CSS, in the order that counts. */
struct source {
    std::string text;       ///< a `<style>`'s
    std::string href;       ///< a `<link>`'s, as written, for the caller to fetch
    std::string media;      ///< a media query, or empty
};

/** All of a page's stylesheets but the ones its `style` attributes are. */
std::vector<source> sources(const html::document& page);

/** What a stylesheet asks for with `@import`, before anything of its own. */
std::vector<source> imports(std::string_view css, const medium& m = medium());

/** Whether a media query is true of `m`. Of an empty one it is. */
bool applies(std::string_view query, const medium& m);

/**
 * A page's stylesheets, over a browser's own.
 *
 * What is understood: selectors, as much of Selectors 4 as is in use; `@media`,
 * `@supports` and `@layer`; rules inside rules; `!important`, and which of two
 * rules wins.
 *
 * jlib: three things a browser does that this does not. A declaration with
 * `var()` in it is skipped, there being no custom properties here. `@container`
 * is never true, since it asks how big something is. And an element with a
 * hyphen in its name counts as `:defined`, though the script that would define
 * it is never run: pages hide such an element until that happens, and here it
 * would be hidden for good.
 */
class styles {
public:
    explicit styles(const medium& m = medium());
    ~styles();

    styles(styles&&) noexcept;
    styles& operator=(styles&&) noexcept;

    /** Another stylesheet, after those there are. Its imports are not in it. */
    void add(std::string_view css);

    /**
     * What every element of a page comes to.
     *
     * jlib: a stylesheet can be written that would take all day to match. There
     * is only so much looking for a page, and what is not found in it is taken
     * not to match, so the page shows more than it meant to and not less.
     */
    computed of(const html::document& page) const;

private:
    struct rules;

    std::unique_ptr<rules> m_rules;
};

/**
 * What a selector picks out of a page, in the page's order: for somebody
 * looking for something in one.
 *
 * @return nothing, rather than none, if it is not a selector
 */
std::optional<std::vector<const html::node*> > select(std::string_view selector,
                                                      const html::document& page);

}
}
}

#endif // JLIB_UTIL_CSS_HH
