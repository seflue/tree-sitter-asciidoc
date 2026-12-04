#include "include/scanner.h"
#include "include/base_types.h"
#include "include/quick_buffer.h"
#include "include/utils.h"
#include "tree_sitter/alloc.h"
#include "tree_sitter/parser.h"

static inline bool open_table_end(Scanner const *self, const bool *valid_symbols, TokenType *marker);
static inline bool end_open_table(Scanner *self, TSLexer *lexer, TokenType marker);
static inline bool scanner_encloses(Scanner const *self, BlockKind kind, usize counter);
static inline bool table_ends_before_title_attrs(Scanner const *self, TSLexer *lexer);
static inline bool title_valid(const bool *valid_symbols);

#ifndef LIST_INIT_SIZE
#define LIST_INIT_SIZE 10
#endif  // ifndef LIST_INIT_SIZE

#ifndef LIST_GROW_SIZE
#define LIST_GROW_SIZE 10
#endif  // ifndef LIST_GROW_SIZE

void *tree_sitter_asciidoc_external_scanner_create() {
    Scanner *scanner = (Scanner *)ts_malloc(sizeof(Scanner));
    scanner_init(scanner);
    return scanner;
}

void tree_sitter_asciidoc_external_scanner_destroy(void *payload) {
    Scanner *scanner = (Scanner *)payload;
    scanner_free(scanner);
    ts_free(scanner);
}

unsigned tree_sitter_asciidoc_external_scanner_serialize(void *payload, char *buffer) {
    Scanner *scanner = (Scanner *)payload;

    QuickBuffer qb = quick_buffer_new(buffer, TREE_SITTER_SERIALIZATION_BUFFER_SIZE);

    scanner_serialize(scanner, &qb);

    return qb.pos;
}

void tree_sitter_asciidoc_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
    Scanner *s = (Scanner *)payload;
    s->len = 0;
    s->header_pending = false;

    if(!buffer || length == 0) {
        return;
    }

    QuickBuffer qb = quick_buffer_new((void *)buffer, length);
    scanner_deserialize(s, &qb);
}

