#pragma once

#include "../tree_sitter/parser.h"
#include "base_types.h"

typedef enum TokenType {
    TOKEN_TYPE_EOF,
    TOKEN_TITLE_H0_MARKER,
    TOKEN_TITLE_H1_MARKER,
    TOKEN_TITLE_H2_MARKER,
    TOKEN_TITLE_H3_MARKER,
    TOKEN_TITLE_H4_MARKER,
    TOKEN_TITLE_H5_MARKER,
    TOKEN_LIST_MARKER_STAR,
    TOKEN_LIST_MARKER_HYPHEN,
    TOKEN_LIST_MARKER_DOT,
    TOKEN_LIST_MARKER_DIGIT,
    TOKEN_LIST_MARKER_GEEK,
    TOKEN_LIST_MARKER_ALPHA,
    TOKEN_DOCUMENT_ATTR_MARKER,
    TOKEN_ELEMENT_ATTR_MARKER,
    TOKEN_BLOCK_TITLE_MARKER,
    TOKEN_BREAKS_MARKS,
    TOKEN_TABLE_BLOCK_MARKER,
    TOKEN_NTABLE_BLOCK_MARKER,
    TOKEN_CELL_ATTR,
    TOKEN_DELIMITED_BLOCK_START_MARKER,
    TOKEN_DELIMITED_BLOCK_END_MARKER,
    TOKEN_LISTING_BLOCK_START_MARKER,
    TOKEN_LISTING_BLOCK_END_MARKER,
    TOKEN_LITERAL_BLOCK_MARKER,
    TOKEN_QUOTED_BLOCK_START_MARKER,
    TOKEN_QUOTED_BLOCK_END_MARKER,
    TOKEN_QUOTED_BLOCK_MD_MARKER,
    TOKEN_QUOTED_PARAGRAPH_MARKER,
    TOKEN_OPEN_BLOCK_MARKER,
    TOKEN_PASSTHROUGH_BLOCK_MARKER,
    TOKEN_BLOCK_MACRO_NAME,
    TOKEN_CALLOUT_MARKER,
    TOKEN_CALLOUT_LIST_MARKER,
    TOKEN_LINE_COMMENT_MARKER,
    TOKEN_BLOCK_COMMENT_START_MARKER,
    TOKEN_BLOCK_COMMENT_END_MARKER,

    TOKEN_ADMONITION_NOTE,
    TOKEN_ADMONITION_TIP,
    TOKEN_ADMONITION_IMPORTANT,
    TOKEN_ADMONITION_CAUTION,
    TOKEN_ADMONITION_WARNING,
    TOKEN_IDENT_MARKER,
    TOKEN_LIST_CONTINUATION,
    TOKEN_SIDEBAR_BLOCK_START_MARKER,
    TOKEN_SIDEBAR_BLOCK_END_MARKER,
    TOKEN_CSV_TABLE_BLOCK_MARKER,
    TOKEN_DSV_TABLE_BLOCK_MARKER,
    TOKEN_TERM,
    TOKEN_DESCRIPTION_MARKER,
    TOKEN_TABLE_HEADER_START,
    TOKEN_PARAGRAPH_SOFT_BREAK,
    TOKEN_LIST_PARAGRAPH_SOFT_BREAK,
    TOKEN_BLOCK_ANCHOR_MARKER,
    TOKEN_SECTION_ATTR_MARKER_1,
    TOKEN_SECTION_ATTR_MARKER_2,
    TOKEN_SECTION_ATTR_MARKER_3,
    TOKEN_SECTION_ATTR_MARKER_4,
    TOKEN_SECTION_ATTR_MARKER_5,
    TOKEN_SECTION_TITLE_MARKER_1,
    TOKEN_SECTION_TITLE_MARKER_2,
    TOKEN_SECTION_TITLE_MARKER_3,
    TOKEN_SECTION_TITLE_MARKER_4,
    TOKEN_SECTION_TITLE_MARKER_5,
    TOKEN_SECTION_ANCHOR_MARKER_1,
    TOKEN_SECTION_ANCHOR_MARKER_2,
    TOKEN_SECTION_ANCHOR_MARKER_3,
    TOKEN_SECTION_ANCHOR_MARKER_4,
    TOKEN_SECTION_ANCHOR_MARKER_5,
    TOKEN_DOC_TITLE_ATTR_MARKER,
    TOKEN_DOC_TITLE_ANCHOR_MARKER,
    TOKEN_HEADER_END,
    TOKEN_HEADER_ENTRY,
    TOKEN_HEADER_MORE,
    TOKEN_ATTRIBUTION_BREAK,
    TOKEN_DLIST_DEF_INDENT
} TokenType;

