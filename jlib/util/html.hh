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

#ifndef JLIB_UTIL_HTML_HH
#define JLIB_UTIL_HTML_HH

#include <cstddef>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace jlib {
namespace util {

/**
 * HTML, as the WHATWG's standard reads it (#398).
 *
 * This is the first half of it, 13.2.5: characters in, tokens out. Tree
 * construction, 13.2.6, is the other half and is not here yet.
 *
 * ## Not a grammar, and not abnf
 *
 * Everything else in this library that parses does it from a published grammar
 * pasted into a header. HTML has none. The standard gives a state machine
 * instead, and says what to do with every character in every state, so this
 * follows it the only way there is to: the states have the standard's names,
 * in its order, and html.cc can be read beside it. A departure is marked
 * "; jlib:" where it is made, as the rfc*.hh headers do.
 *
 * ## It does not fail
 *
 * Every string is a document. What the standard calls a parse error is a
 * remark, with one mandated way of carrying on after it, so nothing here
 * throws and there is no exception class: a caller who wants the remarks
 * passes `on_error`, and everybody else gets the same tokens without them.
 * That is the opposite of util::xml, on purpose. XML asks for a document to be
 * refused, and HTML forbids it.
 *
 * ## What it takes
 *
 * UTF-8. A byte that is not UTF-8 is read as U+FFFD. Finding out that a page is
 * in some other encoding, converting it, and removing a byte order mark are
 * the caller's, and nothing in jlib does them yet.
 */
namespace html {

struct attribute {
    std::string name;
    std::string value;
};

/** What the standard calls a parse error. */
struct parse_error {
    const char* code;       ///< the standard's name for it

    std::size_t line;       ///< from one

    /**
     * From one, in UTF-16 units: a character past U+FFFF counts twice.
     * That is how the conformance suite counts, having been written for
     * browsers, and a second way of counting would only be a way to disagree.
     */
    std::size_t column;
};

struct token {
    enum class kind {
        doctype,
        start_tag,
        end_tag,
        comment,
        processing_instruction,
        characters,
        end_of_file
    };

    kind type = kind::end_of_file;

    /**
     * A tag's name, a doctype's, or a processing instruction's target.
     * Empty for a doctype that had none.
     */
    std::string name;

    /**
     * The text of a comment, of a processing instruction, or of characters.
     *
     * Characters can include U+0000. The tokenizer reports it and hands it on,
     * and what becomes of it depends on where in the tree it lands.
     */
    std::string data;

    /** In the order written. Of two with one name, only the first is here. */
    std::vector<attribute> attributes;

    bool self_closing = false;

    // The doctype's, and absent is not the same as empty: which one it was
    // decides whether the page is in quirks mode.
    std::optional<std::string> public_id;
    std::optional<std::string> system_id;
    bool force_quirks = false;
};

/**
 * 13.2.5, the state machine.
 *
 * Ask for tokens with next(). It is a pull rather than a callback because the
 * tree construction stage talks back: it has to put the tokenizer into another
 * state after a `<title>` or a `<script>`, and before the character after that
 * tag is read. So nothing past a tag is looked at until the caller asks for
 * the token after it.
 *
 * On its own it does not know that `<script>` is special, and reads a script
 * as markup. Whoever drives it says so with switch_to().
 */
class tokenizer {
public:
    /** The standard's states, 13.2.5.1 to 13.2.5.84, in order. */
    enum class state {
        data,
        rcdata,
        rawtext,
        script_data,
        plaintext,
        tag_open,
        end_tag_open,
        tag_name,
        rcdata_less_than_sign,
        rcdata_end_tag_open,
        rcdata_end_tag_name,
        rawtext_less_than_sign,
        rawtext_end_tag_open,
        rawtext_end_tag_name,
        script_data_less_than_sign,
        script_data_end_tag_open,
        script_data_end_tag_name,
        script_data_escape_start,
        script_data_escape_start_dash,
        script_data_escaped,
        script_data_escaped_dash,
        script_data_escaped_dash_dash,
        script_data_escaped_less_than_sign,
        script_data_escaped_end_tag_open,
        script_data_escaped_end_tag_name,
        script_data_double_escape_start,
        script_data_double_escaped,
        script_data_double_escaped_dash,
        script_data_double_escaped_dash_dash,
        script_data_double_escaped_less_than_sign,
        script_data_double_escape_end,
        before_attribute_name,
        attribute_name,
        after_attribute_name,
        before_attribute_value,
        attribute_value_double_quoted,
        attribute_value_single_quoted,
        attribute_value_unquoted,
        after_attribute_value_quoted,
        self_closing_start_tag,
        bogus_comment,
        markup_declaration_open,
        comment_start,
        comment_start_dash,
        comment,
        comment_less_than_sign,
        comment_less_than_sign_bang,
        comment_less_than_sign_bang_dash,
        comment_less_than_sign_bang_dash_dash,
        comment_end_dash,
        comment_end,
        comment_end_bang,
        doctype,
        before_doctype_name,
        doctype_name,
        after_doctype_name,
        after_doctype_public_keyword,
        before_doctype_public_identifier,
        doctype_public_identifier_double_quoted,
        doctype_public_identifier_single_quoted,
        after_doctype_public_identifier,
        between_doctype_public_and_system_identifiers,
        after_doctype_system_keyword,
        before_doctype_system_identifier,
        doctype_system_identifier_double_quoted,
        doctype_system_identifier_single_quoted,
        after_doctype_system_identifier,
        bogus_doctype,
        cdata_section,
        cdata_section_bracket,
        cdata_section_end,
        processing_instruction_open,
        processing_instruction_target,
        after_processing_instruction_target,
        processing_instruction_data,
        processing_instruction_questionable,
        character_reference,
        named_character_reference,
        ambiguous_ampersand,
        numeric_character_reference,
        hexadecimal_character_reference_start,
        hexadecimal_character_reference,
        decimal_character_reference,
        numeric_character_reference_end
    };

