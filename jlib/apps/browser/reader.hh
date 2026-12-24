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

#ifndef JLIB_APPS_BROWSER_READER_HH
#define JLIB_APPS_BROWSER_READER_HH

#include <jlib/util/page.hh>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace jlib {
namespace apps {
namespace browser {

/**
 * Somebody reading a page: the rows of it, where they are in them, which link
 * is chosen, what is folded away and what was searched for.
 *
 * There is no terminal in this. It is told how many columns and rows there are
 * and says what is in each, so that a test can ask it.
 *
 * ## What is folded
 *
 * A page's menus, its header and its footer, which are the same on every page
 * of a site and come before what somebody came to read. Each is one row until
 * it is opened. Not one that is hardly anything, nor one with the page's own
 * title in it, nor any of them if there would be nothing left.
 */
class reader {
public:
    explicit reader(std::shared_ptr<const util::page::content> page);

    /**
     * What there is to show it in. Where somebody was, they still are.
     * @param width  to fold lines to
     * @param room   for a line that is not folded, of code
     */
    void size(std::size_t width, std::size_t height, std::size_t room);

    // -- What is there

    /** Some of a row that is all drawn alike. */
    struct span {
        std::string text;
        unsigned looks = 0;     ///< util::page::look
        bool link = false;
        bool fold = false;      ///< it stands for something folded, or opens it
        bool chosen = false;
        bool found = false;     ///< what was searched for

        bool like(const span& o) const {
            return looks == o.looks && link == o.link && fold == o.fold && chosen == o.chosen &&
                found == o.found;
        }
    };

    std::size_t rows() const { return m_rows.size(); }
    std::size_t top() const { return m_top; }

    /** How many rows are below what is shown. */
    std::size_t below() const;

    /**
     * A row, as much of it as there is room for. One that is wider, of code,
     * starts as far along as sideways() has it, and `cut` says there is more.
     */
    std::vector<span> row(std::size_t at, bool* cut = nullptr) const;

    // -- Going about

    void scroll(long by);

    /** By screens, less two rows, so that the last lines read are still there. */
    void page(int by);

    void home() { m_top = 0; }
    void end() { m_top = last(); }

    /** For code that is wider than there is room. */
    void sideways(long by);

    /**
     * To the part of the page that a link calls `name`, opening what it is in.
     * @return whether there is one
     */
    bool go_to(const std::string& name);

    /** Somewhere to come back to, whatever width the page has then. */
    struct place {
        std::size_t block = 0;
        double within = 0;      ///< how far into the block, from 0 to 1
    };

    place where() const;
    void go(const place& to);

    // -- Links, and folds, which are chosen the same way

    /**
     * Choose the next, or the one before: from the one that is chosen, or if
     * it is not to be seen, the first or the last there is on the screen.
     * @return false if there is none that way
     */
    bool next();
    bool previous();

    /** Choose what is at a row of the screen and a column. */
    bool choose(std::size_t row, std::size_t column);

    void choose_none() { m_chosen = -1; }

    /** Where the link that is chosen goes, or empty. */
    std::string link() const;

    /** Open the fold that is chosen, or close it. @return false if none is */
    bool unfold();

    /** Open them all, or if they are, close them. */
    void unfold_all();

    // -- Its headings

    struct heading {
        std::string text;
        int level;
        std::size_t block;
    };

    const std::vector<heading>& headings() const { return m_headings; }

    /** Which of them what is at the top is under, or -1. */
    int under() const;

    void go_to_heading(std::size_t which);

    // -- Looking for something

    /**
     * Look for some words, in whatever is not folded: capitals or not, and
     * wherever the lines end. The first after what is at the top is gone to.
     * @return how many there are
     */
    std::size_t find(const std::string& words);

    /** The next, or the one before, and round again at the end. */
    bool again(bool forward);

    std::size_t found() const { return m_hits.size(); }

    /** Which of them it is at, from 1. */
    std::size_t finding() const { return m_hits.empty() ? 0 : m_hit + 1; }

private:
    struct row_of {
        util::page::pieces text;
        std::size_t block = 0;
        int fold = -1;                  ///< a region this row is the fold of
        std::size_t columns = 0;
    };

    /** A link or a fold, which may go on for several rows. */
    struct spot {
        int link = -1;
        int fold = -1;
        std::size_t row, piece;         ///< where it begins
        std::size_t last_row, last_piece;
    };

    struct hit {
        std::size_t row, from;          ///< a byte in the row's text
        std::size_t last_row, to;
    };

    void which_fold();
    void lay_out();
    void find_spots();
    void look();

    std::size_t last() const { return m_rows.size() > m_height ? m_rows.size() - m_height : 0; }
    void settle() { m_top = std::min(m_top, last()); }

    /** How far along a row starts: not at all, if there is room for it. */
    std::size_t start_of(const row_of& r) const {
        return r.columns > m_room ? std::min(m_shift, r.columns - m_room) : 0;
    }

    std::size_t row_of_block(std::size_t block) const;
    bool in_sight(const spot& s) const;
    void show_row(std::size_t row);
    void show_column(const row_of& row, std::size_t column);
    void show_hit();
    bool choose(std::size_t which);
    void open(std::size_t block);

    /** Do something to the rows, and be where it was after. */
    template<typename F> void keeping_place(F change);

    std::shared_ptr<const util::page::content> m_page;
    std::vector<util::page::line> m_lines;      ///< all of them, folded or not

    std::vector<char> m_folds;                  ///< by region: whether it can be
    std::vector<char> m_open;                   ///< and whether it is open
    std::vector<std::size_t> m_inside;          ///< and how many links it has

    std::vector<row_of> m_rows;
    std::vector<spot> m_spots;
    std::vector<heading> m_headings;
    std::map<std::string, std::size_t> m_names;

    std::size_t m_width = 0;
    std::size_t m_height = 1;
    std::size_t m_room = 1;
    std::size_t m_top = 0;
    std::size_t m_shift = 0;

    /** Where somebody was before the rows changed, while they have not moved. */
    place m_kept;
    std::size_t m_kept_top = std::size_t(-1);

    int m_chosen = -1;

    std::string m_words;
    std::vector<hit> m_hits;
    std::size_t m_hit = 0;
};

}
}
}

#endif // JLIB_APPS_BROWSER_READER_HH
