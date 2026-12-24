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

// Tree construction: 13.2.6 of the HTML standard, with the parse state of
// 13.2.4 that it works on, and fragments, 13.4. html.hh says what is left out.
//
// The insertion modes are functions with the standard's names, in its order,
// and each reads top to bottom as the standard's list does. Where the standard
// says "parse error" and nothing else, there is nothing here to see.

#include <jlib/util/html.hh>

#include <algorithm>
#include <initializer_list>
#include <iterator>
#include <unordered_map>
#include <unordered_set>

namespace jlib {
namespace util {
namespace html {

const std::string* node::get(std::string_view n) const {
    for(const attribute& a : attributes)
        if(a.name == n && a.space.empty()) return &a.value;

    return nullptr;
}

const node* node::after(const node* top) const {
    return first ? first : past(top);
}

const node* node::past(const node* top) const {
    for(const node* n = this; n && n != top; n = n->parent)
        if(n->next) return n->next;

    return nullptr;
}

document::document() { create(node::kind::document); }

node& document::create(node::kind k) {
    m_nodes.emplace_back();
    m_nodes.back().type = k;

    return m_nodes.back();
}

namespace {

typedef token::kind kind;
typedef std::initializer_list<std::string_view> names;

/**
 * How deep the stack of open elements goes. Chrome's number.
 *
 * It is a limit on time as much as on depth: half the rules below begin by
 * looking down the stack, and a page of nothing but `<div>` would otherwise
 * take the square of its length.
 */
const std::size_t DEEPEST = 512;

/** And how many formatting elements are remembered, for the same reason. */
const std::size_t MOST_FORMATTING = 512;

/** How many attributes a second `<html>` or `<body>` may bring the total to. */
const std::size_t MOST_MERGED = 512;

/**
 * What a copy of a formatting element is counted as, beside its attributes;
 * and how much of that a page may have, for its own size and at the least.
 */
const std::size_t COPY = 256;
const std::size_t COPIES_FLOOR = 4 << 20;
const std::size_t COPIES_FACTOR = 16;

bool one_of(std::string_view s, names all) {
    return std::find(all.begin(), all.end(), s) != all.end();
}

bool is_space(char c) { return c == ' ' || c == '\n' || c == '\t' || c == '\f'; }

std::string lower(std::string s) {
    for(char& c : s) if(c >= 'A' && c <= 'Z') c = char(c + 0x20);

    return s;
}

const std::string* attribute_of(const token& t, std::string_view name) {
    for(const attribute& a : t.attributes) if(a.name == name) return &a.value;

    return nullptr;
}

bool is_hidden_input(const token& t) {
    const std::string* const type = attribute_of(t, "type");

    return type && lower(*type) == "hidden";
}

/** 13.2.4.2, the special category. */
bool special(const node* n) {
    static const std::unordered_set<std::string_view> HTML = {
        "address", "applet", "area", "article", "aside", "base", "basefont",
        "bgsound", "blockquote", "body", "br", "button", "caption", "center",
        "col", "colgroup", "dd", "details", "dir", "div", "dl", "dt", "embed",
        "fieldset", "figcaption", "figure", "footer", "form", "frame",
        "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header",
        "hgroup", "hr", "html", "iframe", "img", "input", "keygen", "li",
        "link", "listing", "main", "marquee", "menu", "meta", "nav", "noembed",
        "noframes", "noscript", "object", "ol", "p", "param", "plaintext",
        "pre", "script", "search", "section", "select", "source", "style",
        "summary", "table", "tbody", "td", "template", "textarea", "tfoot",
        "th", "thead", "title", "tr", "track", "ul", "wbr", "xmp"
    };

    switch(n->in) {
    case space::html: return HTML.count(n->name) > 0;
    case space::math: return one_of(n->name, { "mi", "mo", "mn", "ms", "mtext", "annotation-xml" });
    case space::svg:  return one_of(n->name, { "foreignObject", "desc", "title" });
    }

    return false;
}

bool is_heading(std::string_view s) {
    return s.size() == 2 && s[0] == 'h' && s[1] >= '1' && s[1] <= '6';
}

/** The formatting category. */
bool is_formatting(std::string_view s) {
    return one_of(s, { "a", "b", "big", "code", "em", "font", "i", "nobr", "s",
                       "small", "strike", "strong", "tt", "u" });
}

bool math_text_integration_point(const node* n) {
    return n->in == space::math && one_of(n->name, { "mi", "mo", "mn", "ms", "mtext" });
}

bool html_integration_point(const node* n) {
    if(n->in == space::svg) return one_of(n->name, { "foreignObject", "desc", "title" });

    if(n->in != space::math || n->name != "annotation-xml") return false;

    const std::string* const e = n->get("encoding");

    return e && one_of(lower(*e), { "text/html", "application/xhtml+xml" });
}

typedef std::unordered_map<std::string_view, const char*> renames;

/** 13.2.6.1, "adjust SVG attributes". */
const renames& svg_attributes() {
    static const renames ALL = {
        { "attributename", "attributeName" }, { "attributetype", "attributeType" },
        { "basefrequency", "baseFrequency" }, { "baseprofile", "baseProfile" },
        { "calcmode", "calcMode" }, { "clippathunits", "clipPathUnits" },
        { "diffuseconstant", "diffuseConstant" }, { "edgemode", "edgeMode" },
        { "filterunits", "filterUnits" }, { "glyphref", "glyphRef" },
        { "gradienttransform", "gradientTransform" }, { "gradientunits", "gradientUnits" },
        { "kernelmatrix", "kernelMatrix" }, { "kernelunitlength", "kernelUnitLength" },
        { "keypoints", "keyPoints" }, { "keysplines", "keySplines" },
        { "keytimes", "keyTimes" }, { "lengthadjust", "lengthAdjust" },
        { "limitingconeangle", "limitingConeAngle" }, { "markerheight", "markerHeight" },
        { "markerunits", "markerUnits" }, { "markerwidth", "markerWidth" },
        { "maskcontentunits", "maskContentUnits" }, { "maskunits", "maskUnits" },
        { "numoctaves", "numOctaves" }, { "pathlength", "pathLength" },
        { "patterncontentunits", "patternContentUnits" },
        { "patterntransform", "patternTransform" }, { "patternunits", "patternUnits" },
        { "pointsatx", "pointsAtX" }, { "pointsaty", "pointsAtY" },
        { "pointsatz", "pointsAtZ" }, { "preservealpha", "preserveAlpha" },
        { "preserveaspectratio", "preserveAspectRatio" },
        { "primitiveunits", "primitiveUnits" }, { "refx", "refX" }, { "refy", "refY" },
        { "repeatcount", "repeatCount" }, { "repeatdur", "repeatDur" },
        { "requiredextensions", "requiredExtensions" },
        { "requiredfeatures", "requiredFeatures" },
        { "specularconstant", "specularConstant" },
        { "specularexponent", "specularExponent" }, { "spreadmethod", "spreadMethod" },
        { "startoffset", "startOffset" }, { "stddeviation", "stdDeviation" },
        { "stitchtiles", "stitchTiles" }, { "surfacescale", "surfaceScale" },
        { "systemlanguage", "systemLanguage" }, { "tablevalues", "tableValues" },
        { "targetx", "targetX" }, { "targety", "targetY" }, { "textlength", "textLength" },
        { "viewbox", "viewBox" }, { "viewtarget", "viewTarget" },
        { "xchannelselector", "xChannelSelector" },
        { "ychannelselector", "yChannelSelector" }, { "zoomandpan", "zoomAndPan" }
    };

    return ALL;
}

/** 13.2.6.5, the element names svg spells with capitals. */
const renames& svg_elements() {
    static const renames ALL = {
        { "altglyph", "altGlyph" }, { "altglyphdef", "altGlyphDef" },
        { "altglyphitem", "altGlyphItem" }, { "animatecolor", "animateColor" },
        { "animatemotion", "animateMotion" }, { "animatetransform", "animateTransform" },
        { "clippath", "clipPath" }, { "feblend", "feBlend" },
        { "fecolormatrix", "feColorMatrix" },
        { "fecomponenttransfer", "feComponentTransfer" },
        { "fecomposite", "feComposite" }, { "feconvolvematrix", "feConvolveMatrix" },
        { "fediffuselighting", "feDiffuseLighting" },
        { "fedisplacementmap", "feDisplacementMap" },
        { "fedistantlight", "feDistantLight" }, { "fedropshadow", "feDropShadow" },
        { "feflood", "feFlood" }, { "fefunca", "feFuncA" }, { "fefuncb", "feFuncB" },
        { "fefuncg", "feFuncG" }, { "fefuncr", "feFuncR" },
        { "fegaussianblur", "feGaussianBlur" }, { "feimage", "feImage" },
        { "femerge", "feMerge" }, { "femergenode", "feMergeNode" },
        { "femorphology", "feMorphology" }, { "feoffset", "feOffset" },
        { "fepointlight", "fePointLight" }, { "fespecularlighting", "feSpecularLighting" },
        { "fespotlight", "feSpotLight" }, { "fetile", "feTile" },
        { "feturbulence", "feTurbulence" }, { "foreignobject", "foreignObject" },
        { "glyphref", "glyphRef" }, { "lineargradient", "linearGradient" },
        { "radialgradient", "radialGradient" }, { "textpath", "textPath" }
    };

    return ALL;
}

/** 13.2.6.4.1: which browsers a doctype thinks it is talking to. */
document::quirks quirks_of(const token& t) {
    const std::string pub = lower(t.public_id.value_or(""));
    const std::string sys = lower(t.system_id.value_or(""));

    const auto begins = [&pub](names all) {
        return std::any_of(all.begin(), all.end(), [&pub](std::string_view s) {
            return pub.compare(0, s.size(), s) == 0;
        });
    };

    // In lower case here, being compared "in an ASCII case-insensitive manner".
    if(t.force_quirks || t.name != "html" ||
       one_of(pub, { "-//w3o//dtd w3 html strict 3.0//en//",
                     "-/w3c/dtd html 4.0 transitional/en", "html" }) ||
       sys == "http://www.ibm.com/data/dtd/v11/ibmxhtml1-transitional.dtd" ||
       begins({
           "+//silmaril//dtd html pro v0r11 19970101//",
           "-//as//dtd html 3.0 aswedit + extensions//",
           "-//advasoft ltd//dtd html 3.0 aswedit + extensions//",
           "-//ietf//dtd html 2.0 level 1//",
           "-//ietf//dtd html 2.0 level 2//",
           "-//ietf//dtd html 2.0 strict level 1//",
           "-//ietf//dtd html 2.0 strict level 2//",
           "-//ietf//dtd html 2.0 strict//",
           "-//ietf//dtd html 2.0//",
           "-//ietf//dtd html 2.1e//",
           "-//ietf//dtd html 3.0//",
           "-//ietf//dtd html 3.2 final//",
           "-//ietf//dtd html 3.2//",
           "-//ietf//dtd html 3//",
           "-//ietf//dtd html level 0//",
           "-//ietf//dtd html level 1//",
           "-//ietf//dtd html level 2//",
           "-//ietf//dtd html level 3//",
           "-//ietf//dtd html strict level 0//",
           "-//ietf//dtd html strict level 1//",
           "-//ietf//dtd html strict level 2//",
           "-//ietf//dtd html strict level 3//",
           "-//ietf//dtd html strict//",
           "-//ietf//dtd html//",
           "-//metrius//dtd metrius presentational//",
           "-//microsoft//dtd internet explorer 2.0 html strict//",
           "-//microsoft//dtd internet explorer 2.0 html//",
           "-//microsoft//dtd internet explorer 2.0 tables//",
           "-//microsoft//dtd internet explorer 3.0 html strict//",
           "-//microsoft//dtd internet explorer 3.0 html//",
           "-//microsoft//dtd internet explorer 3.0 tables//",
           "-//netscape comm. corp.//dtd html//",
           "-//netscape comm. corp.//dtd strict html//",
           "-//o'reilly and associates//dtd html 2.0//",
           "-//o'reilly and associates//dtd html extended 1.0//",
           "-//o'reilly and associates//dtd html extended relaxed 1.0//",
           "-//sq//dtd html 2.0 hotmetal + extensions//",
           "-//softquad software//dtd hotmetal pro 6.0::19990601::extensions to html 4.0//",
           "-//softquad//dtd hotmetal pro 4.0::19971010::extensions to html 4.0//",
           "-//spyglass//dtd html 2.0 extended//",
           "-//sun microsystems corp.//dtd hotjava html//",
           "-//sun microsystems corp.//dtd hotjava strict html//",
           "-//w3c//dtd html 3 1995-03-24//",
           "-//w3c//dtd html 3.2 draft//",
           "-//w3c//dtd html 3.2 final//",
           "-//w3c//dtd html 3.2//",
           "-//w3c//dtd html 3.2s draft//",
           "-//w3c//dtd html 4.0 frameset//",
           "-//w3c//dtd html 4.0 transitional//",
           "-//w3c//dtd html experimental 19960712//",
           "-//w3c//dtd html experimental 970421//",
           "-//w3c//dtd w3 html//",
           "-//w3o//dtd w3 html 3.0//",
           "-//webtechs//dtd mozilla html 2.0//",
           "-//webtechs//dtd mozilla html//" }))
        return document::quirks::full;

    const bool html401 = begins({ "-//w3c//dtd html 4.01 frameset//",
                                  "-//w3c//dtd html 4.01 transitional//" });

    if(html401) return sys.empty() ? document::quirks::full : document::quirks::limited;

    if(begins({ "-//w3c//dtd xhtml 1.0 frameset//", "-//w3c//dtd xhtml 1.0 transitional//" }))
        return document::quirks::limited;

    return document::quirks::none;
}

/** A start tag nobody wrote. */
token start_tag(const std::string& name) {
    token t;

    t.type = kind::start_tag;
    t.name = name;

    return t;
}

// ---------------------------------------------------------------------------

class builder {
public:
    builder(std::string input, const options& o)
        : m_copies(COPIES_FLOOR + COPIES_FACTOR * input.size()),
          m_scripting(o.scripting),
          m_tokenizer(std::move(input), o.on_error)
    {}

