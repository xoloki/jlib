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

#include <jlib/util/html.hh>
#include <jlib/util/html_entities.hh>
#include <jlib/util/utf8.hh>

#include <algorithm>

namespace jlib {
namespace util {
namespace html {

namespace {

const char32_t REPLACEMENT = 0xFFFD;

/** What closes a value nothing opened: no character at all. */
const char32_t NO_QUOTE = 0xFFFFFFFE;

// The standard's "ASCII whitespace" is these and CR, which cannot get here:
// consume() has made every newline an LF.
bool is_space(char32_t c) {
    return c == '\t' || c == '\n' || c == '\f' || c == ' ';
}

bool is_upper(char32_t c) { return c >= 'A' && c <= 'Z'; }
bool is_lower(char32_t c) { return c >= 'a' && c <= 'z'; }
bool is_alpha(char32_t c) { return is_upper(c) || is_lower(c); }
bool is_digit(char32_t c) { return c >= '0' && c <= '9'; }
bool is_alnum(char32_t c) { return is_alpha(c) || is_digit(c); }

/** ASCII only, as the standard has it: "add 0x0020 to the code point". */
char32_t lower(char32_t c) { return is_upper(c) ? c + 0x20 : c; }

int hex_digit(char32_t c) {
    if(is_digit(c)) return int(c - '0');
    if(c >= 'A' && c <= 'F') return int(c - 'A') + 10;
    if(c >= 'a' && c <= 'f') return int(c - 'a') + 10;

    return -1;
}

bool same_but_for_case(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
        std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
            return lower((unsigned char)x) == lower((unsigned char)y);
        });
}

bool is_noncharacter(char32_t c) {
    return (c >= 0xFDD0 && c <= 0xFDEF) || (c & 0xFFFE) == 0xFFFE;
}

bool is_control(char32_t c) {
    return c <= 0x1F || (c >= 0x7F && c <= 0x9F);
}

/** 13.2.5.84's table: what a page meant by a C1 control, which is Windows-1252. */
char32_t from_windows_1252(char32_t c) {
    static const char32_t TABLE[32] = {
        0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
        0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
        0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
        0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178
    };

    if(c < 0x80 || c > 0x9F || TABLE[c - 0x80] == 0) return c;

    return TABLE[c - 0x80];
}

/** The longest name in the table that `s` begins with, or null. */
const entity* longest_entity(std::string_view s) {
    std::size_t n = 0;

    while(n < s.size() && n < ENTITY_LONGEST && is_alnum((unsigned char)s[n])) n++;

    if(n < s.size() && n < ENTITY_LONGEST && s[n] == ';') n++;

    for(; n > 0; n--) {
        const std::string_view name = s.substr(0, n);

        const entity* const end = ENTITIES + ENTITY_COUNT;
        const entity* const at =
            std::lower_bound(ENTITIES, end, name,
                             [](const entity& e, std::string_view v) {
                                 return std::string_view(e.name) < v;
                             });

        if(at != end && name == at->name) return at;
    }

    return nullptr;
}

/** Attributes after which looking for a duplicate stops being a walk. */
const std::size_t MANY = 16;

}

tokenizer::tokenizer(std::string input, error_handler on_error)
    : m_input(std::move(input)),
      m_on_error(std::move(on_error))
{}

bool tokenizer::next(token& t) {
    if(m_given == m_ready.size()) {
        m_ready.clear();
        m_given = 0;

        // One step may finish a token. Stopping there, and not reading on, is
        // what lets the caller change the state in time.
        while(m_ready.empty() && !m_finished) step();
    }

    if(m_given == m_ready.size()) return false;

    t = std::move(m_ready[m_given++]);

    return true;
}

// ---------------------------------------------------------------------------
// The input stream, 13.2.3.5

/**
 * "Consume the next input character", newlines normalised on the way.
 *
 * At the end it gives END, and stays there.
 */
char32_t tokenizer::consume() {
    m_current = m_next;

    if(m_next.offset >= m_input.size()) return END;

    char32_t c = utf8_decode(m_input, m_next.offset);

    if(c == '\r') {
        if(m_next.offset < m_input.size() && m_input[m_next.offset] == '\n')
            m_next.offset++;

        c = '\n';
    }

    if(c == '\n') {
        m_next.line++;
        m_next.column = 1;
    }
    else {
        m_next.column += c > 0xFFFF ? 2 : 1;
    }

    // Once each, though a character reconsumed comes through here again.
    if(m_next.offset > m_checked) {
        m_checked = m_next.offset;

        // jlib: no surrogate-in-input-stream. UTF-8 has no way to write one,
        // and the three bytes that would be it are read as U+FFFD.
        if(is_noncharacter(c))
            error("noncharacter-in-input-stream");
        else if(c != 0 && is_control(c) && !is_space(c))
            error("control-character-in-input-stream");
    }

    return c;
}

/** Whether the input at `from` is `what`, which has to be ASCII. */
bool tokenizer::ahead(const place& from, std::string_view what, bool any_case) const {
    const std::string_view s =
        std::string_view(m_input).substr(from.offset, what.size());

    return any_case ? same_but_for_case(s, what) : s == what;
}

/** Consume `ascii` characters already looked at, none of them a newline. */
void tokenizer::take(std::size_t ascii) {
    m_next.offset += ascii;
    m_next.column += ascii;

    m_current = m_next;
    m_current.offset--;
    m_current.column--;

    m_checked = std::max(m_checked, m_next.offset);
}

void tokenizer::error_at(const char* code, const place& p) {
    if(m_on_error) m_on_error({ code, p.line, p.column });
}

// ---------------------------------------------------------------------------
// Emitting

void tokenizer::emit(char32_t c) { utf8_append(m_characters, c); }

/** "Emit the current tag token", or comment, or doctype: whichever it is. */
void tokenizer::emit_current() {
    if(m_token.type == token::kind::start_tag) {
        m_last_start_tag = m_token.name;
    }
    else if(m_token.type == token::kind::end_tag) {
        if(!m_token.attributes.empty()) error("end-tag-with-attributes");
        if(m_token.self_closing) error("end-tag-with-trailing-solidus");

        // jlib: reported and then dropped, since nothing after this may use
        // them.
        m_token.attributes.clear();
        m_token.self_closing = false;
    }

    if(!m_characters.empty()) {
        token run;

        run.type = token::kind::characters;
        run.data.swap(m_characters);
        m_ready.push_back(std::move(run));
    }

    m_ready.push_back(std::move(m_token));
    m_token = token();
}

/** "Emit an end-of-file token." Whatever was being built is abandoned. */
void tokenizer::emit_end() {
    m_token = token();
    emit_current();
    m_finished = true;
}

void tokenizer::start(token::kind k) {
    m_token = token();
    m_token.type = k;
    m_discarding = false;
    m_names.clear();
}

void tokenizer::start_comment(const std::string& text) {
    start(token::kind::comment);
    m_token.data = text;
}

void tokenizer::start_attribute() {
    m_discarding = false;
    m_token.attributes.emplace_back();
}

attribute& tokenizer::current_attribute() {
    return m_discarding ? m_discarded : m_token.attributes.back();
}

/**
 * "When the user agent leaves the attribute name state": a second attribute
 * of the same name goes, and it and its value are read and thrown away.
 *
 * Tags have a handful of attributes, so this looks through them. A tag written
 * by somebody who would like that to take all day has a hundred thousand, and
 * gets a set.
 */
void tokenizer::leave_attribute_name() {
    std::vector<attribute>& all = m_token.attributes;
    const std::string& name = all.back().name;

    bool duplicate = false;

    if(all.size() <= MANY) {
        duplicate = std::any_of(all.begin(), all.end() - 1,
                                [&](const attribute& a) { return a.name == name; });
    }
    else {
        if(m_names.empty())
            for(std::size_t i = 0; i + 1 < all.size(); i++) m_names.insert(all[i].name);

        duplicate = !m_names.insert(name).second;
    }

    if(!duplicate) return;

    error("duplicate-attribute");

    m_discarded = std::move(all.back());
    m_discarding = true;
    all.pop_back();
}

// ---------------------------------------------------------------------------
// Several states that differ only in where they go

/**
 * Data, RCDATA, RAWTEXT, script data and PLAINTEXT.
 *
 * @param references whether `&` starts one here
 * @param less_than  where `<` goes, or this state again if it is only a `<`
 */
void tokenizer::text(char32_t c, bool references, state less_than) {
    if(c == '&' && references) {
        m_return = m_state;
        m_state = state::character_reference;
    }
    else if(c == '<' && less_than != m_state) {
        m_state = less_than;
    }
    else if(c == 0) {
        error("unexpected-null-character");
        emit(m_state == state::data ? c : REPLACEMENT);
    }
    else if(c == END) {
        emit_end();
    }
    else {
        emit(c);
    }
}

/** `<` in rcdata, rawtext, and script data escaped or not: only `</` matters. */
void tokenizer::less_than_sign(char32_t c, state open, state back) {
    if(c == '/') {
        m_buffer.clear();
        m_state = open;
    }
    else {
        emit('<');
        reconsume(back);
    }
}

/** `</` in the same places. */
void tokenizer::end_tag_open(char32_t c, state name, state back) {
    if(is_alpha(c)) {
        start(token::kind::end_tag);
        reconsume(name);
    }
    else {
        emit("</");
        reconsume(back);
    }
}

/** And the name after it, which is only a tag if it is the one that was open. */
void tokenizer::end_tag_name(char32_t c, state back) {
    const bool appropriate =
        !m_last_start_tag.empty() && m_token.name == m_last_start_tag;

    if(appropriate && is_space(c)) {
        m_state = state::before_attribute_name;
    }
    else if(appropriate && c == '/') {
        m_state = state::self_closing_start_tag;
    }
    else if(appropriate && c == '>') {
        m_state = state::data;
        emit_current();
    }
    else if(is_alpha(c)) {
        m_token.name += char(lower(c));
        m_buffer += char(c);
    }
    else {
        emit("</");
        emit(m_buffer);
        reconsume(back);
    }
}

/**
 * Script data escaped and double escaped: a script inside `<!-- -->`.
 *
 * @param dashes how many came just before
 * @param twice  whether a `<script>` has been seen inside, so that the next
 *               `</script>` closes that one and not the element
 */
void tokenizer::escaped(char32_t c, int dashes, bool twice) {
    const state plain = twice ? state::script_data_double_escaped
                              : state::script_data_escaped;

    if(c == '-') {
        if(dashes == 0)
            m_state = twice ? state::script_data_double_escaped_dash
                            : state::script_data_escaped_dash;
        else
            m_state = twice ? state::script_data_double_escaped_dash_dash
                            : state::script_data_escaped_dash_dash;

        emit(c);
    }
    else if(c == '<') {
        m_state = twice ? state::script_data_double_escaped_less_than_sign
                        : state::script_data_escaped_less_than_sign;

        if(twice) emit(c);
    }
    else if(c == '>' && dashes == 2) {
        m_state = state::script_data;
        emit(c);
    }
    else if(c == 0) {
        error("unexpected-null-character");
        m_state = plain;
        emit(REPLACEMENT);
    }
    else if(c == END) {
        error("eof-in-script-html-comment-like-text");
        emit_end();
    }
    else {
        m_state = plain;
        emit(c);
    }
}

/** Double escape start, and end: is this the word `script`? */
void tokenizer::double_escape_edge(char32_t c, state if_script, state otherwise) {
    if(is_space(c) || c == '/' || c == '>') {
        m_state = m_buffer == "script" ? if_script : otherwise;
        emit(c);
    }
    else if(is_alpha(c)) {
        m_buffer += char(lower(c));
        emit(c);
    }
    else {
        reconsume(otherwise);
    }
}

/** An attribute's value between two of `quote`. */
void tokenizer::attribute_value(char32_t c, char32_t quote) {
    if(c == quote) {
        m_state = state::after_attribute_value_quoted;
    }
    else if(c == '&') {
        m_return = m_state;
        m_state = state::character_reference;
    }
    else if(c == 0) {
        error("unexpected-null-character");
        utf8_append(current_attribute().value, REPLACEMENT);
    }
    else if(c == END) {
        error("eof-in-tag");
        emit_end();
    }
    else {
        utf8_append(current_attribute().value, c);
    }
}

/** A doctype closed too soon: quirks, and what there was of it still goes. */
void tokenizer::abrupt_doctype(const char* code) {
    error(code);
    m_token.force_quirks = true;
    m_state = state::data;
    emit_current();
}

/** And one the document ended inside. */
void tokenizer::end_in_doctype() {
    error("eof-in-doctype");
    m_token.force_quirks = true;
    emit_current();
    emit_end();
}

/**
 * The four states between a doctype's keyword and the quote that opens an
 * identifier.
 *
 * @param missing_space what it is called when the quote came too soon, or null
 *                      if there has been a space
 */
void tokenizer::before_identifier(char32_t c, bool is_public, const char* missing_space) {
    if(is_space(c)) {
        if(missing_space)
            m_state = is_public ? state::before_doctype_public_identifier
                                : state::before_doctype_system_identifier;
    }
    else if(c == '"' || c == '\'') {
        if(missing_space) error(missing_space);

        (is_public ? m_token.public_id : m_token.system_id) = std::string();

        if(is_public)
            m_state = c == '"' ? state::doctype_public_identifier_double_quoted
                               : state::doctype_public_identifier_single_quoted;
        else
            m_state = c == '"' ? state::doctype_system_identifier_double_quoted
                               : state::doctype_system_identifier_single_quoted;
    }
    else if(c == '>') {
        abrupt_doctype(is_public ? "missing-doctype-public-identifier"
                                 : "missing-doctype-system-identifier");
    }
    else if(c == END) {
        end_in_doctype();
    }
    else {
        error(is_public ? "missing-quote-before-doctype-public-identifier"
                        : "missing-quote-before-doctype-system-identifier");
        m_token.force_quirks = true;
        reconsume(state::bogus_doctype);
    }
}

/** An identifier, up to its other quote. */
void tokenizer::identifier(char32_t c, char32_t quote, bool is_public) {
    std::string& id = *(is_public ? m_token.public_id : m_token.system_id);

    if(c == quote) {
        m_state = is_public ? state::after_doctype_public_identifier
                            : state::after_doctype_system_identifier;
    }
    else if(c == 0) {
        error("unexpected-null-character");
        utf8_append(id, REPLACEMENT);
    }
    else if(c == '>') {
        abrupt_doctype(is_public ? "abrupt-doctype-public-identifier"
                                 : "abrupt-doctype-system-identifier");
    }
    else if(c == END) {
        end_in_doctype();
    }
    else {
        utf8_append(id, c);
    }
}

// ---------------------------------------------------------------------------
// Character references

bool tokenizer::in_attribute() const {
    return m_return == state::attribute_value_double_quoted ||
           m_return == state::attribute_value_single_quoted ||
           m_return == state::attribute_value_unquoted;
}

/** "Flush code points consumed as a character reference." */
void tokenizer::flush_reference() {
    if(in_attribute()) current_attribute().value += m_buffer;
    else emit(m_buffer);
}

/** 13.2.5.78, which reads the whole name at once. */
void tokenizer::named_character_reference() {
    const entity* const e =
        longest_entity(std::string_view(m_input).substr(m_next.offset, ENTITY_LONGEST));

    if(!e) {
        flush_reference();
        m_state = state::ambiguous_ampersand;

        return;
    }

    const std::string_view name = e->name;

    take(name.size());

    const bool closed = name.back() == ';';
    const char32_t after = m_next.offset < m_input.size()
        ? (unsigned char)m_input[m_next.offset] : END;

    // "For historical reasons": `?a=1&copy=2` in a link is not a ©.
    if(in_attribute() && !closed && (after == '=' || is_alnum(after))) {
        m_buffer += name;
    }
    else {
        if(!closed) error_at("missing-semicolon-after-character-reference", m_next);

        m_buffer.clear();
        utf8_append(m_buffer, e->first);

        if(e->second) utf8_append(m_buffer, e->second);
    }

    flush_reference();
    m_state = m_return;
}

/** 13.2.5.84. */
void tokenizer::numeric_character_reference_end() {
    if(m_code == 0) {
        error_at("null-character-reference", m_next);
        m_code = REPLACEMENT;
    }
    else if(m_code > 0x10FFFF) {
        error_at("character-reference-outside-unicode-range", m_next);
        m_code = REPLACEMENT;
    }
    else if(m_code >= 0xD800 && m_code <= 0xDFFF) {
        error_at("surrogate-character-reference", m_next);
        m_code = REPLACEMENT;
    }
    else if(is_noncharacter(m_code)) {
        error_at("noncharacter-character-reference", m_next);
    }
    else if(is_control(m_code) && !is_space(m_code)) {
        error_at("control-character-reference", m_next);
        m_code = from_windows_1252(m_code);
    }

    m_buffer.clear();
    utf8_append(m_buffer, m_code);
    flush_reference();
    m_state = m_return;
}

// ---------------------------------------------------------------------------

/** 13.2.5.42: after `<!`. */
void tokenizer::markup_declaration_open() {
    if(ahead(m_next, "--", false)) {
        take(2);
        start_comment("");
        m_state = state::comment_start;
    }
    else if(ahead(m_next, "DOCTYPE", true)) {
        take(7);
        m_state = state::doctype;
    }
    else if(ahead(m_next, "[CDATA[", false)) {
        take(7);

        if(m_foreign) {
            m_state = state::cdata_section;
        }
        else {
            error("cdata-in-html-content");
            start_comment("[CDATA[");
            m_state = state::bogus_comment;
        }
    }
    else {
        // "Don't consume anything", but it has been looked at, and what is
        // wrong with the character itself is said first.
        consume();
        error("incorrectly-opened-comment");
        start_comment("");
        reconsume(state::bogus_comment);
    }
}

/** One turn of the machine. */
void tokenizer::step() {
    // The three that do not begin by consuming a character.
    switch(m_state) {
    case state::markup_declaration_open:         return markup_declaration_open();
    case state::named_character_reference:       return named_character_reference();
    case state::numeric_character_reference_end: return numeric_character_reference_end();
    default: break;
    }

    const char32_t c = consume();

    switch(m_state) {
    case state::markup_declaration_open:
    case state::named_character_reference:
    case state::numeric_character_reference_end:
        return;

    case state::data:
        return text(c, true, state::tag_open);
    case state::rcdata:
        return text(c, true, state::rcdata_less_than_sign);
    case state::rawtext:
        return text(c, false, state::rawtext_less_than_sign);
    case state::script_data:
        return text(c, false, state::script_data_less_than_sign);
    case state::plaintext:
        return text(c, false, state::plaintext);

    case state::tag_open:
        if(c == '!') {
            m_state = state::markup_declaration_open;
        }
        else if(c == '/') {
            m_state = state::end_tag_open;
        }
        else if(is_alpha(c)) {
            start(token::kind::start_tag);
            reconsume(state::tag_name);
        }
        else if(c == '?') {
            m_buffer.clear();
            m_state = state::processing_instruction_open;
        }
        else if(c == END) {
            error("eof-before-tag-name");
            emit('<');
            emit_end();
        }
        else {
            error("invalid-first-character-of-tag-name");
            emit('<');
            reconsume(state::data);
        }
        return;

    case state::end_tag_open:
        if(is_alpha(c)) {
            start(token::kind::end_tag);
            reconsume(state::tag_name);
        }
        else if(c == '>') {
            error("missing-end-tag-name");
            m_state = state::data;
        }
        else if(c == END) {
            error("eof-before-tag-name");
            emit("</");
            emit_end();
        }
        else {
            error("invalid-first-character-of-tag-name");
            start_comment("");
            reconsume(state::bogus_comment);
        }
        return;

    case state::tag_name:
        if(is_space(c)) {
            m_state = state::before_attribute_name;
        }
        else if(c == '/') {
            m_state = state::self_closing_start_tag;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == 0) {
            error("unexpected-null-character");
            utf8_append(m_token.name, REPLACEMENT);
        }
        else if(c == END) {
            error("eof-in-tag");
            emit_end();
        }
        else {
            utf8_append(m_token.name, lower(c));
        }
        return;

    case state::rcdata_less_than_sign:
        return less_than_sign(c, state::rcdata_end_tag_open, state::rcdata);
    case state::rcdata_end_tag_open:
        return end_tag_open(c, state::rcdata_end_tag_name, state::rcdata);
    case state::rcdata_end_tag_name:
        return end_tag_name(c, state::rcdata);

    case state::rawtext_less_than_sign:
        return less_than_sign(c, state::rawtext_end_tag_open, state::rawtext);
    case state::rawtext_end_tag_open:
        return end_tag_open(c, state::rawtext_end_tag_name, state::rawtext);
    case state::rawtext_end_tag_name:
        return end_tag_name(c, state::rawtext);

    case state::script_data_less_than_sign:
        if(c == '!') {
            m_state = state::script_data_escape_start;
            emit("<!");
            return;
        }
        return less_than_sign(c, state::script_data_end_tag_open, state::script_data);
    case state::script_data_end_tag_open:
        return end_tag_open(c, state::script_data_end_tag_name, state::script_data);
    case state::script_data_end_tag_name:
        return end_tag_name(c, state::script_data);

    case state::script_data_escape_start:
    case state::script_data_escape_start_dash:
        if(c == '-') {
            m_state = m_state == state::script_data_escape_start
                ? state::script_data_escape_start_dash
                : state::script_data_escaped_dash_dash;
            emit(c);
        }
        else {
            reconsume(state::script_data);
        }
        return;

    case state::script_data_escaped:           return escaped(c, 0, false);
    case state::script_data_escaped_dash:      return escaped(c, 1, false);
    case state::script_data_escaped_dash_dash: return escaped(c, 2, false);

    case state::script_data_escaped_less_than_sign:
        if(is_alpha(c)) {
            m_buffer.clear();
            emit('<');
            reconsume(state::script_data_double_escape_start);
            return;
        }
        return less_than_sign(c, state::script_data_escaped_end_tag_open,
                              state::script_data_escaped);
    case state::script_data_escaped_end_tag_open:
        return end_tag_open(c, state::script_data_escaped_end_tag_name,
                            state::script_data_escaped);
    case state::script_data_escaped_end_tag_name:
        return end_tag_name(c, state::script_data_escaped);

    case state::script_data_double_escape_start:
        return double_escape_edge(c, state::script_data_double_escaped,
                                  state::script_data_escaped);

    case state::script_data_double_escaped:           return escaped(c, 0, true);
    case state::script_data_double_escaped_dash:      return escaped(c, 1, true);
    case state::script_data_double_escaped_dash_dash: return escaped(c, 2, true);

    case state::script_data_double_escaped_less_than_sign:
        if(c == '/') {
            m_buffer.clear();
            m_state = state::script_data_double_escape_end;
            emit(c);
        }
        else {
            reconsume(state::script_data_double_escaped);
        }
        return;

    case state::script_data_double_escape_end:
        return double_escape_edge(c, state::script_data_escaped,
                                  state::script_data_double_escaped);

    case state::before_attribute_name:
        if(is_space(c)) return;

        if(c == '/' || c == '>' || c == END) {
            reconsume(state::after_attribute_name);
        }
        else if(c == '=') {
            error("unexpected-equals-sign-before-attribute-name");
            start_attribute();
            current_attribute().name = "=";
            m_state = state::attribute_name;
        }
        else {
            start_attribute();
            reconsume(state::attribute_name);
        }
        return;

    case state::attribute_name:
        if(is_space(c) || c == '/' || c == '>' || c == END) {
            leave_attribute_name();
            reconsume(state::after_attribute_name);
        }
        else if(c == '=') {
            leave_attribute_name();
            m_state = state::before_attribute_value;
        }
        else if(c == 0) {
            error("unexpected-null-character");
            utf8_append(current_attribute().name, REPLACEMENT);
        }
        else {
            if(c == '"' || c == '\'' || c == '<')
                error("unexpected-character-in-attribute-name");

            utf8_append(current_attribute().name, lower(c));
        }
        return;

    case state::after_attribute_name:
        if(is_space(c)) return;

        if(c == '/') {
            m_state = state::self_closing_start_tag;
        }
        else if(c == '=') {
            m_state = state::before_attribute_value;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-tag");
            emit_end();
        }
        else {
            start_attribute();
            reconsume(state::attribute_name);
        }
        return;

    case state::before_attribute_value:
        if(is_space(c)) return;

        if(c == '"') {
            m_state = state::attribute_value_double_quoted;
        }
        else if(c == '\'') {
            m_state = state::attribute_value_single_quoted;
        }
        else if(c == '>') {
            error("missing-attribute-value");
            m_state = state::data;
            emit_current();
        }
        else {
            reconsume(state::attribute_value_unquoted);
        }
        return;

    case state::attribute_value_double_quoted: return attribute_value(c, '"');
    case state::attribute_value_single_quoted: return attribute_value(c, '\'');

    case state::attribute_value_unquoted:
        if(is_space(c)) {
            m_state = state::before_attribute_name;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else {
            if(c == '"' || c == '\'' || c == '<' || c == '=' || c == '`')
                error("unexpected-character-in-unquoted-attribute-value");

            // The rest is as between quotes, with nothing for a quote.
            attribute_value(c, NO_QUOTE);
        }
        return;

    case state::after_attribute_value_quoted:
        if(is_space(c)) {
            m_state = state::before_attribute_name;
        }
        else if(c == '/') {
            m_state = state::self_closing_start_tag;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-tag");
            emit_end();
        }
        else {
            error("missing-whitespace-between-attributes");
            reconsume(state::before_attribute_name);
        }
        return;

    case state::self_closing_start_tag:
        if(c == '>') {
            m_token.self_closing = true;
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-tag");
            emit_end();
        }
        else {
            error("unexpected-solidus-in-tag");
            reconsume(state::before_attribute_name);
        }
        return;

    case state::bogus_comment:
        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            emit_current();
            emit_end();
        }
        else if(c == 0) {
            error("unexpected-null-character");
            utf8_append(m_token.data, REPLACEMENT);
        }
        else {
            utf8_append(m_token.data, c);
        }
        return;

    case state::comment_start:
        if(c == '-') {
            m_state = state::comment_start_dash;
        }
        else if(c == '>') {
            error("abrupt-closing-of-empty-comment");
            m_state = state::data;
            emit_current();
        }
        else {
            reconsume(state::comment);
        }
        return;

    case state::comment_start_dash:
        if(c == '>') {
            error("abrupt-closing-of-empty-comment");
            m_state = state::data;
            emit_current();
            return;
        }
        [[fallthrough]];
    case state::comment_end_dash:
        if(c == '-') {
            m_state = state::comment_end;
        }
        else if(c == END) {
            error("eof-in-comment");
            emit_current();
            emit_end();
        }
        else {
            m_token.data += '-';
            reconsume(state::comment);
        }
        return;

    case state::comment:
        if(c == '<') {
            m_token.data += '<';
            m_state = state::comment_less_than_sign;
        }
        else if(c == '-') {
            m_state = state::comment_end_dash;
        }
        else if(c == 0) {
            error("unexpected-null-character");
            utf8_append(m_token.data, REPLACEMENT);
        }
        else if(c == END) {
            error("eof-in-comment");
            emit_current();
            emit_end();
        }
        else {
            utf8_append(m_token.data, c);
        }
        return;

    case state::comment_less_than_sign:
        if(c == '!') {
            m_token.data += '!';
            m_state = state::comment_less_than_sign_bang;
        }
        else if(c == '<') {
            m_token.data += '<';
        }
        else {
            reconsume(state::comment);
        }
        return;

    case state::comment_less_than_sign_bang:
        if(c == '-') m_state = state::comment_less_than_sign_bang_dash;
        else reconsume(state::comment);
        return;

    case state::comment_less_than_sign_bang_dash:
        if(c == '-') m_state = state::comment_less_than_sign_bang_dash_dash;
        else reconsume(state::comment_end_dash);
        return;

    case state::comment_less_than_sign_bang_dash_dash:
        if(c != '>' && c != END) error("nested-comment");
        reconsume(state::comment_end);
        return;

    case state::comment_end:
        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == '!') {
            m_state = state::comment_end_bang;
        }
        else if(c == '-') {
            m_token.data += '-';
        }
        else if(c == END) {
            error("eof-in-comment");
            emit_current();
            emit_end();
        }
        else {
            m_token.data += "--";
            reconsume(state::comment);
        }
        return;

    case state::comment_end_bang:
        if(c == '-') {
            m_token.data += "--!";
            m_state = state::comment_end_dash;
        }
        else if(c == '>') {
            error("incorrectly-closed-comment");
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-comment");
            emit_current();
            emit_end();
        }
        else {
            m_token.data += "--!";
            reconsume(state::comment);
        }
        return;

    case state::doctype:
        if(is_space(c)) {
            m_state = state::before_doctype_name;
        }
        else if(c == END) {
            start(token::kind::doctype);
            end_in_doctype();
        }
        else {
            if(c != '>') error("missing-whitespace-before-doctype-name");
            reconsume(state::before_doctype_name);
        }
        return;

    case state::before_doctype_name:
        if(is_space(c)) return;

        start(token::kind::doctype);

        if(c == '>') {
            abrupt_doctype("missing-doctype-name");
        }
        else if(c == END) {
            end_in_doctype();
        }
        else {
            // The name's first character is read as the rest are.
            reconsume(state::doctype_name);
        }
        return;

    case state::doctype_name:
        if(is_space(c)) {
            m_state = state::after_doctype_name;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == 0) {
            error("unexpected-null-character");
            utf8_append(m_token.name, REPLACEMENT);
        }
        else if(c == END) {
            end_in_doctype();
        }
        else {
            utf8_append(m_token.name, lower(c));
        }
        return;

    case state::after_doctype_name:
        if(is_space(c)) return;

        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            end_in_doctype();
        }
        else if(ahead(m_current, "PUBLIC", true)) {
            take(5);
            m_state = state::after_doctype_public_keyword;
        }
        else if(ahead(m_current, "SYSTEM", true)) {
            take(5);
            m_state = state::after_doctype_system_keyword;
        }
        else {
            error("invalid-character-sequence-after-doctype-name");
            m_token.force_quirks = true;
            reconsume(state::bogus_doctype);
        }
        return;