/// What `peek_heading_level` returns for a level-0 heading (`= Title`), after
/// 1-5 for the section levels.
enum { HEADING_LEVEL_DOC_TITLE = 6 };

/// How much of a cell specifier a line-start check consumed before handing over.
typedef enum {
    CELL_SPEC_START,
    CELL_SPEC_AFTER_DIGITS,      // `2`
    CELL_SPEC_AFTER_DIGITS_DOT,  // `2.`
    CELL_SPEC_AFTER_DOT,         // `.`
    CELL_SPEC_AFTER_ALIGN,       // `<`
    CELL_SPEC_AFTER_ALIGN_DOT,   // `<.`
    CELL_SPEC_AFTER_ALIGNMENT,   // `<.>`
} CellSpecStart;

static inline bool is_cell_align(i32 ch);
static inline int scan_cell_spec_from(TSLexer *lexer, CellSpecStart from);
static inline bool finish_cell_attr(TSLexer *lexer, const bool *valid_symbols, int spec);
static inline bool parse_number(TSLexer *lexer);
static inline bool parse_sequence_impl(TSLexer *lexer, char const *sequence, usize len);
#define parse_sequence(lexer, sequence) parse_sequence_impl(lexer, sequence, sizeof(sequence) - 1)
static inline bool parse_ordered_marker(TSLexer *lexer, bool *dot_read);
static inline bool parse_breaks(char start, TSLexer *lexer);
static inline bool consume(i32 ch, TSLexer *lexer, bool skip_space, usize *counter, usize max);
static inline bool skip_white_space(TSLexer *lexer);
static inline bool delimiter_line_ends(TSLexer *lexer);
static inline usize skip_run(TSLexer *lexer, i32 ch);
static inline bool heading_text_follows(TSLexer *lexer);
static inline bool is_white_space(i32 ch);
// The longest line the scanner reads to judge a paragraph line. A longer line is
// not judged and so ends the paragraph, as every line did before paragraphs
// spanned lines.
#define PARAGRAPH_PEEK 512
static inline bool read_peek_line(TSLexer *lexer, i32 *line, usize *len);
static inline bool is_hyphen_text_line(i32 const *line, usize len);
static inline bool is_attribution_line(i32 const *line, usize len);
static inline bool is_prose_line(i32 const *line, usize len, bool in_list, bool in_table);
static inline bool is_cell_start_line(i32 const *line, usize len);
static inline bool is_list_line(i32 const *line, usize len);
static inline void skip_rest_of_line(TSLexer *lexer);
static inline bool rest_of_line_is_block_anchor(TSLexer *lexer);
static inline bool rest_of_line_is_attr_entry(TSLexer *lexer);
static inline bool rest_of_line_is_attr_list(TSLexer *lexer);
static inline int peek_heading_level(TSLexer *lexer);
static inline int peek_heading_level_in_run(TSLexer *lexer, bool *entry_skipped);
static inline bool skip_block_comment(TSLexer *lexer);
static inline TokenType section_marker(const bool *valid_symbols, TokenType first, int level, TokenType fallback);
static inline bool is_dlist_line(i32 const *line, usize len);
static inline bool is_block_macro_line(i32 const *line, usize len);
static inline bool is_word_start(i32 ch);
static inline bool is_new_line(i32 ch);
static inline bool is_ascii_digit(i32 ch);
static inline bool is_ascii_alpha_lower(i32 ch);
static inline bool is_geek_lower(i32 ch);
static inline bool is_newline(i32 ch);
static inline bool skip_line_ending(TSLexer *lexer);
static inline bool scan_opens_with_header_row(TSLexer *lexer);
static inline bool scan_rest_is_block_macro(TSLexer *lexer, bool target_started);
static inline bool is_eof(TSLexer *lexer);