    document page() {
        run();

        return std::move(m_page);
    }

    document fragment(const node& context, document::quirks q);

private:
    /** 13.2.4.1. */
    enum class mode {
        initial, before_html, before_head, in_head, in_head_noscript, after_head,
        in_body, text, in_table, in_table_text, in_caption, in_column_group,
        in_table_body, in_row, in_cell, in_template, after_body, in_frameset,
        after_frameset, after_after_body, after_after_frameset
    };

    enum class scope { ordinary, list_item, button, table };

    /** The standard's insertion location. */
    struct place {
        node* parent;
        node* before;       ///< null for at the end
    };

    void run();
    void dispatch(token& t);
    void rules(mode m, token& t);

    void initial(token& t);
    void before_html(token& t);
    void before_head(token& t);
    void in_head(token& t);
    void in_head_noscript(token& t);
    void after_head(token& t);
    void in_body(token& t);
    void in_body_start(token& t);
    void in_body_end(token& t);
    void in_body_end_any(const token& t);
    void text(token& t);
    void in_table(token& t);
    void in_table_text(token& t);
    void in_caption(token& t);
    void in_column_group(token& t);
    void in_table_body(token& t);
    void in_row(token& t);
    void in_cell(token& t);
    void in_template(token& t);
    void after_body(token& t);
    void in_frameset(token& t);
    void after_frameset(token& t);
    void after_after_body(token& t);
    void after_after_frameset(token& t);
    void foreign(token& t);
    void foreign_end(token& t);

    // The stack of open elements.
    node* current() const { return m_open.back(); }
    const node* adjusted_current() const;
    bool current_is(names n) const;
    void pop();
    void pop_until(names n);
    void pop_until(const node* n);
    void clear_back_to(names n);
    bool in_scope(names n, scope s = scope::ordinary) const;
    bool in_scope(const node* n) const;
    bool is_open(const node* n) const;
    bool open_template() const;
    void implied_end_tags(std::string_view except = "");
    void all_implied_end_tags();
    void close_p();
    void close_p_in_button_scope() { if(in_scope({ "p" }, scope::button)) close_p(); }
    void close_cell();