    typedef std::function<void(const parse_error&)> error_handler;

    /**
     * @param input    the document, in UTF-8
     * @param on_error told of each parse error as it is met. Not kept here:
     *                 a hostile document has one for every byte
     */
    explicit tokenizer(std::string input, error_handler on_error = error_handler());

    /**
     * The next token. The last is always an end_of_file.
     *
     * Characters come in runs, as long as there is nothing else between them,
     * and not one at a time as the standard has it.
     *
     * @return false once the end_of_file has already been given
     */
    bool next(token& t);

    /**
     * Go on in another state: rcdata after `<title>`, script_data after
     * `<script>`, and so on. For the tree construction stage, straight after
     * the start tag that calls for it.
     */
    void switch_to(state s) { m_state = s; }

    /**
     * Whether the adjusted current node is outside the HTML namespace, which
     * is what makes `<![CDATA[` a CDATA section and not a comment.
     */
    void foreign(bool yes) { m_foreign = yes; }

    /**
     * The last start tag emitted: the one whose end tag ends rcdata, rawtext
     * or a script. Kept up as tags go by, and only needs setting when parsing
     * starts inside an element, as it does for a fragment.
     */
    void last_start_tag(const std::string& name) { m_last_start_tag = name; }

private:
    /** Where a character is. */
    struct place {
        std::size_t offset = 0;
        std::size_t line = 1;
        std::size_t column = 1;
    };

    static const char32_t END = 0xFFFFFFFF;

    void step();

    char32_t consume();
    void reconsume(state s) { m_next = m_current; m_state = s; }
    bool ahead(const place& from, std::string_view what, bool any_case) const;
    void take(std::size_t ascii);

    void error(const char* code) { error_at(code, m_current); }
    void error_at(const char* code, const place& p);

    void emit(char32_t c);
    void emit(std::string_view s) { m_characters += s; }
    void emit_current();
    void emit_end();

    void start(token::kind k);
    void start_comment(const std::string& text);
    void start_attribute();
    void leave_attribute_name();
    attribute& current_attribute();

    void text(char32_t c, bool references, state less_than);
    void less_than_sign(char32_t c, state open, state back);
    void end_tag_open(char32_t c, state name, state back);
    void end_tag_name(char32_t c, state back);
    void escaped(char32_t c, int dashes, bool twice);
    void double_escape_edge(char32_t c, state if_script, state otherwise);
    void attribute_value(char32_t c, char32_t quote);
    void abrupt_doctype(const char* code);
    void end_in_doctype();
    void before_identifier(char32_t c, bool is_public, const char* missing_space);
    void identifier(char32_t c, char32_t quote, bool is_public);

    void markup_declaration_open();
    void named_character_reference();
    void numeric_character_reference_end();
    bool in_attribute() const;
    void flush_reference();

    std::string m_input;
    error_handler m_on_error;

    place m_current;                ///< the current input character
    place m_next;                   ///< the next one
    std::size_t m_checked = 0;      ///< the stream's own errors, told up to here

    state m_state = state::data;
    state m_return = state::data;
    bool m_foreign = false;
    bool m_finished = false;

    token m_token;                  ///< being built
    attribute m_discarded;          ///< a duplicate, which still has a value to read
    bool m_discarding = false;
    std::set<std::string> m_names;  ///< a tag's attributes, once there are many

    std::string m_buffer;           ///< the standard's temporary buffer
    char32_t m_code = 0;
    std::string m_last_start_tag;

    std::string m_characters;       ///< a run not handed over yet
    std::vector<token> m_ready;     ///< at most two: a run, and what ended it
    std::size_t m_given = 0;
};

}
}
}

#endif // JLIB_UTIL_HTML_HH