    case state::after_doctype_public_keyword:
        return before_identifier(c, true,
                                 "missing-whitespace-after-doctype-public-keyword");
    case state::before_doctype_public_identifier:
        return before_identifier(c, true, nullptr);
    case state::doctype_public_identifier_double_quoted:
        return identifier(c, '"', true);
    case state::doctype_public_identifier_single_quoted:
        return identifier(c, '\'', true);

    // Between a public identifier and a system one, which need not be there.
    case state::after_doctype_public_identifier:
    case state::between_doctype_public_and_system_identifiers:
        if(is_space(c)) {
            m_state = state::between_doctype_public_and_system_identifiers;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else {
            before_identifier(c, false,
                              m_state == state::after_doctype_public_identifier
                              ? "missing-whitespace-between-doctype-public-and-system-identifiers"
                              : nullptr);
        }
        return;

    case state::after_doctype_system_keyword:
        return before_identifier(c, false,
                                 "missing-whitespace-after-doctype-system-keyword");
    case state::before_doctype_system_identifier:
        return before_identifier(c, false, nullptr);
    case state::doctype_system_identifier_double_quoted:
        return identifier(c, '"', false);
    case state::doctype_system_identifier_single_quoted:
        return identifier(c, '\'', false);

    case state::after_doctype_system_identifier:
        if(is_space(c)) return;

        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            end_in_doctype();
        }
        else {
            // "This does not set the force-quirks flag to on."
            error("unexpected-character-after-doctype-system-identifier");
            reconsume(state::bogus_doctype);
        }
        return;