    // The list of active formatting elements; a null is a marker.
    void remember(node* n);
    void reconstruct();
    void clear_to_marker();
    void adoption(const token& t);
    node* copy_of(const node* n);

    // Making nodes, and putting them somewhere.
    node* element(const token& t, space in);
    node* insert(const token& t, space in = space::html);
    void insert_and_pop(const token& t) { insert(t); pop(); }
    void insert_text(std::string_view s);
    void insert_remark(const token& t);
    void insert_remark(const token& t, node* parent);
    place where(node* override = nullptr);
    void put(node* n, const place& p);
    void take_out(node* n);

    void only_text(const token& t, tokenizer::state s);
    void adjust(token& t, space in);
    void merge(const token& t, node* into);
    void reset_mode();
    void template_mode(mode m, token& t);
    bool in_template_contents() const;

    document m_page;

    std::size_t m_copies;       ///< bytes of copied formatting still allowed
    const bool m_scripting;
    tokenizer m_tokenizer;

    mode m_mode = mode::initial;
    mode m_original = mode::initial;
    std::vector<mode> m_template_modes;

    std::vector<node*> m_open;
    std::vector<node*> m_formatting;

    node* m_head = nullptr;
    const node* m_form = nullptr;
    const node* m_context = nullptr;    ///< the fragment's

