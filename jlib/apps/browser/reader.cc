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
    case page::region::kind::aside: break;
    }

    return "Beside it";
}

}

reader::reader(std::shared_ptr<const page::content> page_) : m_page(std::move(page_)) {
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

    const bool wider = width != m_width;
    const place was = where();

    m_height = height;
    m_room = std::max(room, width);

    if(wider) {
        keeping_place([&] {
            m_width = width;
            m_lines = page::lines(*m_page, m_width);
            lay_out();
        });
    }

    go(was);
}

template<typename F> void reader::keeping_place(F change) {
    const place was = where();

    // Which of its block's it is, there being no other way to say it that is
    // the same at another width.
    int link = -1, fold = -1;
    std::size_t block = 0, nth = 0;

    if(m_chosen >= 0) {
        const spot& s = m_spots[std::size_t(m_chosen)];

        link = s.link;
        fold = s.fold;
        block = m_rows[s.row].block;

        for(int i = m_chosen; i-- > 0 && m_rows[m_spots[std::size_t(i)].row].block == block; ) nth++;
    }

    m_chosen = -1;

    change();

    for(std::size_t i = 0; i < m_spots.size() && (link >= 0 || fold >= 0); i++) {
        const spot& s = m_spots[i];

        if(s.fold != fold || (fold < 0 && m_rows[s.row].block != block)) continue;
        if(fold < 0 && nth-- > 0) continue;

        if(s.link == link) m_chosen = int(i);
        break;
    }

    go(was);
}

void reader::lay_out() {
    const std::vector<page::region>& all = m_page->regions;

    // The outermost that is closed, of what each region is in and itself.
    std::vector<int> shut(all.size(), -1);

    for(std::size_t r = 0; r < all.size(); r++) {
        const int in = all[r].within;

        shut[r] = in >= 0 && shut[std::size_t(in)] >= 0 ? shut[std::size_t(in)] :
            m_folds[r] && !m_open[r] ? int(r) : -1;
    }

    std::vector<char> said(all.size(), 0);

    m_rows.clear();

    const auto add_fold = [&](int r, std::size_t block) {
        row_of row;
        const std::size_t links = m_inside[std::size_t(r)];

        row.block = block;
        row.fold = r;
        row.text.push_back({ (m_open[std::size_t(r)] ? "▾ " : "▸ ") + name_of(all[std::size_t(r)]), page::PLAIN, -1 });

        if(links && !m_open[std::size_t(r)])
            row.text.back().text += " (" + std::to_string(links) + (links == 1 ? " link)" : " links)");

        // Folds are together, and apart from what is not one.
        if(!m_rows.empty() && m_rows.back().fold < 0 && !blank(m_rows.back().text)) {
            m_rows.push_back(row_of());
            m_rows.back().block = block;
        }

        m_rows.push_back(std::move(row));
    };

    for(const page::line& l : m_lines) {
        const int r = m_page->blocks[l.from].region;

        if(r >= 0) {
            const int closed = shut[std::size_t(r)];

            // Those that are open and have not been said to be, outermost first.
            std::vector<int> opened;

            for(int i = r; i >= 0 && !said[std::size_t(i)]; i = all[std::size_t(i)].within) {
                said[std::size_t(i)] = 1;

                if(m_folds[std::size_t(i)] && (closed < 0 || i <= closed)) opened.push_back(i);
            }

            for(std::size_t i = opened.size(); i-- > 0; ) add_fold(opened[i], l.from);

            if(closed >= 0) continue;
        }

        // A gap is of the block after it, and so is the first there is.
        if(blank(l.text) && (m_rows.empty() || blank(m_rows.back().text))) continue;

        if(!m_rows.empty() && m_rows.back().fold >= 0 && !blank(l.text)) {
            m_rows.push_back(row_of());
            m_rows.back().block = l.from;
        }

        row_of row;

        row.text = l.text;
        row.block = l.from;
        m_rows.push_back(std::move(row));
    }

    for(row_of& row : m_rows)
        for(const page::piece& p : row.text) row.columns += utf8_columns(p.text);

    find_spots();
    look();
}