bool tree_sitter_asciidoc_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    Scanner *s = (Scanner *)payload;

    if(lexer->eof(lexer)) {
        if(valid_symbols[TOKEN_TYPE_EOF]) {
            lexer->result_symbol = TOKEN_TYPE_EOF;
            return true;
        }
        // A comment block nothing closes runs to the end of the input, as in
        // Asciidoctor. The marker has no width then. Left to error recovery
        // (a MISSING marker), the whole document turned into an ERROR where
        // the comment is followed by a token the grammar needs, such as the
        // end of a header.
        if(valid_symbols[TOKEN_BLOCK_COMMENT_END_MARKER]) {
            scanner_pop_kind(s, BLOCK_KIND_COMMENT, 0);
            lexer->result_symbol = TOKEN_BLOCK_COMMENT_END_MARKER;
            return true;
        }
        // So does a table, see open_table_end(). An opener on the last line of a section
        // turned into an ERROR under error recovery.
        TokenType table_end = TOKEN_TABLE_BLOCK_MARKER;
        if(open_table_end(s, valid_symbols, &table_end)) {
            return end_open_table(s, lexer, table_end);
        }
    }

    // Whether the table opened with a header row was settled while its `|===` was scanned,
    // so this only has to hand the answer over. Nothing is consumed either way, which is
    // what lets the rest of the scanner run untouched when there is no header row.
    if(valid_symbols[TOKEN_TABLE_HEADER_START] && s->header_pending) {
        s->header_pending = false;
        lexer->mark_end(lexer);
        lexer->result_symbol = TOKEN_TABLE_HEADER_START;
        return true;
    }

    usize start_pos = lexer->get_column(lexer);

    if(valid_symbols[TOKEN_BLOCK_COMMENT_END_MARKER]) {
        if(start_pos != 0) {
            return false;
        }
        // Only the line that repeats the opener's slashes closes the comment. With no
        // comment on the stack (error recovery, or an opener the stack had no room
        // for) a plain `////` closes it.
        Node *top = scanner_top(s);
        usize expected = (top != NULL && top->kind == BLOCK_KIND_COMMENT) ? top->counter : 4;
        usize run = 0;
        consume('/', lexer, false, &run, USIZE_MAX);
        if(run == expected && delimiter_line_ends(lexer)) {
            lexer->mark_end(lexer);
            scanner_pop_kind(s, BLOCK_KIND_COMMENT, 0);
            lexer->result_symbol = TOKEN_BLOCK_COMMENT_END_MARKER;
            return true;
        }

        return false;
    }

    // An open table ends before the line ending ahead when attribute or anchor lines above a
    // section title follow it, see table_ends_before_title_attrs().  It is settled here, at the
    // line ending, because the `[` line itself is read as one token or another before what is
    // below it is known.  Inside a paragraph the line ending belongs to the paragraph tokens.
    if(is_newline(lexer->lookahead) && !valid_symbols[TOKEN_PARAGRAPH_SOFT_BREAK] &&
       !valid_symbols[TOKEN_LIST_PARAGRAPH_SOFT_BREAK] && !valid_symbols[TOKEN_ATTRIBUTION_BREAK]) {
        TokenType table_end = TOKEN_TABLE_BLOCK_MARKER;
        if(open_table_end(s, valid_symbols, &table_end) &&
           (start_pos == 0 || scanner_top(s)->kind == BLOCK_KIND_TABLE)) {
            lexer->mark_end(lexer);
            return table_ends_before_title_attrs(s, lexer) && end_open_table(s, lexer, table_end);
        }
    }

    // The line ending inside a paragraph joins the next line to it only when that
    // line is prose. A blank line, the end of input or a line that could open a
    // block is left to `_block_end`, which ends the paragraph. A paragraph
    // attached to a list item asks for the list variant of the token, because
    // it also ends at a list line. In error recovery every symbol is valid,
    // and the block-comment check above has already returned, so this never
    // runs then.
    if((valid_symbols[TOKEN_PARAGRAPH_SOFT_BREAK] || valid_symbols[TOKEN_LIST_PARAGRAPH_SOFT_BREAK] ||
        valid_symbols[TOKEN_ATTRIBUTION_BREAK]) &&
       is_newline(lexer->lookahead)) {
        bool in_list = valid_symbols[TOKEN_LIST_PARAGRAPH_SOFT_BREAK];
        bool in_table = scanner_in_table(s);
        skip_line_ending(lexer);
        lexer->mark_end(lexer);
        i32 line[PARAGRAPH_PEEK];
        usize len = 0;
        if(!read_peek_line(lexer, line, &len)) {
            return false;
        }
        // An attribution line directly under the paragraph ends it and is
        // read before the prose check, which takes `-- v` as text in a list.
        if(valid_symbols[TOKEN_ATTRIBUTION_BREAK] && is_attribution_line(line, len)) {
            lexer->result_symbol = TOKEN_ATTRIBUTION_BREAK;
            return true;
        }
        if(is_prose_line(line, len, in_list, in_table)) {
            lexer->result_symbol = in_list ? TOKEN_LIST_PARAGRAPH_SOFT_BREAK : TOKEN_PARAGRAPH_SOFT_BREAK;
            return true;
        }
        return false;
    }

    // After a comment among the header entries, the next line either goes on
    // with the header (an attribute entry, a block macro, a comment) or ends
    // it. The tokens have no width and sit at the start of the line, so the
    // next scan reads the line as usual. A blank line or the end of the input
    // is left to the newline that ends the header.
    if(valid_symbols[TOKEN_HEADER_MORE] && valid_symbols[TOKEN_HEADER_END] && start_pos == 0 &&
       !lexer->eof(lexer) && !is_newline(lexer->lookahead)) {
        lexer->mark_end(lexer);
        i32 c = lexer->lookahead;
        bool more = false;
        if(c == ':') {
            lexer->advance(lexer, false);
            more = rest_of_line_is_attr_entry(lexer);
        } else if(c == '/') {
            // `//` is a comment line, `///` is text, `////` and longer
            // delimiter lines are comment blocks.
            usize run = skip_run(lexer, '/');
            more = run == 2 || (run >= 4 && delimiter_line_ends(lexer));
        } else if(is_ascii_alpha_lower(c)) {
            while(is_ascii_alpha_lower(lexer->lookahead)) {
                lexer->advance(lexer, false);
            }
            if(lexer->lookahead == ':') {
                usize run = skip_run(lexer, ':');
                more = run >= 2 && scan_rest_is_block_macro(lexer, run > 2);
            }
        }
        lexer->result_symbol = more ? TOKEN_HEADER_MORE : TOKEN_HEADER_END;
        return true;
    }

    // A `:` line in the header slot that is no attribute entry ends the
    // header, and the line goes back to the body. Asciidoctor reads such a
    // line as a revision line only when it has a comma; the grammar leaves
    // that case (`:a, b`) to the body. The token has no width and sits at
    // the start of that line, so it follows the author line and any comment
    // under it alike.
    if(valid_symbols[TOKEN_HEADER_END] && start_pos == 0 && lexer->lookahead == ':') {
        lexer->mark_end(lexer);
        lexer->advance(lexer, false);
        // An attribute entry is no end, but the lexer is past its marker now.
        // The zero-width entry token lets the next scan start over at the
        // line.
        lexer->result_symbol = rest_of_line_is_attr_entry(lexer) ? TOKEN_HEADER_ENTRY : TOKEN_HEADER_END;
        return true;
    }

    if(start_pos == 0) {
        // Read before the admonition probe: a partial label match such as the
        // `T` of `TIP` advances the lexer, and the macro-name check below must
        // see the first character of the line, not the one after the match.
        bool is_alpha_lower = is_ascii_alpha_lower(lexer->lookahead);
        bool is_digit = is_ascii_digit(lexer->lookahead);
        if(valid_symbols[TOKEN_ADMONITION_NOTE]) {
            do {
                if(parse_sequence(lexer, "NOTE")) {
                    lexer->result_symbol = TOKEN_ADMONITION_NOTE;
                } else if(parse_sequence(lexer, "TIP")) {
                    lexer->result_symbol = TOKEN_ADMONITION_TIP;
                } else if(parse_sequence(lexer, "IMPORTANT")) {
                    lexer->result_symbol = TOKEN_ADMONITION_IMPORTANT;
                } else if(parse_sequence(lexer, "CAUTION")) {
                    lexer->result_symbol = TOKEN_ADMONITION_CAUTION;
                } else if(parse_sequence(lexer, "WARNING")) {
                    lexer->result_symbol = TOKEN_ADMONITION_WARNING;
                } else {
                    break;
                }

                // mark_end caps the token at the keyword word; the colon and
                // space are only lookahead.  Advance them with skip=false: a
                // skip=true advance after mark_end would collapse the token to
                // a zero-width marker (the label would fall outside the tree).
                lexer->mark_end(lexer);
                if(lexer->lookahead == ':') {
                    lexer->advance(lexer, false);
                    if(lexer->lookahead == ' ') {
                        return true;
                    }
                }
            } while(0);
        }

        if(valid_symbols[TOKEN_LIST_MARKER_ALPHA]) {
            bool dot_read;
            if(parse_ordered_marker(lexer, &dot_read)) {
                return true;
            }
            // The digits of `2+|` or `2.3+|` were read as a list label; in a table they begin
            // the next cell's specifier.
            if(valid_symbols[TOKEN_CELL_ATTR] && is_digit) {
                CellSpecStart from = dot_read ? CELL_SPEC_AFTER_DIGITS_DOT : CELL_SPEC_AFTER_DIGITS;
                if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, from))) {
                    return true;
                }
            }
        }

        if(is_alpha_lower && scanner_is_matching_raw_block(s)) {
            if(valid_symbols[TOKEN_BLOCK_MACRO_NAME]) {
                if(parse_sequence(lexer, "include")) {
                    lexer->mark_end(lexer);
                    if(parse_sequence(lexer, "::") && scan_rest_is_block_macro(lexer, false)) {
                        lexer->result_symbol = TOKEN_BLOCK_MACRO_NAME;
                        return true;
                    }
                }
            }
        }

        if(is_alpha_lower && !scanner_is_matching_raw_block(s)) {
            if(valid_symbols[TOKEN_BLOCK_MACRO_NAME] || valid_symbols[TOKEN_TERM]) {
                while(is_ascii_alpha_lower(lexer->lookahead)) {
                    lexer->advance(lexer, false);
                }
                lexer->mark_end(lexer);
                i32 c = lexer->lookahead;
                if(c == ':' || c == ';') {
                    usize run = 0;
                    while(lexer->lookahead == c) {
                        lexer->advance(lexer, false);
                        ++run;
                    }
                    bool followed_ws = is_white_space(lexer->lookahead) || is_newline(lexer->lookahead) || is_eof(lexer);
                    bool desc_run = (c == ':' && run >= 2 && run <= 4) || (c == ';' && run == 2);
                    // `name:: ` (delimiter followed by space/EOL) is a
                    // description-list term, whereas `name::target[]` is a
                    // block macro.  mark_end sits after the bare word, so the
                    // delimiter run we just consumed is only lookahead.
                    if(valid_symbols[TOKEN_TERM] && desc_run && followed_ws) {
                        lexer->result_symbol = TOKEN_TERM;
                        return true;
                    }
                    if(valid_symbols[TOKEN_BLOCK_MACRO_NAME] && c == ':' && run >= 2 &&
                       scan_rest_is_block_macro(lexer, run > 2)) {
                        lexer->result_symbol = TOKEN_BLOCK_MACRO_NAME;
                        return true;
                    }
                }
            }
        }

        // One letter read by the checks above and then `|`: the style of the next cell, as in
        // `a|`.
        if(valid_symbols[TOKEN_CELL_ATTR] && is_alpha_lower && lexer->get_column(lexer) == 1) {
            if(finish_cell_attr(lexer, valid_symbols, 1)) {
                return true;
            }
        }

        if(lexer->get_column(lexer) == 0) {
            switch(lexer->lookahead) {
                case '=': {
                    // An open table may end before this line, with an end marker of no
                    // width, so the token end stays at the line start until that is settled.
                    TokenType table_end = TOKEN_TABLE_BLOCK_MARKER;
                    bool in_open_table = open_table_end(s, valid_symbols, &table_end) && !title_valid(valid_symbols);
                    if(in_open_table) {
                        lexer->mark_end(lexer);
                        skip_run(lexer, '=');
                    } else {
                        consume('=', lexer, false, NULL, USIZE_MAX);
                        lexer->mark_end(lexer);
                    }
                    usize run = lexer->get_column(lexer);
                    bool blank_follows = is_white_space(lexer->lookahead);
                    if(!scanner_is_matching_raw_block(s)) {
                        usize counter = run;
                        if(counter >= 4 && delimiter_line_ends(lexer)) {
                            // The closing line of an example block around the table: Asciidoctor
                            // reads the block's lines first, so the table ends inside it.
                            if(in_open_table && scanner_encloses(s, BLOCK_KIND_DELIMITED, counter)) {
                                return end_open_table(s, lexer, table_end);
                            }
                            lexer->mark_end(lexer);
                            if(scanner_is_matching(s, BLOCK_KIND_DELIMITED, counter)) {
                                lexer->result_symbol = TOKEN_DELIMITED_BLOCK_END_MARKER;
                                scanner_pop(s);
                            } else {
                                scanner_push(s, BLOCK_KIND_DELIMITED, counter);
                                lexer->result_symbol = TOKEN_DELIMITED_BLOCK_START_MARKER;
                            }
                            return true;
                        }
                    }

                    if(!scanner_is_matching_raw_block(s)) {
                        usize level = TOKEN_TITLE_H0_MARKER - 1 + run;
                        if(level <= TOKEN_TITLE_H5_MARKER && blank_follows && heading_text_follows(lexer)) {
                            if(in_open_table) {
                                return end_open_table(s, lexer, table_end);
                            }
                            lexer->result_symbol = level;
                            return true;
                        }
                    }
                    if(in_open_table) {
                        return false;
                    }
                    break;
                }
                case '#': {
                    // Markdown-style ATX heading (compat syntax): a run of `#`
                    // maps to the same section levels as `=` (`#` -> level 0,
                    // `######` -> level 5), requiring a space before the title.
                    TokenType table_end = TOKEN_TABLE_BLOCK_MARKER;
                    bool in_open_table = open_table_end(s, valid_symbols, &table_end) && !title_valid(valid_symbols);
                    if(in_open_table) {
                        lexer->mark_end(lexer);
                        skip_run(lexer, '#');
                    } else {
                        consume('#', lexer, false, NULL, USIZE_MAX);
                        lexer->mark_end(lexer);
                    }
                    if(!scanner_is_matching_raw_block(s)) {
                        usize level = TOKEN_TITLE_H0_MARKER - 1 + lexer->get_column(lexer);
                        if(level <= TOKEN_TITLE_H5_MARKER && is_white_space(lexer->lookahead) &&
                           heading_text_follows(lexer)) {
                            if(in_open_table) {
                                return end_open_table(s, lexer, table_end);
                            }
                            lexer->result_symbol = level;
                            return true;
                        }
                    }
                    if(in_open_table) {
                        return false;
                    }
                    break;
                }
                case '*': {
                    usize counter = 0;
                    consume('*', lexer, false, &counter, USIZE_MAX);
                    lexer->mark_end(lexer);
                    bool is_unordered_marker = is_white_space(lexer->lookahead);

                    if(valid_symbols[TOKEN_SIDEBAR_BLOCK_START_MARKER] || valid_symbols[TOKEN_SIDEBAR_BLOCK_END_MARKER]) {
                        usize col = lexer->get_column(lexer);
                        if(col >= 4 && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            if(scanner_is_matching(s, BLOCK_KIND_SIDEBAR, col)) {
                                scanner_pop(s);
                                lexer->result_symbol = TOKEN_SIDEBAR_BLOCK_END_MARKER;
                                return true;
                            } else {
                                if(!scanner_is_matching_raw_block(s)) {
                                    scanner_push(s, BLOCK_KIND_SIDEBAR, col);
                                    lexer->result_symbol = TOKEN_SIDEBAR_BLOCK_START_MARKER;
                                    return true;
                                }
                            }
                        }
                    }

                    if(valid_symbols[TOKEN_BREAKS_MARKS]) {
                        skip_white_space(lexer);
                        while(lexer->lookahead == '*') {
                            lexer->advance(lexer, false);
                            skip_white_space(lexer);
                            ++counter;
                            if(counter > 3) {
                                break;
                            }
                        }
                        if(counter == 3 && is_newline(lexer->lookahead)) {
                            lexer->result_symbol = TOKEN_BREAKS_MARKS;
                            lexer->mark_end(lexer);
                            return true;
                        }
                    }

                    if(valid_symbols[TOKEN_LIST_MARKER_STAR]) {
                        lexer->result_symbol = TOKEN_LIST_MARKER_STAR;
                        return is_unordered_marker;
                    }

                    break;
                }
                case '-': {
                    usize counter = 0;
                    consume('-', lexer, false, &counter, USIZE_MAX);
                    lexer->mark_end(lexer);
                    bool is_unordered_marker = is_white_space(lexer->lookahead);
                    usize run = lexer->get_column(lexer);
                    if(valid_symbols[TOKEN_OPEN_BLOCK_MARKER]) {
                        if(run == 2 && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = TOKEN_OPEN_BLOCK_MARKER;
                            return true;
                        }
                    }

                    if(valid_symbols[TOKEN_QUOTED_PARAGRAPH_MARKER]) {
                        if(run == 2 && is_unordered_marker) {
                            lexer->result_symbol = TOKEN_QUOTED_PARAGRAPH_MARKER;
                            return true;
                        }
                    }

                    if(valid_symbols[TOKEN_LISTING_BLOCK_START_MARKER] || valid_symbols[TOKEN_LISTING_BLOCK_END_MARKER]) {
                        usize counter = run;
                        if(counter >= 4 && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            if(scanner_is_matching(s, BLOCK_KIND_LISTING, counter)) {
                                scanner_pop(s);
                                lexer->result_symbol = TOKEN_LISTING_BLOCK_END_MARKER;
                                return true;
                            } else {
                                if(!scanner_is_matching_raw_block(s)) {
                                    scanner_push(s, BLOCK_KIND_LISTING, counter);
                                    lexer->result_symbol = TOKEN_LISTING_BLOCK_START_MARKER;
                                    return true;
                                }
                            }
                        }
                    }

                    if(valid_symbols[TOKEN_BREAKS_MARKS]) {
                        skip_white_space(lexer);
                        while(lexer->lookahead == '-') {
                            lexer->advance(lexer, false);
                            skip_white_space(lexer);
                            ++counter;
                            if(counter > 3) {
                                break;
                            }
                        }
                        if(counter == 3 && is_newline(lexer->lookahead)) {
                            lexer->result_symbol = TOKEN_BREAKS_MARKS;
                            lexer->mark_end(lexer);
                            return true;
                        }
                    }

                    if(valid_symbols[TOKEN_LIST_MARKER_HYPHEN] && is_unordered_marker && run == 1) {
                        lexer->result_symbol = TOKEN_LIST_MARKER_HYPHEN;
                        return true;
                    }
                    break;
                }
                case '`': {
                    // Markdown-style fenced code block (compat): a line of
                    // 3+ backticks, optionally followed by an info string
                    // (language) on the opening fence.  It reuses the listing
                    // block markers but is tracked with a dedicated stack kind
                    // so a backtick fence never closes a `----` block of the
                    // same length.
                    usize counter = 0;
                    consume('`', lexer, false, &counter, USIZE_MAX);
                    if((valid_symbols[TOKEN_LISTING_BLOCK_START_MARKER] ||
                        valid_symbols[TOKEN_LISTING_BLOCK_END_MARKER]) &&
                       counter >= 3) {
                        if(scanner_is_matching(s, BLOCK_KIND_FENCED, counter)) {
                            // Closing fence: bare backticks only, blanks aside.
                            if(delimiter_line_ends(lexer)) {
                                lexer->mark_end(lexer);
                                scanner_pop(s);
                                lexer->result_symbol = TOKEN_LISTING_BLOCK_END_MARKER;
                                return true;
                            }
                        } else if(!scanner_is_matching_raw_block(s)) {
                            // Opening fence: pull the rest of the line (the
                            // info string) into the marker so the body starts
                            // on the next line.
                            while(!is_newline(lexer->lookahead) && !is_eof(lexer)) {
                                lexer->advance(lexer, false);
                            }
                            lexer->mark_end(lexer);
                            scanner_push(s, BLOCK_KIND_FENCED, counter);
                            lexer->result_symbol = TOKEN_LISTING_BLOCK_START_MARKER;
                            return true;
                        }
                    }
                    break;
                }
                case '.': {
                    consume('.', lexer, false, NULL, USIZE_MAX);
                    lexer->mark_end(lexer);
                    usize dots = lexer->get_column(lexer);
                    bool blank_follows = is_white_space(lexer->lookahead);
                    if(valid_symbols[TOKEN_LITERAL_BLOCK_MARKER]) {
                        usize counter = dots;
                        if(counter >= 4 && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            if(scanner_is_matching(s, BLOCK_KIND_LITERAL, counter)) {
                                scanner_pop(s);
                                lexer->result_symbol = TOKEN_LITERAL_BLOCK_MARKER;
                                return true;
                            } else if(!scanner_is_matching_raw_block(s)) {
                                scanner_push(s, BLOCK_KIND_LITERAL, counter);
                                lexer->result_symbol = TOKEN_LITERAL_BLOCK_MARKER;
                                return true;
                            }
                        }
                    }

                    if(valid_symbols[TOKEN_LIST_MARKER_DOT]) {
                        if(blank_follows) {
                            lexer->result_symbol = TOKEN_LIST_MARKER_DOT;
                            return true;
                        }
                    }

                    // `.2+|` and `.^|` open a cell; anything else after a single `.` stays a
                    // block title, whose marker `mark_end` above has already fixed at the `.`.
                    if(valid_symbols[TOKEN_CELL_ATTR] && dots == 1 &&
                       (is_ascii_digit(lexer->lookahead) || is_cell_align(lexer->lookahead))) {
                        if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, CELL_SPEC_AFTER_DOT))) {
                            return true;
                        }
                    }

                    if(valid_symbols[TOKEN_BLOCK_TITLE_MARKER]) {
                        if(dots == 1) {
                            skip_rest_of_line(lexer);
                            lexer->result_symbol = section_marker(valid_symbols, TOKEN_SECTION_TITLE_MARKER_1,
                                                                  peek_heading_level(lexer), TOKEN_BLOCK_TITLE_MARKER);
                            return true;
                        }
                    }

                    break;
                }
                case ':': {  // DSV table (:===) or document attribute (:name:)
                    lexer->advance(lexer, false);
                    lexer->mark_end(lexer);  // document-attr marker is just the colon
                    if(valid_symbols[TOKEN_DSV_TABLE_BLOCK_MARKER] && lexer->lookahead == '=') {
                        // Count the `=` run by hand rather than with consume(),
                        // which would move mark_end past the colon and corrupt
                        // the document-attr fallback below.
                        usize counter = 0;
                        while(lexer->lookahead == '=') {
                            lexer->advance(lexer, false);
                            ++counter;
                        }
                        if(counter >= 3 && delimiter_line_ends(lexer)) {
                            if(scanner_is_matching(s, BLOCK_KIND_DSV_TABLE, 0)) {
                                if(scanner_is_matching(s, BLOCK_KIND_DSV_TABLE, counter)) {
                                    lexer->mark_end(lexer);
                                    lexer->result_symbol = TOKEN_DSV_TABLE_BLOCK_MARKER;
                                    scanner_pop(s);
                                    return true;
                                }
                            } else {
                                lexer->mark_end(lexer);
                                lexer->result_symbol = TOKEN_DSV_TABLE_BLOCK_MARKER;
                                scanner_push(s, BLOCK_KIND_DSV_TABLE, counter);
                                return true;
                            }
                        }
                    }
                    // A line that is no attribute entry stays paragraph text.
                    // A `=` run read by the DSV probe above opens no name,
                    // since `=` is not a word character.
                    if(valid_symbols[TOKEN_DOCUMENT_ATTR_MARKER] && lexer->get_column(lexer) == 1 &&
                       rest_of_line_is_attr_entry(lexer)) {
                        lexer->result_symbol = TOKEN_DOCUMENT_ATTR_MARKER;
                        return true;
                    }
                    break;
                }
                case '[': {
                    if(valid_symbols[TOKEN_ELEMENT_ATTR_MARKER] || valid_symbols[TOKEN_BLOCK_ANCHOR_MARKER]) {
                        lexer->advance(lexer, false);
                        // `[[` is a block anchor, not an attribute list.  `[#`
                        // is the id shorthand (`[#id]`) and is handled by the
                        // grammar, so it must not be rejected here.
                        if(lexer->lookahead == '[') {
                            if(!valid_symbols[TOKEN_BLOCK_ANCHOR_MARKER]) {
                                return false;
                            }
                            lexer->advance(lexer, false);
                            lexer->mark_end(lexer);
                            // A line that is no valid anchor, or an anchor with no
                            // block after it, stays paragraph text.
                            if(!rest_of_line_is_block_anchor(lexer)) {
                                return false;
                            }
                            int level = peek_heading_level(lexer);
                            if(level < 0) {
                                return false;
                            }
                            lexer->result_symbol = section_marker(valid_symbols, TOKEN_SECTION_ANCHOR_MARKER_1, level,
                                                                  TOKEN_BLOCK_ANCHOR_MARKER);
                            return true;
                        }
                        if(!valid_symbols[TOKEN_ELEMENT_ATTR_MARKER]) {
                            return false;
                        }
                        lexer->mark_end(lexer);
                        // A line that is no attribute list stays paragraph text.
                        if(!rest_of_line_is_attr_list(lexer)) {
                            return false;
                        }
                        lexer->result_symbol = section_marker(valid_symbols, TOKEN_SECTION_ATTR_MARKER_1,
                                                              peek_heading_level(lexer), TOKEN_ELEMENT_ATTR_MARKER);
                        return true;
                    }
                    break;
                }
                case '\'': {
                    if(valid_symbols[TOKEN_BREAKS_MARKS]) {
                        if(parse_breaks('\'', lexer)) {
                            lexer->result_symbol = TOKEN_BREAKS_MARKS;
                            return true;
                        }
                    }
                    break;
                }
                case '<': {
                    if(valid_symbols[TOKEN_BREAKS_MARKS]) {
                        if(parse_breaks('<', lexer)) {
                            lexer->result_symbol = TOKEN_BREAKS_MARKS;
                            return true;
                        }
                    }
                    // What of `<`, `<.` or `<.>` has been read, for a left-aligned cell such
                    // as `<|` or `<.^|` once neither a break nor a callout matched.
                    CellSpecStart spec_from = CELL_SPEC_AFTER_ALIGN;
                    bool spec_possible = lexer->get_column(lexer) == 1;
                    if(valid_symbols[TOKEN_CALLOUT_LIST_MARKER]) {
                        if(lexer->get_column(lexer) == 1) {
                            if(lexer->lookahead == '.') {
                                spec_from = CELL_SPEC_AFTER_ALIGN_DOT;
                            }
                            if(parse_sequence(lexer, ".>")) {
                                spec_from = CELL_SPEC_AFTER_ALIGNMENT;
                                lexer->mark_end(lexer);
                                lexer->result_symbol = TOKEN_CALLOUT_LIST_MARKER;
                                if(is_white_space(lexer->lookahead)) {
                                    return true;
                                }
                            }
                            if(parse_number(lexer)) {
                                spec_possible = false;
                                if(lexer->lookahead == '>') {
                                    lexer->advance(lexer, false);
                                    lexer->mark_end(lexer);
                                    if(is_white_space(lexer->lookahead)) {
                                        lexer->result_symbol = TOKEN_CALLOUT_LIST_MARKER;
                                        return true;
                                    }
                                }
                            }
                        }
                    }
                    if(valid_symbols[TOKEN_CELL_ATTR] && spec_possible) {
                        if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, spec_from))) {
                            return true;
                        }
                    }
                    break;
                }
                case ',': {  // CSV table
                    if(valid_symbols[TOKEN_CSV_TABLE_BLOCK_MARKER]) {
                        lexer->advance(lexer, false);
                        usize counter = 0;
                        consume('=', lexer, false, &counter, USIZE_MAX);
                        if(counter >= 3 && delimiter_line_ends(lexer)) {
                            if(scanner_is_matching(s, BLOCK_KIND_CSV_TABLE, 0)) {
                                if(scanner_is_matching(s, BLOCK_KIND_CSV_TABLE, counter)) {
                                    lexer->mark_end(lexer);
                                    lexer->result_symbol = TOKEN_CSV_TABLE_BLOCK_MARKER;
                                    scanner_pop(s);
                                    return true;
                                }
                            } else {
                                lexer->mark_end(lexer);
                                lexer->result_symbol = TOKEN_CSV_TABLE_BLOCK_MARKER;
                                scanner_push(s, BLOCK_KIND_CSV_TABLE, counter);
                                return true;
                            }
                        }
                    }
                    break;
                }
                case '|': {  // Table
                    if(valid_symbols[TOKEN_TABLE_BLOCK_MARKER]) {
                        lexer->advance(lexer, false);
                        usize counter = 0;
                        consume('=', lexer, false, &counter, USIZE_MAX);
                        if(counter >= 3 && delimiter_line_ends(lexer)) {
                            if(scanner_is_matching(s, BLOCK_KIND_TABLE, 0)) {
                                if(scanner_is_matching(s, BLOCK_KIND_TABLE, counter)) {
                                    lexer->mark_end(lexer);
                                    lexer->result_symbol = TOKEN_TABLE_BLOCK_MARKER;
                                    scanner_pop(s);
                                    return true;
                                }
                            } else {
                                lexer->mark_end(lexer);
                                lexer->result_symbol = TOKEN_TABLE_BLOCK_MARKER;
                                scanner_push(s, BLOCK_KIND_TABLE, counter);
                                s->header_pending = scan_opens_with_header_row(lexer);
                                return true;
                            }
                        }
                    }
                    break;
                }
                case '!': {  // NTable
                    if(valid_symbols[TOKEN_NTABLE_BLOCK_MARKER]) {
                        lexer->advance(lexer, false);
                        usize equals = 0;
                        consume('=', lexer, false, &equals, USIZE_MAX);
                        // Blanks may follow three or more `=`, not a lone `!`.
                        if(equals >= 3 ? delimiter_line_ends(lexer) : is_newline(lexer->lookahead)) {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = TOKEN_NTABLE_BLOCK_MARKER;
                            return true;
                        }
                    }
                    break;
                }
                case '/': {
                    if(valid_symbols[TOKEN_LINE_COMMENT_MARKER] ||
                       valid_symbols[TOKEN_BLOCK_COMMENT_START_MARKER]) {
                        if(parse_sequence(lexer, "//")) {
                            lexer->mark_end(lexer);
                            // Asciidoctor's CommentLineRx is `//` not followed by another
                            // `/`: `/// x` is text. Only a delimiter line of four or more
                            // slashes is a comment, and it is read below.
                            bool third_slash = lexer->lookahead == '/';
                            if(valid_symbols[TOKEN_BLOCK_COMMENT_START_MARKER]) {
                                // `////` and any longer run of slashes alone on its line. The
                                // token end has to stay after the `//` for the line comment
                                // fallback.
                                usize run = 2 + skip_run(lexer, '/');
                                if(run >= 4 && delimiter_line_ends(lexer)) {
                                    lexer->mark_end(lexer);
                                    scanner_push(s, BLOCK_KIND_COMMENT, run);
                                    lexer->result_symbol = TOKEN_BLOCK_COMMENT_START_MARKER;
                                    return true;
                                }
                            }
                            if(third_slash) {
                                return false;
                            }
                            lexer->result_symbol = TOKEN_LINE_COMMENT_MARKER;
                            return true;
                        }
                    }
                    break;
                }
                case '_': {
                    if(valid_symbols[TOKEN_QUOTED_BLOCK_START_MARKER] || valid_symbols[TOKEN_QUOTED_BLOCK_END_MARKER]) {
                        consume('_', lexer, false, NULL, USIZE_MAX);
                        lexer->mark_end(lexer);
                        usize counter = lexer->get_column(lexer);
                        if(counter >= 4 && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            if(scanner_is_matching(s, BLOCK_KIND_QUOTED, counter)) {
                                scanner_pop(s);
                                lexer->result_symbol = TOKEN_QUOTED_BLOCK_END_MARKER;
                            } else {
                                scanner_push(s, BLOCK_KIND_QUOTED, counter);
                                lexer->result_symbol = TOKEN_QUOTED_BLOCK_START_MARKER;
                            }
                            return true;
                        }
                    }
                    break;
                }
                case '>': {
                    if(valid_symbols[TOKEN_QUOTED_BLOCK_MD_MARKER]) {
                        lexer->advance(lexer, false);
                        lexer->mark_end(lexer);
                        lexer->result_symbol = TOKEN_QUOTED_BLOCK_MD_MARKER;
                        if(is_white_space(lexer->lookahead) || is_eof(lexer) || is_newline(lexer->lookahead)) {
                            return true;
                        }
                    }
                    if(valid_symbols[TOKEN_CELL_ATTR]) {
                        // `>|`, `>.^|`: a right-aligned cell, not a Markdown quote.
                        CellSpecStart from = lexer->get_column(lexer) == 1 ? CELL_SPEC_AFTER_ALIGN : CELL_SPEC_START;
                        if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, from))) {
                            return true;
                        }
                    }
                    break;
                }
                case '+': {
                    lexer->advance(lexer, false);
                    if(lexer->lookahead != '+') {
                        // Only `+` plus blanks can be a continuation. The probe skips the
                        // blanks, so the passthrough probe below, which needs `++++`
                        // right at the line start, must not run after it.
                        if(valid_symbols[TOKEN_LIST_CONTINUATION] && delimiter_line_ends(lexer)) {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = TOKEN_LIST_CONTINUATION;
                            return true;
                        }
                        break;
                    }
                    if(valid_symbols[TOKEN_PASSTHROUGH_BLOCK_MARKER]) {
                        if(parse_sequence(lexer, "+++")) {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = TOKEN_PASSTHROUGH_BLOCK_MARKER;
                            if(delimiter_line_ends(lexer)) {
                                lexer->mark_end(lexer);
                                return true;
                            }
                        }
                    }
                }
            }
        }

        // An indented line right below a term without a definition on its line is
        // the definition, unless it opens a nested list. Like the marker of a literal
        // paragraph, the token takes the indentation.
        if(lexer->get_column(lexer) == 0 && valid_symbols[TOKEN_DLIST_DEF_INDENT] &&
           is_white_space(lexer->lookahead)) {
            skip_white_space(lexer);
            if(!is_new_line(lexer->lookahead) && !is_eof(lexer)) {
                lexer->mark_end(lexer);
                i32 line[PARAGRAPH_PEEK];
                usize len = 0;
                // A longer line is checked on its start, which holds any list marker.
                read_peek_line(lexer, line, &len);
                bool nested_list = is_list_line(line, len) || is_dlist_line(line, len);
                if(!nested_list) {
                    lexer->result_symbol = TOKEN_DLIST_DEF_INDENT;
                    return true;
                }
                if(valid_symbols[TOKEN_IDENT_MARKER]) {
                    lexer->result_symbol = TOKEN_IDENT_MARKER;
                    return true;
                }
                return false;
            }
        }

        if(
            lexer->get_column(lexer) == 0 && valid_symbols[TOKEN_IDENT_MARKER] && is_white_space(lexer->lookahead)
        ) {
            skip_white_space(lexer);
            if(!is_new_line(lexer->lookahead) && !is_eof(lexer)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = TOKEN_IDENT_MARKER;
                return true;
            }
        }

        // Description-list term: the run of text at the start of a line that
        // is terminated by a description marker (`::`/`:::`/`::::`/`;;`
        // followed by whitespace or a line break), e.g. the `CPU` in
        // `CPU:: the brain`.  This is probed last, so every other line-start
        // construct gets first refusal; the emitted token spans from column 0
        // (where the scan began) to just before the delimiter run regardless
        // of how far earlier probes advanced the cursor.  When no marker is
        // found it returns false and the line stays an ordinary paragraph.
        // `^` opens no other line-start construct, so a cell specifier like `^|` would only
        // reach the end-of-scan check after the term probe below has read the whole line.
        // So would the digits of `2+|` where no list label is valid, as after a description
        // list item.
        if(valid_symbols[TOKEN_CELL_ATTR] && lexer->get_column(lexer) == 0 &&
           (lexer->lookahead == '^' || is_ascii_digit(lexer->lookahead))) {
            if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, CELL_SPEC_START))) {
                return true;
            }
        }

        // What the probes above read of the line, as `2+` in `2+:: def`, is term text.
        if(valid_symbols[TOKEN_TERM] && !scanner_is_matching_raw_block(s)) {
            usize term_len = lexer->get_column(lexer);
            while(!is_newline(lexer->lookahead) && !is_eof(lexer)) {
                i32 c = lexer->lookahead;
                if((c == ':' || c == ';') && term_len > 0) {
                    lexer->mark_end(lexer);
                    usize run = 0;
                    while(lexer->lookahead == c) {
                        lexer->advance(lexer, false);
                        ++run;
                    }
                    bool valid_run = (c == ':' && run >= 2 && run <= 4) || (c == ';' && run == 2);
                    if(valid_run && (is_white_space(lexer->lookahead) || is_newline(lexer->lookahead) || is_eof(lexer))) {
                        lexer->result_symbol = TOKEN_TERM;
                        return true;
                    }
                    term_len += run;
                    continue;
                }
                lexer->advance(lexer, false);
                ++term_len;
            }
            return false;
        }
    }

    // Description-list marker: `::`, `:::`, `::::` or `;;`, always followed
    // by whitespace or a line break.  It is only valid once a term has been
    // read, i.e. mid-line, so the column-0 block above is skipped and the
    // lexer sits on the delimiter run.  A run that is not a valid marker
    // (e.g. a lone `:` in a URL or `a::b` without trailing space) returns
    // false so the delimiter falls back to ordinary term text.
    if(valid_symbols[TOKEN_DESCRIPTION_MARKER] &&
       (lexer->lookahead == ':' || lexer->lookahead == ';')) {
        i32 delim = lexer->lookahead;
        usize run = 0;
        while(lexer->lookahead == delim) {
            lexer->advance(lexer, false);
            ++run;
        }
        bool valid_run = (delim == ':' && run >= 2 && run <= 4) || (delim == ';' && run == 2);
        if(valid_run && (is_white_space(lexer->lookahead) || is_newline(lexer->lookahead) || is_eof(lexer))) {
            lexer->mark_end(lexer);
            lexer->result_symbol = TOKEN_DESCRIPTION_MARKER;
            return true;
        }
        return false;
    }

    if(valid_symbols[TOKEN_CALLOUT_MARKER]) {
        parse_sequence(lexer, "#");
        parse_sequence(lexer, "//");
        parse_sequence(lexer, ";;");
        skip_white_space(lexer);

        if(parse_sequence(lexer, "<.>")) {
            lexer->mark_end(lexer);
            if(is_newline(lexer->lookahead)) {
                lexer->result_symbol = TOKEN_CALLOUT_MARKER;
                return true;
            }
        }

        if(parse_number(lexer)) {
            if(lexer->lookahead == '>') {
                lexer->advance(lexer, false);
                lexer->mark_end(lexer);
                if(is_newline(lexer->lookahead)) {
                    lexer->result_symbol = TOKEN_CALLOUT_MARKER;
                    return true;
                }
            }
        }

        if(parse_sequence(lexer, "!--")) {
            if(lexer->lookahead == '.' || parse_number(lexer)) {
                if(parse_sequence(lexer, "-->")) {
                    lexer->mark_end(lexer);
                    if(is_new_line(lexer->lookahead)) {
                        lexer->result_symbol = TOKEN_CALLOUT_MARKER;
                        return true;
                    }
                }
            }
        }
    }

    if(
        start_pos == lexer->get_column(lexer) &&
        valid_symbols[TOKEN_CELL_ATTR]
    ) {
        if(finish_cell_attr(lexer, valid_symbols, scan_cell_spec_from(lexer, CELL_SPEC_START))) {
            return true;
        }
    }

    return false;
}

