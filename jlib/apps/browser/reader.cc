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

#include <jlib/apps/browser/reader.hh>

#include <jlib/util/URL.hh>
#include <jlib/util/utf8.hh>
#include <jlib/util/util.hh>

#include <algorithm>

namespace jlib {
namespace apps {
namespace browser {

namespace page = util::page;

using util::utf8_columns;
using util::utf8_decode;

namespace {

/** Enough that somebody will not read them all, and little enough to keep. */
const std::size_t MOST_HITS = 10000;

/** What a menu has to have more of to be worth folding. */
const std::size_t FEW_BLOCKS = 2;
const std::size_t FEW_BYTES = 120;

std::string text_of(const page::pieces& all) {
    std::string out;

    for(const page::piece& p : all) out += p.text;

    return out;
}

bool blank(const page::pieces& all) {
    return std::all_of(all.begin(), all.end(), [](const page::piece& p) {
        return p.text.find_first_not_of(' ') == std::string::npos;
    });
}

/** Whether there is something to be done with it. */
bool acts(const page::piece& p) { return p.link >= 0 || p.field >= 0 || p.picture >= 0; }

/** The left side of a line in a quotation, or in a list. */
bool margin(const std::string& s) {
    for(std::size_t at = 0; at < s.size(); ) {
        const char32_t c = utf8_decode(s, at);

        if(c != ' ' && c != U'│') return false;
    }

    return true;
}

char lower(char c) { return c >= 'A' && c <= 'Z' ? char(c + 0x20) : c; }

std::string name_of(const page::region& r) {
    if(!r.label.empty()) return r.label;

    switch(r.type) {
    case page::region::kind::navigation: return "Menu";
    case page::region::kind::header: return "Header";
    case page::region::kind::footer: return "Footer";
    case page::region::kind::quotation: return "Quoted text";
    case page::region::kind::aside: break;
    }

    return "Beside it";
}

}

reader::reader(std::shared_ptr<const page::content> page_) : m_page(std::move(page_)) {
    m_fields = m_page->fields;

    which_fold();

    for(std::size_t i = 0; i < m_page->blocks.size(); i++) {
        const page::block& b = m_page->blocks[i];

        for(const std::string& n : b.names) m_names.emplace(n, i);

        if(b.type != page::block::kind::heading) continue;
        if(b.region >= 0 && m_folds[std::size_t(b.region)]) continue;

        std::string text = text_of(b.text).substr(0, b.own ? b.own : std::string::npos);
        std::replace(text.begin(), text.end(), '\n', ' ');

        m_headings.push_back({ std::move(text), b.level, i });
    }
}

void reader::which_fold() {
    const std::vector<page::region>& all = m_page->regions;

    m_folds.assign(all.size(), 0);
    m_open.assign(all.size(), 0);
    m_inside.assign(all.size(), 0);
    m_searches.assign(all.size(), 0);

    std::vector<std::size_t> blocks(all.size()), bytes(all.size());
    std::vector<char> titled(all.size());

    for(const page::block& b : m_page->blocks) {
        if(b.region < 0) continue;

        const std::size_t r = std::size_t(b.region);

        blocks[r]++;
        titled[r] |= b.type == page::block::kind::heading && b.level == 1;

        int before = -1;

        const auto count = [&](const page::pieces& text) {
            for(const page::piece& p : text) {
                bytes[r] += p.text.size();
                if(p.link >= 0 && p.link != before) m_inside[r]++;
                if(p.field >= 0 && m_page->fields[std::size_t(p.field)].search) m_searches[r] = 1;
                before = p.link;
            }
        };

        count(b.text);
        for(const auto& row : b.rows) for(const page::cell& c : row) count(c.text);
    }

    // One in another comes after it, so backwards, everything a region has in
    // it is counted before the region is.
    for(std::size_t r = all.size(); r-- > 0; ) {
        m_folds[r] = all[r].type != page::region::kind::aside && !titled[r] &&
            (blocks[r] > FEW_BLOCKS || bytes[r] > FEW_BYTES);

        if(all[r].within < 0) continue;

        const std::size_t in = std::size_t(all[r].within);

        blocks[in] += blocks[r];
        bytes[in] += bytes[r];
        titled[in] |= titled[r];
        m_inside[in] += m_inside[r];
        m_searches[in] |= m_searches[r];
    }

    // In one that folds, or not, whichever it is itself in.
    std::vector<char> away(all.size());

    for(std::size_t r = 0; r < all.size(); r++)
        away[r] = m_folds[r] || (all[r].within >= 0 && away[std::size_t(all[r].within)]);

    const bool any = std::any_of(m_page->blocks.begin(), m_page->blocks.end(), [&away](const page::block& b) {
        return b.region < 0 || !away[std::size_t(b.region)];
    });

    if(!any) std::fill(m_folds.begin(), m_folds.end(), 0);
}

void reader::size(std::size_t width, std::size_t height, std::size_t room) {
    height = std::max<std::size_t>(height, 1);
    width = std::max<std::size_t>(width, 8);

    room = std::max(room, width);

    // How tall a picture may be is up to how tall this is.
    const bool wider = width != m_width || room != m_room || (height != m_height && !m_pictures.empty());
    const place was = where();

    m_height = height;
    m_room = room;

    if(wider) {
        keeping_place([&] {
            m_width = width;
            lay_out();
        });
    }

    go(was);
}

template<typename F> void reader::keeping_place(F change) {
    const place was = where();

    // Which of its block's it is, there being no other way to say it that is
    // the same at another width.
    int link = -1, fold = -1, field = -1, picture = -1;
    std::size_t block = 0, nth = 0;

    if(m_chosen >= 0) {
        const spot& s = m_spots[std::size_t(m_chosen)];

        link = s.link;
        fold = s.fold;
        field = s.field;
        picture = s.picture;
        block = s.block;

        for(int i = m_chosen; i-- > 0 && m_spots[std::size_t(i)].block == block; )
            nth += m_spots[std::size_t(i)].fold < 0;
    }

    m_chosen = -1;

    change();

    for(std::size_t i = 0; i < m_spots.size() && (link >= 0 || fold >= 0 || field >= 0 || picture >= 0); i++) {
        const spot& s = m_spots[i];

        if(s.fold != fold || (fold < 0 && s.block != block)) continue;
        if(fold < 0 && nth-- > 0) continue;

        if(s.link == link && s.field == field && s.picture == picture) m_chosen = int(i);
        break;
    }

    go(was);
}

/** As large as there is room for, a pixel being as wide as a letter and half as tall. */
static util::image::picture fitted(const util::image::picture& p, std::size_t columns, std::size_t rows) {
    std::size_t width = std::min(p.width, columns), height = std::max<std::size_t>(1, p.height * width / p.width);

    if(height > rows * 2) {
        height = rows * 2;
        width = std::max<std::size_t>(1, p.width * height / p.height);
    }

    return util::image::smaller(p, width, height);
}

page::content reader::folded() {
    const std::vector<page::region>& all = m_page->regions;

    // The outermost that is closed, of what each region is in and itself.
    std::vector<int> shut(all.size(), -1);

    for(std::size_t r = 0; r < all.size(); r++) {
        const int in = all[r].within;

        shut[r] = in >= 0 && shut[std::size_t(in)] >= 0 ? shut[std::size_t(in)] :
            m_folds[r] && !m_open[r] ? int(r) : -1;
    }

    std::vector<char> said(all.size(), 0);

    page::content out;

    out.containers = m_page->containers;
    out.links = m_page->links;
    out.boxes = m_page->boxes;

    m_which.clear();
    m_which_fold.clear();
    m_which_picture.clear();
    m_scaled.clear();

    const auto filled = [this](page::pieces& all) {
        for(page::piece& p : all) {
            if(p.field < 0) continue;

            const page::field& f = m_fields[std::size_t(p.field)];

            // What is on a button is the page's, and may be several pieces.
            if(f.type != page::field::kind::submit && f.type != page::field::kind::reset &&
               f.type != page::field::kind::button && f.type != page::field::kind::image)
                p.text = page::shown(f);
        }
    };

    const auto add = [&](page::block b, std::size_t which, int fold) {
        if(!m_fields.empty()) {
            filled(b.text);
            for(auto& row : b.rows) for(page::cell& c : row) filled(c.text);
        }

        // Folds are together, and apart from what is not one.
        if(!m_which.empty() && (fold >= 0 || m_which_fold.back() >= 0))
            b.apart = fold < 0 || m_which_fold.back() < 0;

        out.blocks.push_back(std::move(b));
        m_which.push_back(which);
        m_which_fold.push_back(fold);
        m_which_picture.push_back(-1);
    };

    // Those that are open in a block, each below it and once.
    const auto pictures_of = [&](std::size_t which) {
        const page::block& b = m_page->blocks[which];

        const auto open = [&](const page::pieces& all) {
            for(const page::piece& p : all) {
                const auto i = m_pictures.find(p.picture);

                if(i == m_pictures.end() || m_scaled.count(p.picture)) continue;

                std::size_t wide = b.box >= 0 ? std::min<std::size_t>(m_width, 36) : m_width;

                for(int c = b.within; c >= 0; c = m_page->containers[std::size_t(c)].within) wide -= std::min<std::size_t>(wide, 5);

                m_scaled.emplace(p.picture, fitted(i->second, std::max<std::size_t>(wide, 8), std::max<std::size_t>(m_height, 4) - 2));

                page::block s;

                s.type = page::block::kind::space;
                s.level = int((m_scaled[p.picture].height + 1) / 2);
                s.within = b.within;
                s.box = b.box;

                add(std::move(s), which, -1);
                m_which_picture.back() = p.picture;
            }
        };

        open(b.text);
        for(const auto& row : b.rows) for(const page::cell& c : row) open(c.text);
    };

    const auto add_fold = [&](int r, std::size_t which) {
        const std::size_t links = m_inside[std::size_t(r)];
        const bool is_open = m_open[std::size_t(r)];

        page::block b;

        b.text.push_back({ (is_open ? "▾ " : "▸ ") + name_of(all[std::size_t(r)]), page::PLAIN, -1 });
        b.box = m_page->blocks[which].box;

        if(!is_open) {
            std::string has = links ? std::to_string(links) + (links == 1 ? " link" : " links") : "";

            if(m_searches[std::size_t(r)]) has += has.empty() ? "a search box" : " and a search box";
            if(!has.empty()) b.text.back().text += " (" + has + ")";
        }

        add(std::move(b), which, r);
    };

    for(std::size_t i = 0; i < m_page->blocks.size(); i++) {
        const int r = m_page->blocks[i].region;

        if(r >= 0) {
            const int closed = shut[std::size_t(r)];

            // Those that are open and have not been said to be, outermost first.
            std::vector<int> opened;

            for(int k = r; k >= 0 && !said[std::size_t(k)]; k = all[std::size_t(k)].within) {
                said[std::size_t(k)] = 1;

                if(m_folds[std::size_t(k)] && (closed < 0 || k <= closed)) opened.push_back(k);
            }

            for(std::size_t k = opened.size(); k-- > 0; ) add_fold(opened[k], i);

            if(closed >= 0) continue;
        }

        add(m_page->blocks[i], i, -1);
        if(!m_pictures.empty()) pictures_of(i);
    }

    return out;
}

void reader::lay_out() {
    // Folded before it is laid out and not after, so that what is folded is a
    // row like another: beside a box, say, with the text going on below it.
    const page::content shown = folded();

    m_rows.clear();

    // How far into each picture that is open the last row was.
    std::map<int, std::size_t> gone;

    for(const page::line& l : page::lines(shown, m_width, m_room)) {
        page::joined j = page::join(l);

        row_of row;

        row.text = std::move(j.all);
        row.block = m_which[l.from];
        row.fold = blank(l.text) ? -1 : m_which_fold[l.from];
        row.first = j.text;
        row.last = j.text_end;
        row.goes_on = l.goes_on;

        if(l.boxed) {
            row.boxed = true;
            row.box_first = j.beside;
            row.box_last = j.beside_end;
            row.box_block = m_which[l.beside_from];
            row.box_fold = blank(l.beside) ? -1 : m_which_fold[l.beside_from];
        }

        // Not the gap above, which is of the block below it.
        const auto picture_in = [&](std::size_t from, int& which, std::size_t& at) {
            const int p = m_which_picture[from];

            if(p < 0 || gone[p] >= (m_scaled[p].height + 1) / 2) return;

            which = p;
            at = gone[p]++;
        };

        picture_in(l.from, row.picture, row.picture_row);
        if(l.boxed) picture_in(l.beside_from, row.box_picture, row.box_picture_row);

        m_rows.push_back(std::move(row));
    }

    for(row_of& row : m_rows)
        for(const page::piece& p : row.text) row.columns += utf8_columns(p.text);

    // Beside a box, all of the text and then all of the box. The text for as
    // long as it is the same paragraph, or a phrase in it would be in two.
    m_order.clear();

    for(std::size_t r = 0; r < m_rows.size(); ) {
        if(!m_rows[r].boxed) {
            m_order.push_back({ r++, false });
            continue;
        }

        const std::size_t top = r;

        while(r < m_rows.size() && m_rows[r].boxed) m_order.push_back({ r++, false });

        const std::size_t end = r;

        while(r < m_rows.size() && !m_rows[r].boxed && m_rows[r].fold < 0 && m_rows[r].block == m_rows[end - 1].block)
            m_order.push_back({ r++, false });

        for(std::size_t i = top; i < end; i++) m_order.push_back({ i, true });
    }

    find_spots();
    look();
}

void reader::find_spots() {
    m_spots.clear();

    // Whether the last of them went to the very end of its row, and so may go
    // on in the next.
    bool open = false;

    for(std::size_t o = 0; o < m_order.size(); o++) {
        const part& at = m_order[o];
        const row_of& row = m_rows[at.row];
        const std::size_t first = first_of(at), last = last_of(at);

        spot s;

        s.row = s.last_row = at.row;
        s.block = block_of(at);
        s.box = at.box;

        if(fold_of(at) >= 0) {
            // One with a long name is several rows of the same.
            if(o > 0 && m_order[o - 1].box == at.box && fold_of(m_order[o - 1]) == fold_of(at)) {
                m_spots.back().last_row = at.row;
                continue;
            }

            s.fold = fold_of(at);
            m_spots.push_back(s);
            open = false;
            continue;
        }

        if(open && (m_order[o - 1].box != at.box || block_of(m_order[o - 1]) != s.block)) open = false;

        // A table's next row, unless it begins with the blank that is where the
        // cells before this one have ended.
        if(open && m_page->blocks[s.block].type == page::block::kind::table && first < last &&
           acts(row.text[first]))
            open = false;

        for(std::size_t i = first; i < last; i++) {
            const page::piece& p = row.text[i];

            if(!acts(p)) {
                open = open && i == first && margin(p.text);
                continue;
            }

            // A picture in a link is some of the link.
            if(open && m_spots.back().link == p.link && m_spots.back().field == p.field &&
               (p.link >= 0 || m_spots.back().picture == p.picture)) {
                m_spots.back().last_row = at.row;
                m_spots.back().last_piece = i;
                if(m_spots.back().picture < 0) m_spots.back().picture = p.picture;
            }
            else {
                s.link = p.link;
                s.field = p.field;
                s.picture = p.picture;
                s.piece = s.last_piece = i;
                m_spots.push_back(s);
            }

            open = true;
        }
    }
}

/** Whether there is no text on a row, whatever is beside it. */
bool reader::gap(const row_of& row) const {
    return std::all_of(row.text.begin() + long(row.first), row.text.begin() + long(row.last),
                       [](const page::piece& p) { return p.text.find_first_not_of(' ') == std::string::npos; });
}

bool reader::in(const spot& s, std::size_t row, std::size_t piece) const {
    const part p = { row, s.box };

    if(piece < first_of(p) || piece >= last_of(p) || fold_of(p) != s.fold) return false;

    return s.fold >= 0 ||
        (acts(m_rows[row].text[piece]) && std::make_pair(row, piece) >= std::make_pair(s.row, s.piece) &&
         std::make_pair(row, piece) <= std::make_pair(s.last_row, s.last_piece));
}

std::size_t reader::below() const {
    const std::size_t end = m_top + m_height;

    return m_rows.size() > end ? m_rows.size() - end : 0;
}

std::vector<reader::span> reader::row(std::size_t at, bool* cut) const {
    std::vector<span> out;

    if(cut) *cut = false;
    if(at >= m_rows.size()) return out;

    const row_of& row = m_rows[at];

    const std::size_t from = start_of(row);

    auto mark = std::lower_bound(m_marks.begin(), m_marks.end(), at,
                                 [](const struct mark& m, std::size_t r) { return m.row < r; });

    std::size_t column = 0, byte = 0;

    for(std::size_t i = 0; i < row.text.size(); i++) {
        const page::piece& p = row.text[i];

        span like;

        like.looks = p.looks;
        like.link = p.link >= 0;
        like.field = p.field >= 0;
        like.picture = p.picture >= 0;
        like.fold = (row.fold >= 0 && i >= row.first && i < row.last) ||
            (row.box_fold >= 0 && i >= row.box_first && i < row.box_last);

        like.chosen = m_chosen >= 0 && in(m_spots[std::size_t(m_chosen)], at, i);

        for(std::size_t b = 0; b < p.text.size(); ) {
            const std::size_t start = b;
            const std::size_t wide = utf8_columns(utf8_decode(p.text, b));

            const std::size_t here = byte + start;

            while(mark != m_marks.end() && mark->row == at && here >= mark->to) ++mark;

            like.found = mark != m_marks.end() && mark->row == at && here >= mark->from;

            const std::size_t left = column;
            column += wide;

            if(column <= from && wide) continue;
            if(left < from && !wide) continue;

            if(column - from > m_room) {
                if(cut) *cut = true;
                return out;
            }

            if(out.empty() || !out.back().like(like)) {
                out.push_back(like);
                out.back().text.clear();
            }

            // Half of a wide one is a space.
            if(left < from) out.back().text += ' ';
            else out.back().text.append(p.text, start, b - start);
        }

        byte += p.text.size();
    }

    return out;
}

std::vector<reader::strip> reader::strips(std::size_t at) const {
    std::vector<strip> out;

    if(at >= m_rows.size()) return out;

    const row_of& row = m_rows[at];

    // After whatever is down the side of it there, a list's or a quotation's.
    const auto one = [&](int which, std::size_t k, std::size_t last) {
        if(which < 0) return;

        std::size_t column = 0;
        for(std::size_t i = 0; i < last; i++) column += utf8_columns(row.text[i].text);

        out.push_back({ &m_scaled.at(which), k, column });
    };

    one(row.picture, row.picture_row, row.last);
    one(row.box_picture, row.box_picture_row, row.box_last);

    return out;
}

void reader::open_picture(int which, util::image::picture p) {
    if(!p.width || !p.height) return;

    m_pictures[which] = std::move(p);

    keeping_place([this] { lay_out(); });

    // All of it in sight, and what is above it if there is room for both.
    std::size_t last = 0;

    for(std::size_t r = 0; r < m_rows.size(); r++) if(m_rows[r].picture == which || m_rows[r].box_picture == which) last = r;

    if(last >= m_top + m_height) m_top = last + 1 - m_height;

    settle();
}

void reader::close_picture(int which) {
    if(m_pictures.erase(which)) keeping_place([this] { lay_out(); });
}

void reader::scroll(long by) {
    if(by < 0) m_top -= std::min(m_top, std::size_t(-by));
    else m_top += std::size_t(by);

    settle();
}

void reader::page(int by) { scroll(long(by) * long(m_height > 3 ? m_height - 2 : 1)); }

void reader::sideways(long by) {
    std::size_t most = 0;

    for(std::size_t r = m_top; r < std::min(m_rows.size(), m_top + m_height); r++)
        most = std::max(most, m_rows[r].columns);

    if(by < 0) m_shift -= std::min(m_shift, std::size_t(-by));
    else if(most > m_room) m_shift = std::min(m_shift + std::size_t(by), most - m_room);
}

std::size_t reader::row_of_block(std::size_t block) const {
    const auto i = std::lower_bound(m_rows.begin(), m_rows.end(), block,
                                    [](const row_of& r, std::size_t b) { return r.block < b; });

    return std::size_t(i - m_rows.begin());
}

reader::place reader::where() const {
    // Not worked out again, or each change of width would round it once more.
    if(m_top == m_kept_top) return m_kept;

    place p;

    if(m_top >= m_rows.size()) return p;

    p.block = m_rows[m_top].block;

    const std::size_t first = row_of_block(p.block), next = row_of_block(p.block + 1);

    p.within = double(m_top - first) / double(next - first);

    return p;
}

void reader::go(const place& to) {
    const std::size_t first = row_of_block(to.block), next = row_of_block(to.block + 1);

    // By rounding, since a third of three rows is not quite one.
    m_top = first + std::size_t(to.within * double(next - first) + 0.5);

    settle();

    m_kept = to;
    m_kept_top = m_top;
}

void reader::open(std::size_t block) {
    bool closed = false;

    for(int r = m_page->blocks[block].region; r >= 0; r = m_page->regions[std::size_t(r)].within) {
        closed = closed || (m_folds[std::size_t(r)] && !m_open[std::size_t(r)]);
        m_open[std::size_t(r)] = 1;
    }

    if(closed) keeping_place([this] { lay_out(); });
}

bool reader::go_to(const std::string& name) {
    auto i = m_names.find(name);

    if(i == m_names.end()) i = m_names.find(util::uri::decode(name));

    if(i == m_names.end()) {
        if(name.empty() || name == "top") home();

        return name.empty() || name == "top";
    }

    open(i->second);
    m_top = row_of_block(i->second);

    if(m_top + 1 < m_rows.size() && gap(m_rows[m_top])) m_top++;

    settle();
    m_chosen = -1;

    return true;
}

// -- Links

bool reader::in_sight(const spot& s) const { return s.last_row >= m_top && s.row < m_top + m_height; }

void reader::show_row(std::size_t row) {
    if(row >= m_top && row < m_top + m_height) return;

    // Neither at the edge, where what it goes with would be out of sight.
    m_top = row - std::min(row, m_height / 3);

    settle();
}

void reader::show_column(const row_of& row, std::size_t column) {
    const std::size_t from = start_of(row);

    if(row.columns > m_room && (column < from || column >= from + m_room))
        m_shift = column - std::min(column, m_room / 3);
}

void reader::show_hit() {
    const hit& h = m_hits[m_hit];

    show_row(h.row);
    show_column(m_rows[h.row], utf8_columns(text_of(m_rows[h.row].text).substr(0, h.from)));
}

bool reader::choose(std::size_t which) {
    const spot& s = m_spots[which];
    const row_of& row = m_rows[s.row];

    m_chosen = int(which);
    show_row(s.row);

    std::size_t column = 0;
    for(std::size_t i = 0; i < s.piece; i++) column += utf8_columns(row.text[i].text);
    show_column(row, column);

    return true;
}

bool reader::next() {
    if(m_chosen >= 0 && in_sight(m_spots[std::size_t(m_chosen)]))
        return std::size_t(m_chosen) + 1 < m_spots.size() && choose(std::size_t(m_chosen) + 1);

    // The first there is on the screen, or if there is none, of all below it.
    std::size_t best = m_spots.size();

    for(std::size_t i = 0; i < m_spots.size(); i++) {
        if(m_spots[i].row < m_top) continue;
        if(m_spots[i].row < m_top + m_height) return choose(i);
        if(best == m_spots.size() || m_spots[i].row < m_spots[best].row) best = i;
    }

    return best < m_spots.size() && choose(best);
}

bool reader::previous() {
    if(m_chosen >= 0 && in_sight(m_spots[std::size_t(m_chosen)]))
        return m_chosen > 0 && choose(std::size_t(m_chosen) - 1);

    std::size_t best = m_spots.size();

    for(std::size_t i = m_spots.size(); i-- > 0; ) {
        if(m_spots[i].row >= m_top + m_height) continue;
        if(m_spots[i].row >= m_top) return choose(i);
        if(best == m_spots.size() || m_spots[i].row > m_spots[best].row) best = i;
    }

    return best < m_spots.size() && choose(best);
}

bool reader::choose(std::size_t screen_row, std::size_t column) {
    const std::size_t at = m_top + screen_row;

    if(screen_row >= m_height || at >= m_rows.size()) return false;

    const row_of& row = m_rows[at];

    column += start_of(row);

    std::size_t piece = 0;

    for(std::size_t end = 0; piece < row.text.size(); piece++) {
        end += utf8_columns(row.text[piece].text);
        if(column < end) break;
    }

    if(piece == row.text.size()) return false;

    for(std::size_t i = 0; i < m_spots.size(); i++) {
        if(!in(m_spots[i], at, piece)) continue;

        m_chosen = int(i);
        return true;
    }

    return false;
}

std::string reader::link() const {
    if(m_chosen < 0) return "";

    const int l = m_spots[std::size_t(m_chosen)].link;

    return l < 0 ? "" : m_page->links[std::size_t(l)];
}

int reader::search() const {
    const auto i = std::find_if(m_fields.begin(), m_fields.end(), [](const page::field& f) { return f.search && !f.disabled; });

    return i == m_fields.end() ? -1 : int(i - m_fields.begin());
}

void reader::fill(int which, const page::field& with) {
    m_fields.at(std::size_t(which)) = with;

    keeping_place([this] { lay_out(); });
}

void reader::press(int which) {
    const page::field f = m_fields.at(std::size_t(which));

    for(page::field& o : m_fields)
        if(o.type == page::field::kind::radio && o.form == f.form && o.name == f.name && !f.name.empty()) o.on = false;

    m_fields[std::size_t(which)].on = true;

    keeping_place([this] { lay_out(); });
}

void reader::reset(int form) {
    for(std::size_t i = 0; i < m_fields.size(); i++)
        if(m_fields[i].form == form) m_fields[i] = m_page->fields[i];

    keeping_place([this] { lay_out(); });
}

bool reader::unfold() {
    if(m_chosen < 0 || m_spots[std::size_t(m_chosen)].fold < 0) return false;

    char& is_open = m_open[std::size_t(m_spots[std::size_t(m_chosen)].fold)];

    keeping_place([&] {
        is_open = !is_open;
        lay_out();
    });

    return true;
}

void reader::unfold_all() {
    bool closed = false;

    for(std::size_t r = 0; r < m_folds.size(); r++) closed = closed || (m_folds[r] && !m_open[r]);

    keeping_place([&] {
        std::fill(m_open.begin(), m_open.end(), closed);
        lay_out();
    });
}

// -- Headings

int reader::under() const {
    if(m_top >= m_rows.size()) return -1;

    const std::size_t block = m_rows[m_top].block;

    const auto i = std::upper_bound(m_headings.begin(), m_headings.end(), block,
                                    [](std::size_t b, const heading& h) { return b < h.block; });

    int at = int(i - m_headings.begin()) - 1;

    // What is beside this comes before it, and it is not under that.
    if(m_page->blocks[block].box < 0) while(at >= 0 && m_page->blocks[m_headings[std::size_t(at)].block].box >= 0) at--;

    return at;
}

void reader::go_to_heading(std::size_t which) {
    m_top = row_of_block(m_headings.at(which).block);

    if(m_top + 1 < m_rows.size() && gap(m_rows[m_top])) m_top++;

    settle();
    m_chosen = -1;
}

// -- Looking for something

void reader::look() {
    m_hits.clear();
    m_marks.clear();

    if(m_words.empty()) return;

    // The page as one line, with one space wherever there was any, and where
    // each byte of that is from.
    std::string all;
    std::vector<std::pair<std::uint32_t, std::uint32_t> > from;

    const auto space = [&](std::size_t r, std::size_t b) {
        if(!all.empty() && all.back() == ' ') return;

        all += ' ';
        from.push_back({ std::uint32_t(r), std::uint32_t(b) });
    };

    for(const part& at : m_order) {
        const row_of& row = m_rows[at.row];
        const std::size_t first = first_of(at), last = last_of(at);

        std::size_t before = 0;

        for(std::size_t i = 0; i < first; i++) before += row.text[i].text.size();

        for(std::size_t i = first; i < last; i++) {
            const std::string& text = row.text[i].text;

            for(std::size_t b = 0; b < text.size(); ) {
                // The line down the side of a quotation is not in it.
                if(text[b] == ' ' || text.compare(b, 3, "│") == 0) {
                    space(at.row, before + b);
                    b += text[b] == ' ' ? 1 : 3;
                    continue;
                }

                all += lower(text[b]);
                from.push_back({ std::uint32_t(at.row), std::uint32_t(before + b++) });
            }

            before += text.size();
        }

        if(!row.goes_on || at.box) space(at.row, before);
    }

    for(std::size_t at = 0; m_hits.size() < MOST_HITS && (at = all.find(m_words, at)) != std::string::npos; ) {
        const std::size_t end = at + m_words.size();

        m_hits.push_back({ from[at].first, from[at].second });

        // As much of it as is on each row.
        for(bool begun = false; at < end; at++, begun = true) {
            const std::size_t row = from[at].first, byte = from[at].second;

            if(begun && m_marks.back().row == row && byte >= m_marks.back().to) m_marks.back().to = byte + 1;
            else m_marks.push_back({ row, byte, byte + 1 });
        }
    }

    std::sort(m_marks.begin(), m_marks.end());

    if(m_hit >= m_hits.size()) m_hit = 0;
}

std::size_t reader::find(const std::string& words) {
    m_words.clear();

    for(const char c : words) {
        if(c != ' ') m_words += lower(c);
        else if(!m_words.empty() && m_words.back() != ' ') m_words += ' ';
    }

    while(!m_words.empty() && m_words.back() == ' ') m_words.pop_back();

    look();

    if(m_hits.empty()) return 0;

    const auto i = std::find_if(m_hits.begin(), m_hits.end(), [this](const hit& h) { return h.row >= m_top; });

    m_hit = i == m_hits.end() ? 0 : std::size_t(i - m_hits.begin());
    show_hit();

    return m_hits.size();
}

bool reader::again(bool forward) {
    if(m_hits.empty()) return false;

    m_hit = (m_hit + (forward ? 1 : m_hits.size() - 1)) % m_hits.size();
    show_hit();

    return true;
}

}
}
}