    case state::bogus_doctype:
        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == 0) {
            error("unexpected-null-character");
        }
        else if(c == END) {
            emit_current();
            emit_end();
        }
        return;

    case state::cdata_section:
        if(c == ']') {
            m_state = state::cdata_section_bracket;
        }
        else if(c == END) {
            error("eof-in-cdata");
            emit_end();
        }
        else {
            emit(c);
        }
        return;

    case state::cdata_section_bracket:
        if(c == ']') {
            m_state = state::cdata_section_end;
        }
        else {
            emit(']');
            reconsume(state::cdata_section);
        }
        return;

    case state::cdata_section_end:
        if(c == ']') {
            emit(c);
        }
        else if(c == '>') {
            m_state = state::data;
        }
        else {
            emit("]]");
            reconsume(state::cdata_section);
        }
        return;

    case state::processing_instruction_open:
        if(is_alpha(c) || c == '_') {
            reconsume(state::processing_instruction_target);
        }
        else if(c == END) {
            error("eof-in-processing-instruction");
            emit_end();
        }
        else {
            error("invalid-first-character-of-processing-instruction-target");
            start_comment("?" + m_buffer);
            reconsume(state::bogus_comment);
        }
        return;

    case state::processing_instruction_target:
        if(is_space(c) || c == '?' || c == '>') {
            if(same_but_for_case(m_buffer, "xml") ||
               same_but_for_case(m_buffer, "xml-stylesheet")) {
                error("disallowed-processing-instruction-target");
                start_comment("?" + m_buffer);
                reconsume(state::bogus_comment);
            }
            else {
                start(token::kind::processing_instruction);
                m_token.name = m_buffer;
                reconsume(state::after_processing_instruction_target);
            }
        }
        else if(is_alnum(c) || c == '-' || c == '_') {
            m_buffer += char(c);
        }
        else if(c == END) {
            error("eof-in-processing-instruction");
            emit_end();
        }
        else {
            error("invalid-processing-instruction-target");
            start_comment("?" + m_buffer);
            reconsume(state::bogus_comment);
        }
        return;

    case state::after_processing_instruction_target:
        if(!is_space(c)) reconsume(state::processing_instruction_data);
        return;

    case state::processing_instruction_data:
        if(c == '?') {
            m_state = state::processing_instruction_questionable;
        }
        else if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-processing-instruction");
            emit_end();
        }
        else {
            utf8_append(m_token.data, c);
        }
        return;

    case state::processing_instruction_questionable:
        if(c == '>') {
            m_state = state::data;
            emit_current();
        }
        else if(c == END) {
            error("eof-in-processing-instruction");
            emit_end();
        }
        else {
            m_token.data += '?';
            reconsume(state::processing_instruction_data);
        }
        return;

    case state::character_reference:
        m_buffer = "&";

        if(is_alnum(c)) {
            reconsume(state::named_character_reference);
        }
        else if(c == '#') {
            m_buffer += '#';
            m_state = state::numeric_character_reference;
        }
        else {
            flush_reference();
            reconsume(m_return);
        }
        return;

    case state::ambiguous_ampersand:
        if(is_alnum(c)) {
            if(in_attribute()) current_attribute().value += char(c);
            else emit(c);
        }
        else {
            if(c == ';') error("unknown-named-character-reference");
            reconsume(m_return);
        }
        return;

    case state::numeric_character_reference:
        m_code = 0;

        if(c == 'x' || c == 'X') {
            m_buffer += char(c);
            m_state = state::hexadecimal_character_reference_start;
            return;
        }
        [[fallthrough]];
    case state::hexadecimal_character_reference_start: {
        const bool hex = m_state == state::hexadecimal_character_reference_start;

        if(hex ? hex_digit(c) >= 0 : is_digit(c)) {
            reconsume(hex ? state::hexadecimal_character_reference
                          : state::decimal_character_reference);
        }
        else {
            error("absence-of-digits-in-numeric-character-reference");
            flush_reference();
            reconsume(m_return);
        }
        return;
    }

    case state::hexadecimal_character_reference:
    case state::decimal_character_reference: {
        const bool hex = m_state == state::hexadecimal_character_reference;
        const int digit = hex ? hex_digit(c) : is_digit(c) ? int(c - '0') : -1;

        if(digit >= 0) {
            // jlib: stops growing once it is out of range, which is where the
            // standard's number ends up as well, by way of a bigger integer.
            if(m_code <= 0x10FFFF)
                m_code = m_code * (hex ? 16 : 10) + char32_t(digit);
        }
        else if(c == ';') {
            m_state = state::numeric_character_reference_end;
        }
        else {
            error("missing-semicolon-after-character-reference");
            reconsume(state::numeric_character_reference_end);
        }
        return;
    }
    }
}

}
}
}