/// Advance to the end of the current line.
static inline void skip_rest_of_line(TSLexer *lexer) {
    while(!lexer->eof(lexer) && !is_newline(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }
}

/// Whether an id may start with `ch` (Asciidoctor: `[\p{Alpha}_:]`). Any
/// non-ASCII character counts as a letter.
static inline bool is_anchor_id_start(i32 ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_' || ch == ':' || ch > 0x7f;
}

/// Whether an id may continue with `ch` (Asciidoctor: `[\p{Word}\-:.]`).
static inline bool is_anchor_id_char(i32 ch) {
    return is_anchor_id_start(ch) || is_ascii_digit(ch) || ch == '-' || ch == '.';
}

/// With the lexer just past the leading `:`, read the rest of the line and say
/// whether it completes an attribute entry: Asciidoctor's AttributeEntryRx,
/// `:` + optional `!` + a word character + anything but `:` + `:`, then the end
/// of the line or a space or tab before the value.
static inline bool rest_of_line_is_attr_entry(TSLexer *lexer) {
    if(lexer->lookahead == '!') {
        lexer->advance(lexer, false);
    }
    if(!is_word_start(lexer->lookahead) && lexer->lookahead != '_') {
        return false;
    }
    while(!lexer->eof(lexer) && !is_newline(lexer->lookahead) && lexer->lookahead != ':') {
        lexer->advance(lexer, false);
    }
    if(lexer->lookahead != ':') {
        return false;
    }
    lexer->advance(lexer, false);
    return lexer->eof(lexer) || is_newline(lexer->lookahead) || is_white_space(lexer->lookahead);
}

/// With the lexer just past `[[`, read the rest of the line and say whether
/// it completes a block anchor: Asciidoctor's BlockAnchorRx,
/// `[[` + (nothing | id + optional `,` reftext) + `]]` at the end of the line.
/// A reference text holding `]` is not accepted, because the grammar cannot
/// tell it from the closing `]]`.
static inline bool rest_of_line_is_block_anchor(TSLexer *lexer) {
    if(is_anchor_id_start(lexer->lookahead)) {
        while(is_anchor_id_char(lexer->lookahead)) {
            lexer->advance(lexer, false);
        }
        if(lexer->lookahead == ',') {
            lexer->advance(lexer, false);
            while(lexer->lookahead == ' ') {
                lexer->advance(lexer, false);
            }
            usize reftext = 0;
            while(!lexer->eof(lexer) && !is_newline(lexer->lookahead) && lexer->lookahead != ']') {
                lexer->advance(lexer, false);
                reftext++;
            }
            if(reftext == 0) {
                return false;
            }
        }
    }
    if(lexer->lookahead != ']') {
        return false;
    }
    lexer->advance(lexer, false);
    if(lexer->lookahead != ']') {
        return false;
    }
    lexer->advance(lexer, false);
    while(is_white_space(lexer->lookahead)) {  // Asciidoctor strips trailing whitespace
        lexer->advance(lexer, false);
    }
    return lexer->eof(lexer) || is_newline(lexer->lookahead);
}

/// With the lexer just past `[`, read the rest of the line and say whether it
/// is a block attribute list: Asciidoctor's BlockAttributeListRx,
/// `[` + (nothing | a word character or one of `.#%{,"'`, then anything) + `]`
/// at the end of the line. Trailing whitespace is stripped first.
static inline bool rest_of_line_is_attr_list(TSLexer *lexer) {
    i32 first = lexer->lookahead;
    if(!(first == ']' || is_word_start(first) || first == '_' || first == '.' || first == '#' || first == '%' ||
         first == '{' || first == ',' || first == '"' || first == '\'')) {
        return false;
    }
    i32 last = '[';
    while(!lexer->eof(lexer) && !is_newline(lexer->lookahead)) {
        if(!is_white_space(lexer->lookahead)) {
            last = lexer->lookahead;
        }
        lexer->advance(lexer, false);
    }
    return last == ']';
}

/// With the lexer at the end of a block attribute, anchor or title line, skip
/// the rest of the run (more such lines, line comments and blank lines) and
/// return the level (1-5) of the section heading below it, 0 if something
/// else follows, or -1 if nothing does.
///
/// Attribute entries (`:name: value`, with `\` continuation lines) are skipped
/// too, but only a level-0 heading below them counts. Asciidoctor carries the
/// run across entries for every heading level; the grammar does so only for
/// level 0, because the section runs (section_attrs_rules) take no
/// document_attr yet. For any other result behind an entry (a level 1-5
/// heading, other text or the end of input) the result is 0. A block title
/// line that the lookahead skips (before or behind an entry) gives 0 as well,
/// because the document title run cannot hold a block title. A run that starts
/// at a block title gets no doc-title marker anyway (see section_marker).
static inline int peek_heading_level(TSLexer *lexer) {
    bool entry_skipped = false;
    int level = peek_heading_level_in_run(lexer, &entry_skipped);
    if(entry_skipped && level != HEADING_LEVEL_DOC_TITLE) {
        return 0;
    }
    return level;
}

static inline int peek_heading_level_in_run(TSLexer *lexer, bool *entry_skipped) {
    bool title_skipped = false;
    for(;;) {
        if(!skip_line_ending(lexer) || lexer->eof(lexer)) {
            return -1;
        }
        i32 c = lexer->lookahead;
        if(is_newline(c)) {
            continue;
        }
        if(c == '=' || c == '#') {
            int run = 0;
            while(lexer->lookahead == c) {
                lexer->advance(lexer, false);
                run++;
            }
            if(run == 1 && is_white_space(lexer->lookahead)) {
                return heading_text_follows(lexer) ? HEADING_LEVEL_DOC_TITLE : 0;
            }
            // `====` and longer with only blanks behind it is a delimiter line, not a heading.
            bool blank_follows = is_white_space(lexer->lookahead);
            if(c == '=' && run >= 4 && delimiter_line_ends(lexer)) {
                return 0;
            }
            return run >= 2 && run <= 6 && blank_follows && heading_text_follows(lexer) ? run - 1 : 0;
        }
        if(c == '[') {
            lexer->advance(lexer, false);
            if(lexer->lookahead == '[') {
                lexer->advance(lexer, false);
                if(!rest_of_line_is_block_anchor(lexer)) {
                    return 0;
                }
                continue;
            }
            if(!rest_of_line_is_attr_list(lexer)) {
                return 0;
            }
            continue;
        }
        if(c == ':') {
            lexer->advance(lexer, false);
            if(title_skipped || !rest_of_line_is_attr_entry(lexer)) {
                return 0;
            }
            // A value line ending in a backslash goes on in the next line.
            for(;;) {
                i32 last = 0;
                while(!lexer->eof(lexer) && !is_newline(lexer->lookahead)) {
                    last = lexer->lookahead;
                    lexer->advance(lexer, false);
                }
                if(last != '\\' || !skip_line_ending(lexer)) {
                    break;
                }
            }
            *entry_skipped = true;
            continue;
        }
        if(c == '.') {
            // A block title, not a list item, literal block or a lone dot.
            if(*entry_skipped) {
                return 0;
            }
            lexer->advance(lexer, false);
            if(lexer->eof(lexer) || lexer->lookahead == '.' || is_white_space(lexer->lookahead) ||
               is_newline(lexer->lookahead)) {
                return 0;
            }
            skip_rest_of_line(lexer);
            title_skipped = true;
            continue;
        }
        if(c == '/') {
            // A line comment or a block comment.
            lexer->advance(lexer, false);
            if(lexer->lookahead != '/') {
                return 0;
            }
            lexer->advance(lexer, false);
            if(lexer->lookahead == '/') {
                if(!skip_block_comment(lexer)) {
                    return 0;
                }
                continue;
            }
            skip_rest_of_line(lexer);
            continue;
        }
        return 0;
    }
}

/// With the lexer after the first `//` of a line, skip a block comment as the
/// grammar reads it (lines of four or more `/` around the body, the closing line
/// repeating the opener's slashes) and stop at the end of its closing line. False
/// if the line opens no block comment or nothing closes it.
static inline bool skip_block_comment(TSLexer *lexer) {
    usize open = 2 + skip_run(lexer, '/');
    if(open < 4 || !delimiter_line_ends(lexer)) {
        return false;
    }
    while(skip_line_ending(lexer) && !lexer->eof(lexer)) {
        usize run = skip_run(lexer, '/');
        if(run == open && delimiter_line_ends(lexer)) {
            return true;
        }
        skip_rest_of_line(lexer);
    }
    return false;
}

/// The level-tagged variant of a run's first marker for a heading of `level`,
/// when the parser can take it here, otherwise the plain `fallback` marker.
static inline TokenType section_marker(const bool *valid_symbols, TokenType first, int level, TokenType fallback) {
    if(level >= 1 && level <= 5 && valid_symbols[first + level - 1]) {
        return first + level - 1;
    }
    // A level-0 heading takes no block title above it, so only an attribute
    // or anchor line has a variant for it.
    if(level == HEADING_LEVEL_DOC_TITLE) {
        TokenType doc_title = first == TOKEN_SECTION_ATTR_MARKER_1     ? TOKEN_DOC_TITLE_ATTR_MARKER
                              : first == TOKEN_SECTION_ANCHOR_MARKER_1 ? TOKEN_DOC_TITLE_ANCHOR_MARKER
                                                                       : fallback;
        if(valid_symbols[doc_title]) {
            return doc_title;
        }
    }
    return fallback;
}

/// `dot_read` reports whether the `.` after the label was consumed, which a caller reading the
/// line on as a cell specifier needs when the marker turns out not to be one.
bool parse_ordered_marker(TSLexer *lexer, bool *dot_read) {
    *dot_read = false;
    if(lexer->get_column(lexer) != 0) {
        return false;
    }

    if(is_ascii_digit(lexer->lookahead)) {
        while(is_ascii_digit(lexer->lookahead)) {
            lexer->advance(lexer, false);
        }
        lexer->result_symbol = TOKEN_LIST_MARKER_DIGIT;
    } else if(is_ascii_alpha_lower(lexer->lookahead)) {
        lexer->result_symbol = TOKEN_LIST_MARKER_ALPHA;
        lexer->advance(lexer, false);
    } else if(is_geek_lower(lexer->lookahead)) {
        lexer->result_symbol = TOKEN_LIST_MARKER_GEEK;
        lexer->advance(lexer, false);
    } else {
        return false;
    }

    if(lexer->lookahead != '.') {
        return false;
    }
    lexer->advance(lexer, false);
    *dot_read = true;
    if(!is_white_space(lexer->lookahead)) {
        return false;
    }
    lexer->mark_end(lexer);
    return true;
}

static inline bool is_white_space(i32 ch) {
    return ch == ' ' || ch == '\t';
}

static inline bool is_ascii_digit(i32 ch) {
    return ch >= '0' && ch <= '9';
}

static inline bool is_ascii_alpha_lower(i32 ch) {
    return ch >= 'a' && ch <= 'z';
}

static inline bool is_geek_lower(i32 ch) {
    return ch >= 945 && ch <= 969;
}

static inline bool parse_breaks(char start, TSLexer *lexer) {
    i32 counter = 0;

    while(lexer->lookahead == start) {
        lexer->advance(lexer, false);
        skip_white_space(lexer);
        ++counter;
    }

    lexer->mark_end(lexer);

    return counter >= 3 && is_newline(lexer->lookahead);
}

static inline bool skip_white_space(TSLexer *lexer) {
    bool has_skiped = false;
    while(is_white_space(lexer->lookahead)) {
        lexer->advance(lexer, false);
        has_skiped = true;
    }

    return has_skiped;
}

/// With the lexer behind a delimiter run, whether only blanks remain up to the line end or the
/// end of the input, as Asciidoctor allows after a block delimiter. The blanks are consumed, so
/// the caller marks the token end afterwards to keep them in the delimiter, and reads what it
/// needs of the character after the run beforehand.
static inline bool delimiter_line_ends(TSLexer *lexer) {
    skip_white_space(lexer);
    return is_newline(lexer->lookahead) || is_eof(lexer);
}

/// Advance over a run of `ch` and return its length. Unlike consume() it never moves the
/// token end, which the callers set themselves.
static inline usize skip_run(TSLexer *lexer, i32 ch) {
    usize run = 0;
    while(lexer->lookahead == ch) {
        lexer->advance(lexer, false);
        ++run;
    }
    return run;
}

/// With the lexer behind a heading marker run, whether title text follows on the line. A
/// marker with only blanks behind it is a paragraph for Asciidoctor, not a heading.
static inline bool heading_text_follows(TSLexer *lexer) {
    skip_white_space(lexer);
    return !is_newline(lexer->lookahead) && !is_eof(lexer);
}

static inline bool is_newline(i32 ch) {
    return ch == '\r' || ch == '\n';
}

/// Consume one line ending, if there is one.
static inline bool skip_line_ending(TSLexer *lexer) {
    if(lexer->lookahead != '\r' && lexer->lookahead != '\n') {
        return false;
    }
    if(lexer->lookahead == '\r') {
        lexer->advance(lexer, false);
    }
    if(lexer->lookahead == '\n') {
        lexer->advance(lexer, false);
    }
    return true;
}

/// AsciiDoc promotes a table's first line to its header row when a blank line follows it and
/// the first line after the gap opens a new cell.
///
/// Called with the lexer sitting on the line ending of an opening `|===`, whose token has
/// already been marked, so everything read here is lookahead and widens nothing.
static inline bool scan_opens_with_header_row(TSLexer *lexer) {
    if(!skip_line_ending(lexer)) {
        return false;
    }

    // The line has to be cells, not the delimiter closing an empty table, which a blank
    // line may equally well follow.
    bool closes_the_table = lexer->lookahead == '|';
    usize delimiter_run = 0;

    bool first_line_has_content = false;
    while(!is_eof(lexer) && !is_newline(lexer->lookahead)) {
        first_line_has_content = true;
        if(closes_the_table && !is_white_space(lexer->lookahead)) {
            if(lexer->lookahead == '=' && delimiter_run < USIZE_MAX) {
                ++delimiter_run;
            } else if(delimiter_run > 0) {
                closes_the_table = false;
            }
        }
        lexer->advance(lexer, false);
    }
    if(!first_line_has_content || (closes_the_table && delimiter_run >= 3)) {
        return false;
    }
    if(!skip_line_ending(lexer)) {
        return false;
    }

    while(is_white_space(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }
    if(!is_newline(lexer->lookahead)) {
        return false;
    }

    // Asciidoctor drops the header again when the first line after the gap continues the
    // first row's last cell instead of opening a new one: `a|` followed by a blank line and
    // a paragraph is one AsciiDoc cell, not a header row.  Line comments are skipped, as
    // Asciidoctor drops them from a table before reading its cells.
    for(;;) {
        while(is_white_space(lexer->lookahead)) {
            lexer->advance(lexer, false);
        }
        if(skip_line_ending(lexer)) {
            continue;
        }
        if(lexer->lookahead != '/') {
            break;
        }
        lexer->advance(lexer, false);
        if(lexer->lookahead != '/') {
            return false;
        }
        lexer->advance(lexer, false);
        if(lexer->lookahead == '/') {
            return false;
        }
        skip_rest_of_line(lexer);
    }
    if(is_eof(lexer)) {
        return true;
    }
    return scan_cell_spec_from(lexer, CELL_SPEC_START) >= 0 && lexer->lookahead == '|';
}

/// A block macro is a whole line `name::target[attrs]`, close to how Asciidoctor matches it: the
/// target neither starts with a space nor has one directly before the first `[`, and the line ends
/// with the `]` that closes the attribute list.  Any other line is paragraph text, so a macro still
/// being typed does not open a block that never closes.
///
/// Called with the lexer past the colons after the name, which has been marked, so everything read
/// here is lookahead and widens nothing.  `target_started` says the colon run was longer than
/// `::`, so the target already began with a `:` and may be followed by a space.
static inline bool scan_rest_is_block_macro(TSLexer *lexer, bool target_started) {
    if(!target_started && is_white_space(lexer->lookahead)) {
        return false;
    }

    bool seen_open = false;
    i32 prev = 0;
    i32 last = 0;
    while(!is_eof(lexer) && !is_newline(lexer->lookahead)) {
        i32 ch = lexer->lookahead;
        if(ch == '[' && !seen_open) {
            if(is_white_space(prev)) {
                return false;
            }
            seen_open = true;
        }
        if(!is_white_space(ch)) {
            last = ch;
        }
        prev = ch;
        lexer->advance(lexer, false);
    }
    return seen_open && last == ']';
}

static inline bool is_eof(TSLexer *lexer) {
    return lexer->eof(lexer);
}

static inline bool is_new_line(i32 ch) {
    return ch == '\r' || ch == '\n';
}

static inline bool consume(i32 ch, TSLexer *lexer, bool skip_space, usize *counter, usize max) {
    bool has_space = false;
    if(skip_space) {
        has_space |= skip_white_space(lexer);
    }

    while(lexer->lookahead == ch) {
        lexer->advance(lexer, false);
        if(skip_space) {
            has_space |= skip_white_space(lexer);
        }
        --max;
        if(counter != NULL) {
            *counter += 1;
        }
        if(max == 0) {
            break;
        }
    }

    lexer->mark_end(lexer);
    return has_space;
}

static inline bool parse_sequence_impl(TSLexer *lexer, char const *sequence, usize len) {
    usize pos = 0;

    while(pos < len) {
        if(lexer->lookahead != sequence[pos]) {
            return false;
        }

        lexer->advance(lexer, false);
        ++pos;
    }

    return true;
}

static inline bool parse_number(TSLexer *lexer) {
    bool has_number = false;
    while(is_ascii_digit(lexer->lookahead)) {
        lexer->advance(lexer, false);
        has_number = true;
    }
    return has_number;
}

static inline bool is_cell_align(i32 ch) {
    return ch == '<' || ch == '^' || ch == '>';
}

/// A cell specifier as Asciidoctor's `CellSpecStartRx` reads it, in this order and each part
/// optional: a span or duplication factor (`2+`, `.3+`, `2.3+`, `2.+`, `3*`), an alignment
/// (`<`, `^.>`, `<.`, `.^`), a style letter (any of `a`-`z`; unknown styles are ignored but
/// still mark a cell).  Returns -1 if what was read cannot be a specifier, 0 if nothing was
/// read, 1 if a non-empty specifier was read; the caller checks for the `|` that must follow.
///
/// `from` says how much of the specifier a line-start check has already consumed before its
/// own token failed, so that a line such as `2+|`, `.2+|` or `>|` still opens a cell.
static inline int scan_cell_spec_from(TSLexer *lexer, CellSpecStart from) {
    bool read = false;
    bool digits = false;
    bool dot = false;
    bool align_open = false;  // one alignment character read; `.` may follow
    bool align_dot = false;   // `<.` read; a second alignment character may follow
    bool align_done = false;
    switch(from) {
        case CELL_SPEC_START:
            digits = parse_number(lexer);
            if(lexer->lookahead == '.') {
                lexer->advance(lexer, false);
                dot = true;
                digits = parse_number(lexer) || digits;
            }
            break;
        case CELL_SPEC_AFTER_DIGITS:
            digits = true;
            if(lexer->lookahead == '.') {
                lexer->advance(lexer, false);
                dot = true;
                parse_number(lexer);
            }
            break;
        case CELL_SPEC_AFTER_DIGITS_DOT:
            digits = true;
            dot = true;
            parse_number(lexer);
            break;
        case CELL_SPEC_AFTER_DOT:
            dot = true;
            digits = parse_number(lexer);
            break;
        case CELL_SPEC_AFTER_ALIGN:
            read = align_open = true;
            break;
        case CELL_SPEC_AFTER_ALIGN_DOT:
            read = align_dot = true;
            break;
        case CELL_SPEC_AFTER_ALIGNMENT:
            read = align_done = true;
            break;
    }

    if(!align_open && !align_dot && !align_done) {
        if(digits) {
            if(lexer->lookahead != '+' && lexer->lookahead != '*') {
                return -1;
            }
            lexer->advance(lexer, false);
            read = true;
            dot = false;
        }
        if(dot) {
            // A `.` that began no span begins a vertical alignment, as in `.^`.
            if(!is_cell_align(lexer->lookahead)) {
                return -1;
            }
            lexer->advance(lexer, false);
            read = true;
        } else if(is_cell_align(lexer->lookahead)) {
            lexer->advance(lexer, false);
            read = align_open = true;
        } else if(lexer->lookahead == '.') {
            lexer->advance(lexer, false);
            if(!is_cell_align(lexer->lookahead)) {
                return -1;
            }
            lexer->advance(lexer, false);
            read = true;
        }
    }
    if(align_open && lexer->lookahead == '.') {
        lexer->advance(lexer, false);
        align_dot = true;
    }
    if(align_dot && is_cell_align(lexer->lookahead)) {
        lexer->advance(lexer, false);
    }

    if(is_ascii_alpha_lower(lexer->lookahead)) {
        lexer->advance(lexer, false);
        read = true;
    }
    return read ? 1 : 0;
}

/// Ends a `TOKEN_CELL_ATTR` here if `spec` read a specifier and the separator of the table it
/// sits in follows: `|`, or `!` in a nested table.  Inside a `|===` cell, where the closing
/// `|===` is valid, `x!` is text; inside a `!===` table, where only its own `!===` closes, so is
/// `x|`.  Where neither marker tells (a header row, error recovery) both separators count.
static inline bool finish_cell_attr(TSLexer *lexer, const bool *valid_symbols, int spec) {
    bool in_psv = valid_symbols[TOKEN_TABLE_BLOCK_MARKER];
    bool in_nested = valid_symbols[TOKEN_NTABLE_BLOCK_MARKER] && !in_psv;
    if(spec > 0 && ((lexer->lookahead == '|' && !in_nested) || (lexer->lookahead == '!' && !in_psv))) {
        lexer->mark_end(lexer);
        lexer->result_symbol = TOKEN_CELL_ATTR;
        return true;
    }
    return false;
}

/// Whether a table is on top of the stack and the parser can end it here; `marker` gets the
/// token that ends it.  A table nothing has closed ends, with an end marker of no width, before
/// a section title and before the closing line of an example block around it.  A table holds no
/// section, so a title shows where its closing line is missing.  Asciidoctor instead reads on to
/// the next line with the table's delimiter, across titles, or to the end of the input.  Left to
/// error recovery, the table stayed on the stack, so the next table opener of another length read
/// as text, and an example block around the table turned it into an ERROR.
static inline bool open_table_end(Scanner const *self, const bool *valid_symbols, TokenType *marker) {
    Node const *top = scanner_top(self);
    if(top == NULL) {
        return false;
    }
    switch(top->kind) {
        case BLOCK_KIND_TABLE: *marker = TOKEN_TABLE_BLOCK_MARKER; break;
        case BLOCK_KIND_CSV_TABLE: *marker = TOKEN_CSV_TABLE_BLOCK_MARKER; break;
        case BLOCK_KIND_DSV_TABLE: *marker = TOKEN_DSV_TABLE_BLOCK_MARKER; break;
        default: return false;
    }
    return valid_symbols[*marker];
}

/// Whether a section title can start here, as at the start of an `a` cell, where it is content
/// of the cell and no reason to end the table.
static inline bool title_valid(const bool *valid_symbols) {
    for(int level = TOKEN_TITLE_H0_MARKER; level <= TOKEN_TITLE_H5_MARKER; level++) {
        if(valid_symbols[level]) {
            return true;
        }
    }
    return false;
}

/// Ends the table on top of the stack with `marker`, whose end the caller has set at the line start.
static inline bool end_open_table(Scanner *self, TSLexer *lexer, TokenType marker) {
    scanner_pop(self);
    lexer->result_symbol = marker;
    return true;
}

/// Whether a block of `kind` and `counter` is open below the top of the stack.
static inline bool scanner_encloses(Scanner const *self, BlockKind kind, usize counter) {
    for(usize i = 0; i + 1 < self->len; i++) {
        if(self->buffer[i].kind == kind && self->buffer[i].counter == counter) {
            return true;
        }
    }
    return false;
}

/// With the lexer at a line ending inside the table on top of the stack: whether block attribute
/// or anchor lines follow it, after any blank lines, then a section title.  The table ends
/// before the line ending then, so the attribute
/// lines go with the title instead of turning the table into an ERROR.  In a CSV or DSV table
/// this is only asked at a blank line: a line there is a record, whatever it holds.
static inline bool table_ends_before_title_attrs(Scanner const *self, TSLexer *lexer) {
    while(is_newline(lexer->lookahead)) {
        skip_line_ending(lexer);
    }
    if(lexer->lookahead != '[') {
        return false;
    }
    lexer->advance(lexer, false);
    if(lexer->lookahead == '[') {
        lexer->advance(lexer, false);
        if(!rest_of_line_is_block_anchor(lexer)) {
            return false;
        }
    } else if(!rest_of_line_is_attr_list(lexer)) {
        return false;
    }
    return peek_heading_level(lexer) > 0;
}

static inline bool scanner_is_matching(Scanner const *self, BlockKind kind, usize counter) {
    Node *top = scanner_top(self);
    if(!top) {
        return false;
    }

    if(counter == 0) {
        return top->kind == kind;
    }
    return top->kind == kind && top->counter == counter;
}
/// Whether a `|===` table is open, at any depth of the blocks opened inside its cells.
static inline bool scanner_in_table(Scanner const *self) {
    for(usize i = 0; i < self->len; i++) {
        if(self->buffer[i].kind == BLOCK_KIND_TABLE) {
            return true;
        }
    }
    return false;
}
static inline Result scanner_serialize(Scanner const *self, QuickBuffer *qb) {
    Result ret = RESULT_OK;

    ret &= quick_buffer_write_usize(qb, self->len);
    ret &= quick_buffer_extend_bytes(qb, self->buffer, sizeof(Node) * self->len);
    ret &= quick_buffer_write_usize(qb, self->header_pending ? 1 : 0);

    return ret;
}

static inline Result scanner_deserialize(Scanner *self, QuickBuffer *qb) {
    Result ret = RESULT_OK;

    usize len = 0;
    ret &= quick_buffer_read_usize(qb, &len);
    if(self->capacity < len) {
        self->buffer = ts_realloc(self->buffer, len * sizeof(Node));
        self->capacity = len;
    }
    self->len = len;
    ret &= quick_buffer_read_bytes(qb, self->buffer, len * sizeof(Node));

    usize header_pending = 0;
    ret &= quick_buffer_read_usize(qb, &header_pending);
    self->header_pending = header_pending != 0;

    return ret;
}

static inline bool scanner_pop_kind(Scanner *self, BlockKind kind, usize counter) {
    if(scanner_is_matching(self, kind, counter)) {
        scanner_pop(self);
        return true;
    }

    return false;
}

static inline void scanner_pop(Scanner *self) {
    if(self->len == 0) {
        return;
    }
    self->len -= 1;
}

static inline void scanner_push(Scanner *self, BlockKind kind, usize counter) {
    const usize BUFFER_SIZE = TREE_SITTER_SERIALIZATION_BUFFER_SIZE - sizeof(usize);

    if(self->len == self->capacity) {
        usize grow_counter = BUFFER_SIZE / sizeof(Node) - self->capacity;
        if(grow_counter == 0) {
            return;
        }
        if(LIST_GROW_SIZE < grow_counter) {
            grow_counter = LIST_GROW_SIZE;
        }

        self->capacity = self->capacity + grow_counter;
        self->buffer = ts_realloc(self->buffer, sizeof(Node) * self->capacity);
    }

    Node *top = &(self->buffer[self->len++]);
    top->kind = kind;
    top->counter = counter;
}

static inline void scanner_init(Scanner *self) {
    bzero(self, sizeof(Scanner));
    self->buffer = ts_malloc(LIST_INIT_SIZE * sizeof(Node));
    self->capacity = LIST_INIT_SIZE;
}

static inline void scanner_free(Scanner *self) {
    ts_free(self->buffer);
    bzero(self, sizeof(Scanner));
}

static inline bool scanner_is_matching_raw_block(Scanner *self) {
    return scanner_is_matching(self, BLOCK_KIND_LISTING, 0) ||
           scanner_is_matching(self, BLOCK_KIND_FENCED, 0) ||
           scanner_is_matching(self, BLOCK_KIND_LITERAL, 0);
}

static inline Node *scanner_top(Scanner const *self) {
    if(self->len == 0) {
        return NULL;
    }

    return &(self->buffer[self->len - 1]);
}

/// Whether `ch` can begin a word: an ASCII letter or digit, or any non-ASCII
/// character, which covers letters in other scripts.
static inline bool is_word_start(i32 ch) {
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || is_ascii_digit(ch) ||
           ch > 0x7f;
}

/// Reads the line the lexer is on, which the caller has already marked as lookahead,
/// into `line`, which holds `PARAGRAPH_PEEK` characters. Says false for a longer line.
static inline bool read_peek_line(TSLexer *lexer, i32 *line, usize *len) {
    *len = 0;
    while(!lexer->eof(lexer) && !is_newline(lexer->lookahead)) {
        if(*len == PARAGRAPH_PEEK) {
            return false;
        }
        line[(*len)++] = lexer->lookahead;
        lexer->advance(lexer, false);
    }
    return true;
}

/// Whether `line` is exactly two hyphens, a space and then text: the attribution
/// line of a quoted paragraph (`-- Someone`).
static inline bool is_attribution_line(i32 const *line, usize len) {
    return len > 3 && line[0] == '-' && line[1] == '-' && line[2] == ' ' &&
           is_hyphen_text_line(line, len);
}

/// Whether an unindented `line` opens a list item: the list part of
/// Asciidoctor's AnyListRx (`-`, `*`…, `.`…, `•`, `1.`, `a.`, `iv)` or a
/// callout `<1>`, then a blank), plus this grammar's own Greek marker (`α.`).
static inline bool is_list_line(i32 const *line, usize len) {
    usize i = 0;
    if(len == 0) {
        return false;
    }
    if(is_geek_lower(line[0]) && len > 2 && line[1] == '.' && is_white_space(line[2])) {
        return true;
    }
    if(line[0] == '-' || line[0] == 0x2022) {
        i = 1;
    } else if(line[0] == '*' || line[0] == '.') {
        while(i < len && line[i] == line[0]) {
            i++;
        }
    } else if(line[0] == '<') {
        i = 1;
        if(i < len && line[i] == '.') {
            i++;
        } else {
            while(i < len && is_ascii_digit(line[i])) {
                i++;
            }
            if(i == 1) {
                return false;
            }
        }
        if(i >= len || line[i] != '>') {
            return false;
        }
        i++;
    } else {
        bool digits = true, roman = true;
        while(i < len && line[i] < 0x80 && is_word_start(line[i])) {
            i32 c = line[i];
            digits = digits && is_ascii_digit(c);
            roman = roman && (c == 'I' || c == 'V' || c == 'X' || c == 'i' || c == 'v' || c == 'x');
            i++;
        }
        if(i == 0 || i >= len) {
            return false;
        }
        bool letter = i == 1 && !digits;
        if(line[i] == '.' && (digits || letter)) {
            i++;
        } else if(line[i] == ')' && roman) {
            i++;
        } else {
            return false;
        }
    }
    if(i >= len || !is_white_space(line[i])) {
        return false;
    }
    // A run of four or more with nothing but blanks behind it is a delimiter line with
    // trailing blanks, as `****  ` closing a sidebar, not a list item.
    usize run = i;
    while(i < len && is_white_space(line[i])) {
        i++;
    }
    return i < len || run < 4 || (line[0] != '*' && line[0] != '.');
}

/// Whether an unindented `line` is a description list term: the description
/// list part of Asciidoctor's AnyListRx, a term followed by `::`, `:::`,
/// `::::` or `;;` and then a blank or the end of the line. A line comment is
/// not a term.
static inline bool is_dlist_line(i32 const *line, usize len) {
    if(len >= 3 && line[0] == '/' && line[1] == '/' && line[2] != '/') {
        return false;
    }
    if(len == 2 && line[0] == '/' && line[1] == '/') {
        return false;
    }
    // The delimiter needs at least one character of term before it.
    for(usize i = 2; i < len; i++) {
        i32 c = line[i];
        if((c != ':' && c != ';') || line[i - 1] != c) {
            continue;
        }
        usize j = i + 1;
        if(c == ':') {
            while(j < len && j - i < 3 && line[j] == ':') {
                j++;
            }
        }
        if(j == len || is_white_space(line[j])) {
            return true;
        }
    }
    return false;
}

/// Whether `line` is two or more hyphens, a blank and then text, such as `-- v`.
/// Asciidoctor reads it as text, as only a single hyphen opens an item.  A run
/// with nothing but blanks behind it is a delimiter line.
static inline bool is_hyphen_text_line(i32 const *line, usize len) {
    usize i = 0;
    while(i < len && line[i] == '-') {
        i++;
    }
    if(i < 2 || i >= len || !is_white_space(line[i])) {
        return false;
    }
    while(i < len && is_white_space(line[i])) {
        i++;
    }
    return i < len;
}

/// Conservative: a line is prose only when nothing about it could open a block.
/// Asciidoctor does not end a paragraph at a list or description list line,
/// so those join the paragraph, unless the paragraph is attached to a list
/// item (`in_list`), where such a line starts the next item.  A line of
/// hyphens and text (`---- v`) is prose everywhere; the attribution line
/// (`-- v`) is taken before this check.  In a table
/// (`in_table`) a line opening the next cell is no prose either, as
/// Asciidoctor splits a table into cells before it reads their content.
static inline bool is_prose_line(i32 const *line, usize len, bool in_list, bool in_table) {
    if(len == 0) {
        return false;
    }

    // Indented: Asciidoctor reads the line as text of the open paragraph or item,
    // as a literal paragraph opens only after a blank line. Only an indented list
    // line in a list and an indented cell start in a table end the text.
    if(is_white_space(line[0])) {
        usize i = 0;
        while(i < len && is_white_space(line[i])) {
            i++;
        }
        if(i == len) {
            return false;
        }
        if(in_list && (is_list_line(line + i, len - i) || is_dlist_line(line + i, len - i))) {
            return false;
        }
        return !(in_table && (line[i] == '|' || is_cell_start_line(line + i, len - i)));
    }

    if(in_table && is_cell_start_line(line, len)) {
        return false;
    }

    if(is_list_line(line, len) || is_dlist_line(line, len)) {
        return !in_list;
    }

    if(is_hyphen_text_line(line, len)) {
        return true;
    }

    // Three or more slashes: text, unless the line is a comment delimiter
    // (four or more slashes alone on the line). `//` itself is a comment.
    if(len >= 3 && line[0] == '/' && line[1] == '/' && line[2] == '/') {
        usize i = 0;
        while(i < len && line[i] == '/') {
            i++;
        }
        while(i < len && is_white_space(line[i])) {
            i++;
        }
        return i < len || len < 4 || line[3] != '/';
    }

    // A colon line, an attribute entry such as `:name: value` included, is text:
    // Asciidoctor reads an entry only where a block may start, not inside a
    // paragraph or the text of an item.
    if(line[0] == ':') {
        return true;
    }

    // Opening with a marker character (`*`, `.`, `[`, `=`, `|`, …).
    if(!is_word_start(line[0])) {
        return false;
    }

    // An admonition label: `NOTE:` and the like.
    static char const *const labels[] = {"NOTE", "TIP", "IMPORTANT", "CAUTION", "WARNING"};
    for(usize l = 0; l < sizeof(labels) / sizeof(labels[0]); l++) {
        usize n = strlen(labels[l]);
        if(len > n && line[n] == ':') {
            usize i = 0;
            while(i < n && line[i] == (i32)labels[l][i]) {
                i++;
            }
            if(i == n) {
                return false;
            }
        }
    }

    // A block macro (`image::x[]`) or preprocessor directive (`ifdef::x[]`) ends the
    // paragraph; any other doubled `:` or `;`, as in `std::vector`, is prose.
    return !is_block_macro_line(line, len);
}

/// Whether an unindented `line` opens a table cell: a non-empty cell specifier as
/// Asciidoctor's CellSpecStartRx reads it, directly followed by `|`.  A line opening
/// with `|` itself never reaches this check.
static inline bool is_cell_start_line(i32 const *line, usize len) {
    usize i = 0;
    // Span or duplication factor: `2+`, `2.3+`, `.3+`, `2.+`, `3*`.
    usize j = 0;
    bool digits = false;
    while(j < len && is_ascii_digit(line[j])) {
        j++;
        digits = true;
    }
    if(j < len && line[j] == '.') {
        j++;
        while(j < len && is_ascii_digit(line[j])) {
            j++;
            digits = true;
        }
    }
    if(digits && j < len && (line[j] == '+' || line[j] == '*')) {
        i = j + 1;
    }
    // Alignment: `<`, `<.`, `<.^`, `.^`.
    if(i < len && is_cell_align(line[i])) {
        i++;
        if(i < len && line[i] == '.') {
            i++;
            if(i < len && is_cell_align(line[i])) {
                i++;
            }
        }
    } else if(i + 1 < len && line[i] == '.' && is_cell_align(line[i + 1])) {
        i += 2;
    }
    // Style.
    if(i < len && is_ascii_alpha_lower(line[i])) {
        i++;
    }
    return i > 0 && i < len && line[i] == '|';
}

/// Whether `line` has the shape the scanner accepts as a block macro: a lowercase name, a run
/// of two or more colons, then what `scan_rest_is_block_macro` accepts as target and
/// attribute list.
static inline bool is_block_macro_line(i32 const *line, usize len) {
    usize i = 0;
    while(i < len && is_ascii_alpha_lower(line[i])) {
        i++;
    }
    usize colons = 0;
    while(i + colons < len && line[i + colons] == ':') {
        colons++;
    }
    if(i == 0 || colons < 2) {
        return false;
    }
    i += colons;
    if(colons == 2 && i < len && is_white_space(line[i])) {
        return false;
    }
    bool seen_open = false;
    i32 prev = 0;
    i32 last = 0;
    for(; i < len; i++) {
        if(line[i] == '[' && !seen_open) {
            if(is_white_space(prev)) {
                return false;
            }
            seen_open = true;
        }
        if(!is_white_space(line[i])) {
            last = line[i];
        }
        prev = line[i];
    }
    return seen_open && last == ']';
}