    std::string m_table_text;           ///< the pending table characters
    bool m_foster = false;
    bool m_frameset_ok = true;
    bool m_skip_newline = false;        ///< just after `<pre>` or `<textarea>`
};

// ---------------------------------------------------------------------------
// The dispatcher

void builder::run() {
    token t;

    for(;;) {
        // Not the same question as which rules to use, below: an integration
        // point is outside html, and CDATA in one is CDATA.
        m_tokenizer.foreign(!m_open.empty() && adjusted_current()->in != space::html);

        if(!m_tokenizer.next(t)) return;

        const bool skip = m_skip_newline;

        m_skip_newline = false;

        if(t.type != kind::characters) {
            dispatch(t);
            continue;
        }

        // The standard has characters arrive one at a time. What the rules
        // tell apart is U+0000, white space and everything else, so they
        // arrive here in runs of one of those; and in runs of the last two
        // together where even they are treated alike.
        const std::string all = std::move(t.data);

        std::size_t at = skip && !all.empty() && all[0] == '\n' ? 1 : 0;

        while(at < all.size()) {
            const bool mixed =
                m_mode == mode::in_body || m_mode == mode::text ||
                m_mode == mode::in_caption || m_mode == mode::in_cell ||
                m_mode == mode::in_template || m_mode == mode::in_table_text;

            const auto sort = [mixed](char c) {
                return c == '\0' ? 0 : mixed || !is_space(c) ? 1 : 2;
            };

            std::size_t end = at + 1;

            while(end < all.size() && sort(all[end]) == sort(all[at])) end++;

            token run;

            run.type = kind::characters;
            run.data = all.substr(at, end - at);
            at = end;

            dispatch(run);
        }
    }
}

bool all_space(const token& t) {
    return t.type == kind::characters &&
        std::all_of(t.data.begin(), t.data.end(), is_space);
}

bool is_null(const token& t) {
    return t.type == kind::characters && t.data[0] == '\0';
}

bool is_remark(const token& t) {
    return t.type == kind::comment || t.type == kind::processing_instruction;
}

bool starts(const token& t, names n) { return t.type == kind::start_tag && one_of(t.name, n); }
bool ends(const token& t, names n)   { return t.type == kind::end_tag && one_of(t.name, n); }

const node* builder::adjusted_current() const {
    return m_context && m_open.size() == 1 ? m_context : current();
}

/** 13.2.6, the tree construction dispatcher. "Reprocess the token" is this. */
void builder::dispatch(token& t) {
    const node* const n = m_open.empty() ? nullptr : adjusted_current();

    const bool start = t.type == kind::start_tag;
    const bool chars = t.type == kind::characters;

    if(!n || n->in == space::html || t.type == kind::end_of_file ||
       (math_text_integration_point(n) &&
        (chars || (start && !one_of(t.name, { "mglyph", "malignmark" })))) ||
       (n->in == space::math && n->name == "annotation-xml" && starts(t, { "svg" })) ||
       (html_integration_point(n) && (chars || start)))
        rules(m_mode, t);
    else
        foreign(t);
}

/** "Using the rules for the m insertion mode", without going into it. */
void builder::rules(mode m, token& t) {
    switch(m) {
    case mode::initial:              return initial(t);
    case mode::before_html:          return before_html(t);
    case mode::before_head:          return before_head(t);
    case mode::in_head:              return in_head(t);
    case mode::in_head_noscript:     return in_head_noscript(t);
    case mode::after_head:           return after_head(t);
    case mode::in_body:              return in_body(t);
    case mode::text:                 return text(t);
    case mode::in_table:             return in_table(t);
    case mode::in_table_text:        return in_table_text(t);
    case mode::in_caption:           return in_caption(t);
    case mode::in_column_group:      return in_column_group(t);
    case mode::in_table_body:        return in_table_body(t);
    case mode::in_row:               return in_row(t);
    case mode::in_cell:              return in_cell(t);
    case mode::in_template:          return in_template(t);
    case mode::after_body:           return after_body(t);
    case mode::in_frameset:          return in_frameset(t);
    case mode::after_frameset:       return after_frameset(t);
    case mode::after_after_body:     return after_after_body(t);
    case mode::after_after_frameset: return after_after_frameset(t);
    }
}

// ---------------------------------------------------------------------------
// 13.2.4.2, the stack of open elements

bool builder::current_is(names n) const {
    return current()->in == space::html && one_of(current()->name, n);
}

/** The html element at the bottom stays, as the standard says it does. */
void builder::pop() {
    if(m_open.size() > 1) m_open.pop_back();
}

/**
 * "Until a ... element has been popped."
 *
 * jlib: which the standard says only where there is one. Here it may have been
 * closed already, to keep to DEEPEST, and then there is nothing to do: going
 * on to the bottom would close the page.
 */
void builder::pop_until(names n) {
    for(std::size_t i = m_open.size(); i-- > 1; ) {
        if(m_open[i]->in == space::html && one_of(m_open[i]->name, n)) {
            m_open.resize(i);
            return;
        }
    }
}

void builder::pop_until(const node* n) {
    for(std::size_t i = m_open.size(); i-- > 1; ) {
        if(m_open[i] == n) {
            m_open.resize(i);
            return;
        }
    }
}

/** "Clear the stack back to a ... context." */
void builder::clear_back_to(names n) {
    while(m_open.size() > 1 && !current_is(n) && !current_is({ "template", "html" })) pop();
}

/** Whether `n` stops a search for something in scope. */
bool boundary(const node* n, bool table, bool list_item, bool button) {
    if(table) return n->in == space::html && one_of(n->name, { "html", "table", "template" });

    switch(n->in) {
    case space::html:
        return one_of(n->name, { "applet", "caption", "html", "table", "td", "th",
                                 "marquee", "object", "select", "template" }) ||
            (list_item && one_of(n->name, { "ol", "ul" })) ||
            (button && n->name == "button");
    case space::math:
    case space::svg:
        // The same as are special.
        return special(n);
    }

    return false;
}

bool builder::in_scope(names n, scope s) const {
    for(auto i = m_open.rbegin(); i != m_open.rend(); ++i) {
        if((*i)->in == space::html && one_of((*i)->name, n)) return true;

        if(boundary(*i, s == scope::table, s == scope::list_item, s == scope::button))
            return false;
    }

    return false;
}

bool builder::in_scope(const node* n) const {
    for(auto i = m_open.rbegin(); i != m_open.rend(); ++i) {
        if(*i == n) return true;
        if(boundary(*i, false, false, false)) return false;
    }

    return false;
}

bool builder::is_open(const node* n) const {
    return std::find(m_open.rbegin(), m_open.rend(), n) != m_open.rend();
}

bool builder::open_template() const {
    return std::any_of(m_open.begin(), m_open.end(),
                       [](const node* n) { return n->is("template"); });
}

/** 13.2.4.4, "parsing template contents". */
bool builder::in_template_contents() const {
    return open_template() || (m_context && m_context->is("template"));
}

/** 13.2.6.3. */
void builder::implied_end_tags(std::string_view except) {
    while(current_is({ "dd", "dt", "li", "optgroup", "option", "p", "rb", "rp", "rt", "rtc" }) &&
          current()->name != except)
        pop();
}

void builder::all_implied_end_tags() {
    while(current_is({ "caption", "colgroup", "dd", "dt", "li", "optgroup", "option", "p",
                       "rb", "rp", "rt", "rtc", "tbody", "td", "tfoot", "th", "thead", "tr" }))
        pop();
}

void builder::close_p() {
    implied_end_tags("p");
    pop_until({ "p" });
}

/** 13.2.4.1, "reset the insertion mode appropriately". */
void builder::reset_mode() {
    for(std::size_t i = m_open.size(); i-- > 0; ) {
        const bool last = i == 0;
        const node* const n = last && m_context ? m_context : m_open[i];

        if(n->in == space::html) {
            if(one_of(n->name, { "td", "th" }) && !last) { m_mode = mode::in_cell; return; }
            if(n->name == "tr") { m_mode = mode::in_row; return; }
            if(one_of(n->name, { "tbody", "thead", "tfoot" })) { m_mode = mode::in_table_body; return; }
            if(n->name == "caption") { m_mode = mode::in_caption; return; }
            if(n->name == "colgroup") { m_mode = mode::in_column_group; return; }
            if(n->name == "table") { m_mode = mode::in_table; return; }

            if(n->name == "template") {
                m_mode = m_template_modes.empty() ? mode::in_body : m_template_modes.back();
                return;
            }

            if(n->name == "head" && !last) { m_mode = mode::in_head; return; }
            if(n->name == "body") { m_mode = mode::in_body; return; }
            if(n->name == "frameset") { m_mode = mode::in_frameset; return; }

            if(n->name == "html") {
                m_mode = m_head ? mode::after_head : mode::before_head;
                return;
            }
        }
    }

    m_mode = mode::in_body;
}

// ---------------------------------------------------------------------------
// 13.2.4.3, the list of active formatting elements

/**
 * "Push onto the list." With the Noah's Ark clause: three of a kind since the
 * last marker, and no more.
 */
void builder::remember(node* n) {
    const auto same = [](const node* a, const node* b) {
        if(a->name != b->name || a->attributes.size() != b->attributes.size()) return false;

        // "The order of the attributes does not matter."
        return std::all_of(a->attributes.begin(), a->attributes.end(), [b](const attribute& x) {
            const std::string* const y = b->get(x.name);

            return y && *y == x.value;
        });
    };

    std::size_t alike = 0;
    std::size_t earliest = 0;
    std::size_t i = m_formatting.size();

    for(; i > 0 && m_formatting[i - 1]; i--) {
        if(same(m_formatting[i - 1], n)) {
            alike++;
            earliest = i - 1;
        }
    }

    // jlib: and only so many in all, since every one of them is looked at here.
    if(alike >= 3)
        m_formatting.erase(m_formatting.begin() + earliest);
    else if(m_formatting.size() - i >= MOST_FORMATTING)
        m_formatting.erase(m_formatting.begin() + i);

    m_formatting.push_back(n);
}

/** Another of a formatting element, "for the token for which it was created". */
node* builder::copy_of(const node* n) {
    node& c = m_page.create(node::kind::element);

    c.name = n->name;
    c.attributes = n->attributes;

    std::size_t cost = COPY;

    for(const attribute& a : c.attributes) cost += a.name.size() + a.value.size();

    m_copies -= std::min(m_copies, cost);

    return &c;
}

/** What makes the text after `<p><b>one</p>two` bold as well. */
void builder::reconstruct() {
    if(m_formatting.empty()) return;

    // jlib: a page that has had more than its share of copies gets no more. A
    // thousand `<b id=1><b id=2>...` and a thousand `<p>x` are a few kilobytes,
    // and a million elements.
    if(m_copies == 0) {
        clear_to_marker();
        return;
    }

    std::size_t i = m_formatting.size();

    while(i > 0 && m_formatting[i - 1] && !is_open(m_formatting[i - 1])) i--;

    for(; i < m_formatting.size() && m_copies > 0; i++) {
        node* const n = copy_of(m_formatting[i]);

        put(n, where());

        if(m_open.size() >= DEEPEST) pop();

        m_open.push_back(n);
        m_formatting[i] = n;
    }
}

void builder::clear_to_marker() {
    while(!m_formatting.empty()) {
        const bool marker = !m_formatting.back();

        m_formatting.pop_back();

        if(marker) return;
    }
}

/**
 * 13.2.6.4.7, the adoption agency algorithm: what `<b><p>x</b>y</p>` means.
 *
 * The step numbers are not here because the standard no longer gives any. Its
 * names for things are.
 */
void builder::adoption(const token& t) {
    const auto listed = [this](const node* n) {
        return std::size_t(std::find(m_formatting.begin(), m_formatting.end(), n) -
                           m_formatting.begin());
    };

    const std::string& subject = t.name;

    if(current()->is(subject) && listed(current()) == m_formatting.size()) {
        pop();
        return;
    }

    for(int outer = 0; outer < 8; outer++) {
        std::size_t at = m_formatting.size();

        while(at > 0 && m_formatting[at - 1] && m_formatting[at - 1]->name != subject) at--;

        node* const formatting = at > 0 ? m_formatting[at - 1] : nullptr;

        if(!formatting) {
            in_body_end_any(t);
            return;
        }

        at--;

        const std::size_t stacked = std::size_t(
            std::find(m_open.begin(), m_open.end(), formatting) - m_open.begin());

        if(stacked == m_open.size()) {
            m_formatting.erase(m_formatting.begin() + at);
            return;
        }

        if(!in_scope(formatting)) return;

        std::size_t block = stacked + 1;

        while(block < m_open.size() && !special(m_open[block])) block++;

        // jlib: the second half of this, for a page out of copies, closes the
        // element as if there were nothing in the way.
        if(block == m_open.size() || m_copies == 0) {
            pop_until(formatting);
            m_formatting.erase(m_formatting.begin() + at);
            return;
        }

        node* const furthest = m_open[block];
        node* const ancestor = m_open[stacked - 1];
        node* last = furthest;

        std::size_t bookmark = at;
        std::size_t i = block;

        for(int inner = 1; ; inner++) {
            node* n = m_open[--i];

            if(n == formatting) break;

            std::size_t entry = listed(n);

            if(inner > 3 && entry < m_formatting.size()) {
                m_formatting.erase(m_formatting.begin() + entry);
                if(entry < bookmark) bookmark--;
                entry = m_formatting.size();
            }

            if(entry == m_formatting.size()) {
                m_open.erase(m_open.begin() + i);
                continue;
            }

            n = copy_of(n);
            m_formatting[entry] = n;
            m_open[i] = n;

            if(last == furthest) bookmark = entry + 1;

            take_out(last);
            put(last, { n, nullptr });
            last = n;
        }

        take_out(last);
        put(last, where(ancestor));

        node* const fresh = copy_of(formatting);

        while(node* const child = furthest->first) {
            take_out(child);
            put(child, { fresh, nullptr });
        }

        put(fresh, { furthest, nullptr });

        const std::size_t old = listed(formatting);

        m_formatting.erase(m_formatting.begin() + old);
        if(old < bookmark) bookmark--;
        m_formatting.insert(m_formatting.begin() + bookmark, fresh);

        m_open.erase(std::find(m_open.begin(), m_open.end(), formatting));
        m_open.insert(std::find(m_open.begin(), m_open.end(), furthest) + 1, fresh);
    }
}

// ---------------------------------------------------------------------------
// 13.2.6.1, creating and inserting nodes

void builder::take_out(node* n) {
    if(!n->parent) return;

    (n->previous ? n->previous->next : n->parent->first) = n->next;
    (n->next ? n->next->previous : n->parent->last) = n->previous;

    n->parent = n->previous = n->next = nullptr;
}

void builder::put(node* n, const place& p) {
    n->parent = p.parent;
    n->next = p.before;
    n->previous = p.before ? p.before->previous : p.parent->last;

    (n->previous ? n->previous->next : p.parent->first) = n;
    (n->next ? n->next->previous : p.parent->last) = n;
}

/** "The appropriate place for inserting a node", foster parents and all. */
builder::place builder::where(node* override) {
    place p = { override ? override : current(), nullptr };

    if(m_foster && p.parent->in == space::html &&
       one_of(p.parent->name, { "table", "tbody", "tfoot", "thead", "tr" })) {
        std::size_t i = m_open.size();

        while(i > 0 && !m_open[i - 1]->is("table") && !m_open[i - 1]->is("template")) i--;

        if(i == 0) return { m_open[0], nullptr };

        node* const n = m_open[--i];

        if(n->is("template")) p = { n, nullptr };
        else if(n->parent)    p = { n->parent, n };
        else                  p = { m_open[i - 1], nullptr };
    }

    if(p.parent->is("template") && !p.before) p.parent = p.parent->content;

    return p;
}

node* builder::element(const token& t, space in) {
    node& n = m_page.create(node::kind::element);

    n.in = in;
    n.name = t.name;
    n.attributes = t.attributes;

    if(n.is("template")) n.content = &m_page.create(node::kind::contents);

    // "Then associate": the last step of making an element for a token.
    if(m_form && in == space::html && one_of(n.name, { "input", "select", "textarea", "button" }) &&
       !in_template_contents())
        m_page.form_of(&n, m_form);

    return &n;
}

/** "Insert an HTML element", or a foreign one. */
node* builder::insert(const token& t, space in) {
    // jlib: at the deepest there is, the one that would have been the parent
    // is closed, and this goes beside it.
    if(m_open.size() >= DEEPEST) pop();

    node* const n = element(t, in);

    put(n, where());
    m_open.push_back(n);

    return n;
}

void builder::insert_text(std::string_view s) {
    if(s.empty()) return;

    const place p = where();

    if(p.parent->type == node::kind::document) return;

    node* const before = p.before ? p.before->previous : p.parent->last;

    if(before && before->type == node::kind::text) {
        before->data += s;
        return;
    }

    node& n = m_page.create(node::kind::text);

    n.data = s;
    put(&n, p);
}

/** A comment or a processing instruction. */
void builder::insert_remark(const token& t) {
    const place p = where();

    node& n = m_page.create(t.type == kind::comment ? node::kind::comment
                                                    : node::kind::processing_instruction);

    n.name = t.name;
    n.data = t.data;
    put(&n, p);
}

void builder::insert_remark(const token& t, node* parent) {
    node& n = m_page.create(t.type == kind::comment ? node::kind::comment
                                                    : node::kind::processing_instruction);

    n.name = t.name;
    n.data = t.data;
    put(&n, { parent, nullptr });
}

/** 13.2.6.2, the generic raw text and RCDATA element parsing algorithms. */
void builder::only_text(const token& t, tokenizer::state s) {
    insert(t);
    m_tokenizer.switch_to(s);
    m_original = m_mode;
    m_mode = mode::text;
}

/** "Adjust MathML attributes", "SVG attributes" and "foreign attributes". */
void builder::adjust(token& t, space in) {
    for(attribute& a : t.attributes) {
        if(in == space::math && a.name == "definitionurl") a.name = "definitionURL";

        if(in == space::svg) {
            const auto i = svg_attributes().find(a.name);
            if(i != svg_attributes().end()) a.name = i->second;
        }

        if(one_of(a.name, { "xlink:actuate", "xlink:arcrole", "xlink:href", "xlink:role",
                            "xlink:show", "xlink:title", "xlink:type", "xml:lang",
                            "xml:space", "xmlns:xlink" })) {
            const std::size_t colon = a.name.find(':');

            a.space = a.name.substr(0, colon);
            a.name.erase(0, colon + 1);
        }
        else if(a.name == "xmlns") {
            a.space = "xmlns";
        }
    }
}

/** A second `<html>` or `<body>`: what it says that the first did not. */
void builder::merge(const token& t, node* into) {
    for(const attribute& a : t.attributes) {
        if(into->attributes.size() >= MOST_MERGED) return;
        if(!into->get(a.name)) into->attributes.push_back(a);
    }
}

// ---------------------------------------------------------------------------
// 13.2.6.4, the insertion modes

void builder::initial(token& t) {
    if(all_space(t)) return;

    if(is_remark(t)) return insert_remark(t, &m_page.root());

    m_mode = mode::before_html;

    if(t.type == kind::doctype) {
        node& n = m_page.create(node::kind::doctype);

        n.name = t.name;
        n.public_id = t.public_id.value_or("");
        n.system_id = t.system_id.value_or("");
        put(&n, { &m_page.root(), nullptr });

        m_page.mode(quirks_of(t));
        return;
    }

    m_page.mode(document::quirks::full);
    dispatch(t);
}

void builder::before_html(token& t) {
    if(t.type == kind::doctype || all_space(t)) return;
    if(is_remark(t)) return insert_remark(t, &m_page.root());
    if(t.type == kind::end_tag && !one_of(t.name, { "head", "body", "html", "br" })) return;

    const bool html = starts(t, { "html" });

    node* const n = element(html ? t : start_tag("html"), space::html);

    put(n, { &m_page.root(), nullptr });
    m_open.push_back(n);
    m_mode = mode::before_head;

    if(!html) dispatch(t);
}

void builder::before_head(token& t) {
    if(all_space(t) || t.type == kind::doctype) return;
    if(is_remark(t)) return insert_remark(t);
    if(starts(t, { "html" })) return in_body(t);
    if(t.type == kind::end_tag && !one_of(t.name, { "head", "body", "html", "br" })) return;

    const bool head = starts(t, { "head" });

    m_head = insert(head ? t : start_tag("head"));
    m_mode = mode::in_head;

    if(!head) dispatch(t);
}

void builder::in_head(token& t) {
    if(all_space(t)) return insert_text(t.data);
    if(is_remark(t)) return insert_remark(t);
    if(t.type == kind::doctype) return;

    if(t.type == kind::start_tag) {
        if(t.name == "html") return in_body(t);

        // jlib: a <meta> that names an encoding changes nothing. The input is
        // UTF-8 already; finding out what it was before that is not done here.
        if(one_of(t.name, { "base", "basefont", "bgsound", "link", "meta" }))
            return insert_and_pop(t);

        if(t.name == "title") return only_text(t, tokenizer::state::rcdata);

        if(one_of(t.name, { "noframes", "style" }) || (t.name == "noscript" && m_scripting))
            return only_text(t, tokenizer::state::rawtext);

        if(t.name == "noscript") {
            insert(t);
            m_mode = mode::in_head_noscript;
            return;
        }

        if(t.name == "script") return only_text(t, tokenizer::state::script_data);

        if(t.name == "template") {
            insert(t);
            m_formatting.push_back(nullptr);
            m_frameset_ok = false;
            m_mode = mode::in_template;
            m_template_modes.push_back(mode::in_template);
            return;
        }

        if(t.name == "head") return;
    }

    if(t.type == kind::end_tag) {
        if(t.name == "head") {
            pop();
            m_mode = mode::after_head;
            return;
        }

        if(t.name == "template") {
            if(!open_template()) return;

            all_implied_end_tags();
            pop_until({ "template" });
            clear_to_marker();
            if(!m_template_modes.empty()) m_template_modes.pop_back();
            reset_mode();
            return;
        }

        if(!one_of(t.name, { "body", "html", "br" })) return;
    }

    pop();
    m_mode = mode::after_head;
    dispatch(t);
}

void builder::in_head_noscript(token& t) {
    if(t.type == kind::doctype) return;
    if(starts(t, { "html" })) return in_body(t);

    if(ends(t, { "noscript" })) {
        pop();
        m_mode = mode::in_head;
        return;
    }

    if(all_space(t) || is_remark(t) ||
       starts(t, { "basefont", "bgsound", "link", "meta", "noframes", "style" }))
        return in_head(t);

    if(starts(t, { "head", "noscript" }) ||
       (t.type == kind::end_tag && t.name != "br"))
        return;

    pop();
    m_mode = mode::in_head;
    dispatch(t);
}

void builder::after_head(token& t) {
    if(all_space(t)) return insert_text(t.data);
    if(is_remark(t)) return insert_remark(t);
    if(t.type == kind::doctype) return;

    if(t.type == kind::start_tag) {
        if(t.name == "html") return in_body(t);

        if(t.name == "body") {
            insert(t);
            m_frameset_ok = false;
            m_mode = mode::in_body;
            return;
        }

        if(t.name == "frameset") {
            insert(t);
            m_mode = mode::in_frameset;
            return;
        }

        if(one_of(t.name, { "base", "basefont", "bgsound", "link", "meta", "noframes",
                            "script", "style", "template", "title" })) {
            // Back into the head, which has been closed, for this one element.
            m_open.push_back(m_head);
            in_head(t);
            m_open.erase(std::find(m_open.begin(), m_open.end(), m_head));
            return;
        }

        if(t.name == "head") return;
    }

    if(ends(t, { "template" })) return in_head(t);
    if(t.type == kind::end_tag && !one_of(t.name, { "body", "html", "br" })) return;

    insert(start_tag("body"));
    m_frameset_ok = true;
    m_mode = mode::in_body;
    dispatch(t);
}

void builder::in_body(token& t) {
    switch(t.type) {
    case kind::characters:
        if(is_null(t)) return;

        reconstruct();
        insert_text(t.data);

        if(!all_space(t)) m_frameset_ok = false;
        return;

    case kind::comment:
    case kind::processing_instruction:
        return insert_remark(t);

    case kind::doctype:
        return;

    case kind::start_tag:
        return in_body_start(t);

    case kind::end_tag:
        return in_body_end(t);

    case kind::end_of_file:
        if(!m_template_modes.empty()) in_template(t);
        return;
    }
}

void builder::in_body_start(token& t) {
    const std::string& name = t.name;

    if(name == "html") {
        if(!open_template()) merge(t, m_open[0]);
        return;
    }

    if(one_of(name, { "base", "basefont", "bgsound", "link", "meta", "noframes", "script",
                      "style", "template", "title" }))
        return in_head(t);

    if(name == "body") {
        if(m_open.size() < 2 || !m_open[1]->is("body") || open_template()) return;

        m_frameset_ok = false;
        merge(t, m_open[1]);
        return;
    }

    if(name == "frameset") {
        if(m_open.size() < 2 || !m_open[1]->is("body") || !m_frameset_ok) return;

        take_out(m_open[1]);
        m_open.resize(1);
        insert(t);
        m_mode = mode::in_frameset;
        return;
    }

    if(one_of(name, { "address", "article", "aside", "blockquote", "center", "details",
                      "dialog", "dir", "div", "dl", "fieldset", "figcaption", "figure",
                      "footer", "header", "hgroup", "main", "menu", "nav", "ol", "p",
                      "search", "section", "summary", "ul" })) {
        close_p_in_button_scope();
        insert(t);
        return;
    }

    if(is_heading(name)) {
        close_p_in_button_scope();

        if(current()->in == space::html && is_heading(current()->name)) pop();

        insert(t);
        return;
    }

    if(one_of(name, { "pre", "listing" })) {
        close_p_in_button_scope();
        insert(t);
        m_skip_newline = true;
        m_frameset_ok = false;
        return;
    }

    if(name == "form") {
        const bool contents = in_template_contents();

        if(m_form && !contents) return;

        close_p_in_button_scope();

        const node* const n = insert(t);

        if(!contents) m_form = n;
        return;
    }

    if(one_of(name, { "li", "dd", "dt" })) {
        m_frameset_ok = false;

        for(std::size_t i = m_open.size(); i-- > 0; ) {
            const node* const n = m_open[i];

            if(name == "li" ? n->is("li") : n->is("dd") || n->is("dt")) {
                implied_end_tags(n->name);
                pop_until({ n->name });
                break;
            }

            if(special(n) && !n->is("address") && !n->is("div") && !n->is("p")) break;
        }

        close_p_in_button_scope();
        insert(t);
        return;
    }

    if(name == "plaintext") {
        close_p_in_button_scope();
        insert(t);
        m_tokenizer.switch_to(tokenizer::state::plaintext);
        return;
    }

    if(name == "button") {
        if(in_scope({ "button" })) {
            implied_end_tags();
            pop_until({ "button" });
        }

        reconstruct();
        insert(t);
        m_frameset_ok = false;
        return;
    }

    if(name == "a") {
        for(std::size_t i = m_formatting.size(); i > 0 && m_formatting[i - 1]; i--) {
            node* const existing = m_formatting[i - 1];

            if(existing->name != "a") continue;

            adoption(t);

            const auto f = std::find(m_formatting.begin(), m_formatting.end(), existing);
            if(f != m_formatting.end()) m_formatting.erase(f);

            const auto o = std::find(m_open.begin(), m_open.end(), existing);
            if(o != m_open.end()) m_open.erase(o);

            break;
        }
    }

    if(name == "nobr") {
        reconstruct();

        if(in_scope({ "nobr" })) adoption(t);
    }

    if(is_formatting(name)) {
        reconstruct();
        remember(insert(t));
        return;
    }

    if(one_of(name, { "applet", "marquee", "object" })) {
        reconstruct();
        insert(t);
        m_formatting.push_back(nullptr);
        m_frameset_ok = false;
        return;
    }

    if(name == "table") {
        if(m_page.mode() != document::quirks::full) close_p_in_button_scope();

        insert(t);
        m_frameset_ok = false;
        m_mode = mode::in_table;
        return;
    }

    if(one_of(name, { "area", "br", "embed", "img", "keygen", "wbr" })) {
        reconstruct();
        insert_and_pop(t);
        m_frameset_ok = false;
        return;
    }

    if(name == "input") {
        if(m_context && m_context->is("select")) return;
        if(in_scope({ "select" })) pop_until({ "select" });

        reconstruct();
        insert_and_pop(t);

        if(!is_hidden_input(t)) m_frameset_ok = false;
        return;
    }

    if(one_of(name, { "param", "source", "track" })) return insert_and_pop(t);

    if(name == "hr") {
        close_p_in_button_scope();

        if(in_scope({ "select" })) implied_end_tags();

        insert_and_pop(t);
        m_frameset_ok = false;
        return;
    }

    if(name == "image") {
        // "Don't ask."
        t.name = "img";
        return dispatch(t);
    }

    if(name == "textarea") {
        only_text(t, tokenizer::state::rcdata);
        m_skip_newline = true;
        m_frameset_ok = false;
        return;
    }

    if(name == "xmp") {
        close_p_in_button_scope();
        reconstruct();
        m_frameset_ok = false;
        return only_text(t, tokenizer::state::rawtext);
    }

    if(name == "iframe") {
        m_frameset_ok = false;
        return only_text(t, tokenizer::state::rawtext);
    }

    if(name == "noembed" || (name == "noscript" && m_scripting))
        return only_text(t, tokenizer::state::rawtext);

    if(name == "select") {
        if(m_context && m_context->is("select")) return;

        if(in_scope({ "select" })) {
            pop_until({ "select" });
            return;
        }

        reconstruct();
        insert(t);
        m_frameset_ok = false;
        return;
    }

    if(name == "option") {
        if(in_scope({ "select" })) implied_end_tags("optgroup");
        else if(current_is({ "option" })) pop();

        reconstruct();
        insert(t);
        return;
    }

    if(name == "optgroup") {
        if(in_scope({ "select" })) implied_end_tags();
        else if(current_is({ "option" })) pop();

        reconstruct();
        insert(t);
        return;
    }

    if(one_of(name, { "rb", "rtc" })) {
        if(in_scope({ "ruby" })) implied_end_tags();

        insert(t);
        return;
    }

    if(one_of(name, { "rp", "rt" })) {
        if(in_scope({ "ruby" })) implied_end_tags("rtc");

        insert(t);
        return;
    }

    if(one_of(name, { "math", "svg" })) {
        const space in = name == "svg" ? space::svg : space::math;

        reconstruct();
        adjust(t, in);
        insert(t, in);

        if(t.self_closing) pop();
        return;
    }

    if(one_of(name, { "caption", "col", "colgroup", "frame", "head", "tbody", "td", "tfoot",
                      "th", "thead", "tr" }))
        return;

    reconstruct();
    insert(t);
}

void builder::in_body_end(token& t) {
    const std::string& name = t.name;

    if(name == "template") return in_head(t);

    if(one_of(name, { "body", "html" })) {
        if(!in_scope({ "body" })) return;

        m_mode = mode::after_body;

        if(name == "html") dispatch(t);
        return;
    }

    if(one_of(name, { "address", "article", "aside", "blockquote", "button", "center",
                      "details", "dialog", "dir", "div", "dl", "fieldset", "figcaption",
                      "figure", "footer", "header", "hgroup", "listing", "main", "menu",
                      "nav", "ol", "pre", "search", "section", "select", "summary", "ul" })) {
        if(!in_scope({ name })) return;

        implied_end_tags();
        pop_until({ name });
        return;
    }

    if(name == "form") {
        if(!in_template_contents()) {
            const node* const n = m_form;

            m_form = nullptr;

            if(!n || !in_scope(n)) return;

            implied_end_tags();
            m_open.erase(std::find(m_open.begin(), m_open.end(), n));
            return;
        }

        if(!in_scope({ "form" })) return;

        implied_end_tags();
        pop_until({ "form" });
        return;
    }

    if(name == "p") {
        if(!in_scope({ "p" }, scope::button)) insert(start_tag("p"));

        return close_p();
    }

    if(name == "li") {
        if(!in_scope({ "li" }, scope::list_item)) return;

        implied_end_tags("li");
        pop_until({ "li" });
        return;
    }

    if(one_of(name, { "dd", "dt" })) {
        if(!in_scope({ name })) return;

        implied_end_tags(name);
        pop_until({ name });
        return;
    }

    if(is_heading(name)) {
        if(!in_scope({ "h1", "h2", "h3", "h4", "h5", "h6" })) return;

        implied_end_tags();
        pop_until({ "h1", "h2", "h3", "h4", "h5", "h6" });
        return;
    }

    if(is_formatting(name)) return adoption(t);

    if(one_of(name, { "applet", "marquee", "object" })) {
        if(!in_scope({ name })) return;

        implied_end_tags();
        pop_until({ name });
        clear_to_marker();
        return;
    }

    if(name == "br") {
        token br = start_tag("br");

        return in_body_start(br);
    }

    in_body_end_any(t);
}

/** "Any other end tag", which includes `</sarcasm>`. */
void builder::in_body_end_any(const token& t) {
    for(std::size_t i = m_open.size(); i-- > 0; ) {
        const node* const n = m_open[i];

        if(n->is(t.name)) {
            implied_end_tags(t.name);
            pop_until(n);
            return;
        }

        if(special(n)) return;
    }
}

void builder::text(token& t) {
    if(t.type == kind::characters) return insert_text(t.data);

    pop();
    m_mode = m_original;

    if(t.type == kind::end_of_file) dispatch(t);
}

void builder::in_table(token& t) {
    if(t.type == kind::characters &&
       current_is({ "table", "tbody", "template", "tfoot", "thead", "tr" })) {
        m_table_text.clear();
        m_original = m_mode;
        m_mode = mode::in_table_text;
        return dispatch(t);
    }

    if(is_remark(t)) return insert_remark(t);
    if(t.type == kind::doctype) return;

    if(t.type == kind::start_tag) {
        const std::string& name = t.name;

        if(name == "caption") {
            clear_back_to({ "table" });
            m_formatting.push_back(nullptr);
            insert(t);
            m_mode = mode::in_caption;
            return;
        }

        if(one_of(name, { "colgroup", "col" })) {
            clear_back_to({ "table" });
            insert(name == "col" ? start_tag("colgroup") : t);
            m_mode = mode::in_column_group;

            if(name == "col") dispatch(t);
            return;
        }

        if(one_of(name, { "tbody", "tfoot", "thead", "td", "th", "tr" })) {
            const bool cell = name[1] != 'b' && name[1] != 'f' && name != "thead";

            clear_back_to({ "table" });
            insert(cell ? start_tag("tbody") : t);
            m_mode = mode::in_table_body;

            if(cell) dispatch(t);
            return;
        }

        if(name == "table") {
            if(!in_scope({ "table" }, scope::table)) return;

            pop_until({ "table" });
            reset_mode();
            return dispatch(t);
        }

        if(one_of(name, { "style", "script", "template" })) return in_head(t);

        if(name == "input" && is_hidden_input(t)) return insert_and_pop(t);

        if(name == "form") {
            const bool contents = in_template_contents();

            if(m_form && !contents) return;

            const node* const n = insert(t);

            if(!contents) m_form = n;

            pop();
            return;
        }
    }

    if(t.type == kind::end_tag) {
        if(t.name == "table") {
            if(!in_scope({ "table" }, scope::table)) return;

            pop_until({ "table" });
            reset_mode();
            return;
        }

        if(one_of(t.name, { "body", "caption", "col", "colgroup", "html", "tbody", "td",
                            "tfoot", "th", "thead", "tr" }))
            return;

        if(t.name == "template") return in_head(t);
    }

    if(t.type == kind::end_of_file) return in_body(t);

    m_foster = true;
    in_body(t);
    m_foster = false;
}

void builder::in_table_text(token& t) {
    if(t.type == kind::characters) {
        if(!is_null(t)) m_table_text += t.data;
        return;
    }

    if(std::all_of(m_table_text.begin(), m_table_text.end(), is_space)) {
        insert_text(m_table_text);
    }
    else {
        // The "anything else" of "in table": it goes before the table.
        token run;

        run.type = kind::characters;
        run.data = m_table_text;

        m_foster = true;
        in_body(run);
        m_foster = false;
    }

    m_table_text.clear();
    m_mode = m_original;
    dispatch(t);
}

void builder::in_caption(token& t) {
    const bool own = ends(t, { "caption" });

    if(own || ends(t, { "table" }) ||
       starts(t, { "caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr" })) {
        if(!in_scope({ "caption" }, scope::table)) return;

        implied_end_tags();
        pop_until({ "caption" });
        clear_to_marker();
        m_mode = mode::in_table;

        if(!own) dispatch(t);
        return;
    }

    if(ends(t, { "body", "col", "colgroup", "html", "tbody", "td", "tfoot", "th", "thead", "tr" }))
        return;

    in_body(t);
}

void builder::in_column_group(token& t) {
    if(all_space(t)) return insert_text(t.data);
    if(is_remark(t)) return insert_remark(t);
    if(t.type == kind::doctype) return;
    if(starts(t, { "html" })) return in_body(t);
    if(starts(t, { "col" })) return insert_and_pop(t);
    if(ends(t, { "col" })) return;
    if(starts(t, { "template" }) || ends(t, { "template" })) return in_head(t);
    if(t.type == kind::end_of_file) return in_body(t);

    if(!current_is({ "colgroup" })) return;

    pop();
    m_mode = mode::in_table;

    if(!ends(t, { "colgroup" })) dispatch(t);
}

void builder::in_table_body(token& t) {
    if(starts(t, { "tr", "th", "td" })) {
        const bool row = t.name == "tr";

        clear_back_to({ "tbody", "tfoot", "thead" });
        insert(row ? t : start_tag("tr"));
        m_mode = mode::in_row;

        if(!row) dispatch(t);
        return;
    }

    const bool own = ends(t, { "tbody", "tfoot", "thead" });

    if(own || ends(t, { "table" }) ||
       starts(t, { "caption", "col", "colgroup", "tbody", "tfoot", "thead" })) {
        if(own ? !in_scope({ t.name }, scope::table)
               : !in_scope({ "tbody", "thead", "tfoot" }, scope::table))
            return;

        clear_back_to({ "tbody", "tfoot", "thead" });
        pop();
        m_mode = mode::in_table;

        if(!own) dispatch(t);
        return;
    }

    if(ends(t, { "body", "caption", "col", "colgroup", "html", "td", "th", "tr" })) return;

    in_table(t);
}

void builder::in_row(token& t) {
    if(starts(t, { "th", "td" })) {
        clear_back_to({ "tr" });
        insert(t);
        m_mode = mode::in_cell;
        m_formatting.push_back(nullptr);
        return;
    }

    const bool own = ends(t, { "tr" });
    const bool section = ends(t, { "tbody", "tfoot", "thead" });

    if(own || section || ends(t, { "table" }) ||
       starts(t, { "caption", "col", "colgroup", "tbody", "tfoot", "thead", "tr" })) {
        if(section && !in_scope({ t.name }, scope::table)) return;
        if(!in_scope({ "tr" }, scope::table)) return;

        clear_back_to({ "tr" });
        pop();
        m_mode = mode::in_table_body;

        if(!own) dispatch(t);
        return;
    }

    if(ends(t, { "body", "caption", "col", "colgroup", "html", "td", "th" })) return;

    in_table(t);
}

void builder::close_cell() {
    implied_end_tags();
    pop_until({ "td", "th" });
    clear_to_marker();
    m_mode = mode::in_row;
}

void builder::in_cell(token& t) {
    if(ends(t, { "td", "th" })) {
        if(!in_scope({ t.name }, scope::table)) return;

        implied_end_tags();
        pop_until({ t.name });
        clear_to_marker();
        m_mode = mode::in_row;
        return;
    }

    if(starts(t, { "caption", "col", "colgroup", "tbody", "td", "tfoot", "th", "thead", "tr" })) {
        close_cell();
        return dispatch(t);
    }

    if(ends(t, { "body", "caption", "col", "colgroup", "html" })) return;

    if(ends(t, { "table", "tbody", "tfoot", "thead", "tr" })) {
        if(!in_scope({ t.name }, scope::table)) return;

        close_cell();
        return dispatch(t);
    }

    in_body(t);
}

/** Leave "in template" for the mode that what was found in it calls for. */
void builder::template_mode(mode m, token& t) {
    if(!m_template_modes.empty()) m_template_modes.pop_back();

    m_template_modes.push_back(m);
    m_mode = m;
    dispatch(t);
}

void builder::in_template(token& t) {
    if(t.type == kind::characters || is_remark(t) || t.type == kind::doctype) return in_body(t);

    if(t.type == kind::start_tag) {
        if(one_of(t.name, { "base", "basefont", "bgsound", "link", "meta", "noframes",
                            "script", "style", "template", "title" }))
            return in_head(t);

        if(one_of(t.name, { "caption", "colgroup", "tbody", "tfoot", "thead" }))
            return template_mode(mode::in_table, t);

        if(t.name == "col") return template_mode(mode::in_column_group, t);
        if(t.name == "tr") return template_mode(mode::in_table_body, t);
        if(one_of(t.name, { "td", "th" })) return template_mode(mode::in_row, t);

        return template_mode(mode::in_body, t);
    }

    if(t.type == kind::end_tag) {
        if(t.name == "template") in_head(t);
        return;
    }

    if(!open_template()) return;

    pop_until({ "template" });
    clear_to_marker();
    if(!m_template_modes.empty()) m_template_modes.pop_back();
    reset_mode();
    dispatch(t);
}

void builder::after_body(token& t) {
    if(all_space(t) || starts(t, { "html" })) return in_body(t);
    if(is_remark(t)) return insert_remark(t, m_open[0]);
    if(t.type == kind::doctype || t.type == kind::end_of_file) return;

    if(ends(t, { "html" })) {
        if(!m_context) m_mode = mode::after_after_body;
        return;
    }

    m_mode = mode::in_body;
    dispatch(t);
}

void builder::in_frameset(token& t) {
    if(all_space(t)) return insert_text(t.data);
    if(is_remark(t)) return insert_remark(t);

    if(t.type == kind::start_tag) {
        if(t.name == "html") return in_body(t);
        if(t.name == "frameset") { insert(t); return; }
        if(t.name == "frame") return insert_and_pop(t);
        if(t.name == "noframes") return in_head(t);
    }

    if(ends(t, { "frameset" })) {
        if(m_open.size() == 1) return;

        pop();

        if(!m_context && !current_is({ "frameset" })) m_mode = mode::after_frameset;
    }
}

void builder::after_frameset(token& t) {
    if(all_space(t)) return insert_text(t.data);
    if(is_remark(t)) return insert_remark(t);
    if(starts(t, { "html" })) return in_body(t);
    if(starts(t, { "noframes" })) return in_head(t);
    if(ends(t, { "html" })) m_mode = mode::after_after_frameset;
}

void builder::after_after_body(token& t) {
    if(is_remark(t)) return insert_remark(t, &m_page.root());
    if(all_space(t) || starts(t, { "html" })) return in_body(t);
    if(t.type == kind::doctype || t.type == kind::end_of_file) return;

    m_mode = mode::in_body;
    dispatch(t);
}

void builder::after_after_frameset(token& t) {
    if(is_remark(t)) return insert_remark(t, &m_page.root());
    if(all_space(t) || starts(t, { "html" })) return in_body(t);
    if(starts(t, { "noframes" })) return in_head(t);
}

// ---------------------------------------------------------------------------
// 13.2.6.5, the rules for parsing tokens in foreign content

void builder::foreign(token& t) {
    switch(t.type) {
    case kind::characters:
        if(is_null(t)) {
            std::string marks;

            for(std::size_t i = 0; i < t.data.size(); i++) marks += "\xef\xbf\xbd";

            return insert_text(marks);
        }

        insert_text(t.data);

        if(!all_space(t)) m_frameset_ok = false;
        return;

    case kind::comment:
    case kind::processing_instruction:
        return insert_remark(t);

    case kind::doctype:
    case kind::end_of_file:
        return;

    case kind::end_tag:
        if(!one_of(t.name, { "br", "p" })) return foreign_end(t);
        break;

    case kind::start_tag:
        if(one_of(t.name, { "b", "big", "blockquote", "body", "br", "center", "code", "dd",
                            "div", "dl", "dt", "em", "embed", "h1", "h2", "h3", "h4", "h5",
                            "h6", "head", "hr", "i", "img", "li", "listing", "menu", "meta",
                            "nobr", "ol", "p", "pre", "ruby", "s", "small", "span", "strong",
                            "strike", "sub", "sup", "table", "tt", "u", "ul", "var" }) ||
           (t.name == "font" && (attribute_of(t, "color") || attribute_of(t, "face") ||
                                 attribute_of(t, "size"))))
            break;

        const space in = adjusted_current()->in;

        if(in == space::svg) {
            const auto i = svg_elements().find(t.name);
            if(i != svg_elements().end()) t.name = i->second;
        }

        adjust(t, in);
        insert(t, in);

        if(t.self_closing) pop();
        return;
    }

    // Markup that shows the page has gone back to html without saying so.
    while(m_open.size() > 1 && current()->in != space::html &&
          !math_text_integration_point(current()) && !html_integration_point(current()))
        pop();

    rules(m_mode, t);
}

void builder::foreign_end(token& t) {
    if(m_open.size() == 1) return;

    for(std::size_t i = m_open.size(); i-- > 0; ) {
        const node* const n = m_open[i];

        if(n->in == space::html) return rules(m_mode, t);

        if(lower(n->name) == t.name) {
            pop_until(n);
            return;
        }
    }
}

// ---------------------------------------------------------------------------
// 13.4

document builder::fragment(const node& context, document::quirks q) {
    m_page.mode(q);
    m_context = &context;

    if(context.in == space::html) {
        const std::string& n = context.name;

        if(one_of(n, { "title", "textarea" }))
            m_tokenizer.switch_to(tokenizer::state::rcdata);
        else if(one_of(n, { "style", "xmp", "iframe", "noembed", "noframes" }) ||
                (n == "noscript" && m_scripting))
            m_tokenizer.switch_to(tokenizer::state::rawtext);
        else if(n == "script")
            m_tokenizer.switch_to(tokenizer::state::script_data);
        else if(n == "plaintext")
            m_tokenizer.switch_to(tokenizer::state::plaintext);
    }

    node* const html = element(start_tag("html"), space::html);

    put(html, { &m_page.root(), nullptr });
    m_open.push_back(html);

    if(context.is("template")) m_template_modes.push_back(mode::in_template);

    reset_mode();

    for(const node* n = &context; n && !m_form; n = n->parent)
        if(n->is("form")) m_form = n;

    run();

    // The html element was somewhere to put things, and is not one of them.
    take_out(html);

    while(node* const child = html->first) {
        take_out(child);
        put(child, { &m_page.root(), nullptr });
    }

    return std::move(m_page);
}

}

document parse(std::string input, const options& o) {
    return builder(std::move(input), o).page();
}

document parse_fragment(std::string input, const node& context, const options& o,
                        document::quirks q)
{
    return builder(std::move(input), o).fragment(context, q);
}

}
}
}