void reader::find_spots() {
    m_spots.clear();

    // Whether the last of them went to the very end of its row, and so may go
    // on in the next.
    bool open = false;

    for(std::size_t r = 0; r < m_rows.size(); r++) {
        const row_of& row = m_rows[r];

        if(row.fold >= 0) {
            spot s;
            s.fold = row.fold;
            s.row = s.last_row = r;
            s.piece = 0;
            s.last_piece = row.text.size() - 1;
            m_spots.push_back(s);
            open = false;
            continue;
        }

        if(open && m_rows[r - 1].block != row.block) open = false;

        // A table's next row, unless it begins with the blank that is where the
        // cells before this one have ended.
        if(open && m_page->blocks[row.block].type == page::block::kind::table && !row.text.empty() &&
           row.text[0].link >= 0)
            open = false;

        for(std::size_t i = 0; i < row.text.size(); i++) {
            const page::piece& p = row.text[i];

            if(p.link < 0) {
                open = open && i == 0 && margin(p.text);
                continue;
            }

            if(open && m_spots.back().link == p.link) {
                m_spots.back().last_row = r;
                m_spots.back().last_piece = i;
            }
            else {
                spot s;
                s.link = p.link;
                s.row = s.last_row = r;
                s.piece = s.last_piece = i;
                m_spots.push_back(s);
            }

            open = true;
        }
    }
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

    auto hit = std::lower_bound(m_hits.begin(), m_hits.end(), at,
                                [](const struct hit& h, std::size_t r) { return h.last_row < r; });

    std::size_t column = 0, byte = 0;

    for(std::size_t i = 0; i < row.text.size(); i++) {
        const page::piece& p = row.text[i];

        span like;

        like.looks = p.looks;
        like.link = p.link >= 0;
        like.fold = row.fold >= 0;

        if(m_chosen >= 0) {
            const spot& s = m_spots[std::size_t(m_chosen)];

            like.chosen = (p.link >= 0 || like.fold) && std::make_pair(at, i) >= std::make_pair(s.row, s.piece) &&
                std::make_pair(at, i) <= std::make_pair(s.last_row, s.last_piece);
        }

        for(std::size_t b = 0; b < p.text.size(); ) {
            const std::size_t start = b;
            const std::size_t wide = utf8_columns(utf8_decode(p.text, b));

            const std::size_t here = byte + start;

            while(hit != m_hits.end() && hit->last_row == at && here >= hit->to) ++hit;

            like.found = hit != m_hits.end() && hit->row <= at && (hit->row < at || here >= hit->from) &&
                (hit->last_row > at || here < hit->to);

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

    if(m_top + 1 < m_rows.size() && blank(m_rows[m_top].text)) m_top++;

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

    const auto i = std::lower_bound(m_spots.begin(), m_spots.end(), m_top,
                                    [](const spot& s, std::size_t r) { return s.row < r; });

    return i != m_spots.end() && choose(std::size_t(i - m_spots.begin()));
}

bool reader::previous() {
    if(m_chosen >= 0 && in_sight(m_spots[std::size_t(m_chosen)]))
        return m_chosen > 0 && choose(std::size_t(m_chosen) - 1);

    const auto i = std::lower_bound(m_spots.begin(), m_spots.end(), m_top + m_height,
                                    [](const spot& s, std::size_t r) { return s.row < r; });

    return i != m_spots.begin() && choose(std::size_t(i - m_spots.begin()) - 1);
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
        const spot& s = m_spots[i];

        if(s.row > at) break;

        if((row.fold >= 0 || row.text[piece].link >= 0) &&
           std::make_pair(at, piece) >= std::make_pair(s.row, s.piece) &&
           std::make_pair(at, piece) <= std::make_pair(s.last_row, s.last_piece)) {
            m_chosen = int(i);
            return true;
        }
    }

    return false;
}

std::string reader::link() const {
    if(m_chosen < 0) return "";

    const int l = m_spots[std::size_t(m_chosen)].link;

    return l < 0 ? "" : m_page->links[std::size_t(l)];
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

    return int(i - m_headings.begin()) - 1;
}

void reader::go_to_heading(std::size_t which) {
    m_top = row_of_block(m_headings.at(which).block);

    if(m_top + 1 < m_rows.size() && blank(m_rows[m_top].text)) m_top++;

    settle();
    m_chosen = -1;
}

// -- Looking for something

void reader::look() {
    m_hits.clear();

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

    for(std::size_t r = 0; r < m_rows.size(); r++) {
        const std::string text = text_of(m_rows[r].text);

        for(std::size_t b = 0; b < text.size(); ) {
            // The line down the side of a quotation is not in it.
            if(text[b] == ' ' || text.compare(b, 3, "│") == 0) {
                space(r, b);
                b += text[b] == ' ' ? 1 : 3;
                continue;
            }

            all += lower(text[b]);
            from.push_back({ std::uint32_t(r), std::uint32_t(b++) });
        }

        space(r, text.size());
    }

    for(std::size_t at = 0; m_hits.size() < MOST_HITS && (at = all.find(m_words, at)) != std::string::npos; ) {
        const std::size_t end = at + m_words.size() - 1;

        m_hits.push_back({ from[at].first, from[at].second, from[end].first, from[end].second + 1 });

        at = end + 1;
    }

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

    const auto i = std::lower_bound(m_hits.begin(), m_hits.end(), m_top,
                                    [](const hit& h, std::size_t r) { return h.row < r; });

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
