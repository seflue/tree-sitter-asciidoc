const {
  commaSep1,
  escaped_ch,
  anySep1,
  anySep,
} = require('../common/common.js');
const lists = require('./common/lists.js');
const title = require('./common/document_title.js');
const table = require('./common/table.js');

const LEVELS = [1, 2, 3, 4, 5];

module.exports = grammar({
  name: 'asciidoc',

  extras: $ => [$._NEWLINE],

  conflicts: $ => [
    [$._value_run],
    [$._value_run_eq],
    // After a `| text` cell, an `[...]` line is ambiguous: it either carries
    // the attributes of a block belonging to that cell (`[NOTE]` before
    // `====`) or those of a nested table that is a sibling of it (`[cols=...]`
    // before `!===`).  Nothing before the following marker tells the two
    // apart, so let the parser hold the cell open and closed at once and let
    // that marker settle it.
    [$.table_cell],
  ],

  rules: {
    document: $ => repeat($.block_element),
    ...lists.rules,
    ...title.rules,
    ...table.rules,
    // A section of any level may open at the document level, as Asciidoctor
    // accepts a section out of sequence (see DESIGN_DECISIONS.md).
    block_element: $ => block_element($, $._doc_block, LEVELS),

    // Document-level sections nest by heading level: a level-1 section (`==`)
    // contains its content plus any deeper sections, and each level closes
    // when a heading of the same or higher level appears.  The heading node
    // (`title1`..`title5`) is kept as-is inside the wrapping `section`.
    // A section body allows content blocks plus any *deeper* section, so an
    // illegal level skip (e.g. `==` straight to `====`) still nests instead of
    // erroring; the innermost open section greedily claims a deeper heading.
    // An attribute entry between blocks belongs to the open section, as
    // Asciidoctor reads it as metadata of the next block, not as a break.
    // The attribute run above a heading opens with a level-tagged marker
    // (`_section_attrs_N`). The scanner looks through line and block
    // comments. Plain `_block_attrs` remain for a run holding a line it does
    // not look through, such as a `/// text` comment; that fallback works
    // only above the first heading, after an open section it is an error.
    // `_in_section` only sets the states inside a section apart from those at
    // the document level, see its declaration.
    _section1: $ =>
      prec.right(
        seq(
          optional(choice($._section_attrs_1, $._block_attrs)),
          $.title1,
          repeat(
            choice(
              $._section_comment,
              $._in_section,
              $.document_attr,
              alias($._doc_block, $.section_block),
              alias($._section2, $.section),
              alias($._section3, $.section),
              alias($._section4, $.section),
              alias($._section5, $.section),
            ),
          ),
        ),
      ),
    _section2: $ =>
      prec.right(
        seq(
          optional(choice($._section_attrs_2, $._block_attrs)),
          $.title2,
          repeat(
            choice(
              $._section_comment,
              $._in_section,
              $.document_attr,
              alias($._doc_block, $.section_block),
              alias($._section3, $.section),
              alias($._section4, $.section),
              alias($._section5, $.section),
            ),
          ),
        ),
      ),
    _section3: $ =>
      prec.right(
        seq(
          optional(choice($._section_attrs_3, $._block_attrs)),
          $.title3,
          repeat(
            choice(
              $._section_comment,
              $._in_section,
              $.document_attr,
              alias($._doc_block, $.section_block),
              alias($._section4, $.section),
              alias($._section5, $.section),
            ),
          ),
        ),
      ),
    _section4: $ =>
      prec.right(
        seq(
          optional(choice($._section_attrs_4, $._block_attrs)),
          $.title4,
          repeat(
            choice(
              $._section_comment,
              $._in_section,
              $.document_attr,
              alias($._doc_block, $.section_block),
              alias($._section5, $.section),
            ),
          ),
        ),
      ),
    _section5: $ =>
      prec.right(
        seq(
          optional(choice($._section_attrs_5, $._block_attrs)),
          $.title5,
          repeat(choice($._section_comment, $._in_section, $.document_attr, alias($._doc_block, $.section_block))),
        ),
      ),

    ...section_attrs_rules(),

    _section_comment: $ => choice($.line_comment, $.block_comment),

    // Block attributes and a block title belong to the block (or heading) that
    // follows them, and Asciidoctor carries them across any comments in between.
    // A comment joins the run only once it has started, so a leading comment
    // stays a standalone `_section_comment`.
    _block_attrs: $ =>
      seq(
        choice($.element_attr, $.block_title, $.block_anchor),
        repeat(choice($.element_attr, $.block_title, $.block_anchor, $._section_comment)),
      ),

    // The attribute and anchor lines above a level-0 heading. They stay
    // siblings of `document_title`, whose node the highlight queries colour
    // as a heading. A block title above it is no part of the run, as
    // Asciidoctor does not take the heading as a document header then.
    _doc_title_attrs: $ =>
      seq(
        choice(
          alias($._doc_title_element_attr, $.element_attr),
          alias($._doc_title_block_anchor, $.block_anchor),
        ),
        repeat(choice($.element_attr, $.block_anchor, $.document_attr, $._section_comment)),
      ),
    _doc_title_element_attr: $ =>
      seq(alias($._doc_title_attr_marker, $.element_attr_marker), $._element_attr_body),
    _doc_title_block_anchor: $ =>
      seq(alias($._doc_title_anchor_marker, $.block_anchor_marker), $._block_anchor_body),

    // A document-level content block (no section heading).
    _doc_block: $ => doc_block($, $.paragraph),

    // The block attached to a list item by a list continuation. It differs
    // from a top-level block in its paragraph, which also ends at a list
    // line, where Asciidoctor starts the next item, and in opening only a
    // level-1 section.
    _list_block_element: $ => block_element($, $._list_doc_block, [1]),
    _list_doc_block: $ => doc_block($, alias($._list_paragraph, $.paragraph)),

    // Container blocks (delimited/open/sidebar/quote/table cells) keep the flat
    // `section_block`, which may still hold a (discrete) heading.
    section_block: $ =>
      choice($._section_block_para, $._section_block, $._section_comment),
    _section_block_para: $ =>
      seq(optional($._block_attrs), $.paragraph),
    _section_block: $ =>
      seq(
        optional($._block_attrs),
        choice($.title1, $.title2, $.title3, $.title4, $.title5, $._block),
      ),
    _block: $ =>
      choice(
        $.list,
        $.description_list,
        $.table_block,
        $.csv_table_block,
        $.dsv_table_block,
        $.delimited_block,
        $.listing_block,
        $.literal_block,
        $.ident_block,
        $.open_block,
        $.breaks,
        $.admonition,
        $.quoted_block,
        $.quoted_md_block,
        $.passthrough_block,
        $.sidebar_block,
        $.block_macro,
      ),
    // Description (labeled) lists: `term:: definition`.  The marker
    // (`::`/`:::`/`::::`/`;;`, always followed by whitespace or a line
    // break) is supplied by the external scanner; the term is the run of
    // text before it.  An item may carry its definition inline or leave it
    // to the following block (term-only form).
    description_list: $ => prec.right(repeat1($.description_list_item)),
    description_list_item: $ =>
      prec.right(
        seq(
          $.term,
          $.description_marker,
          optional(seq(optional($._dlist_def_indent), alias($._item_line, $.line))),
          optional(seq($.list_continuation, alias($._dlist_block_element, $.block_element))),
        ),
      ),
    _dlist_block_element: $ => alias($._list_doc_block, $.section_block),

    title1: $ => seq($.title_h1_marker, $._WHITE_SPACE, $.line),
    title2: $ => seq($.title_h2_marker, $._WHITE_SPACE, $.line),
    title3: $ => seq($.title_h3_marker, $._WHITE_SPACE, $.line),
    title4: $ => seq($.title_h4_marker, $._WHITE_SPACE, $.line),
    title5: $ => seq($.title_h5_marker, $._WHITE_SPACE, $.line),
    breaks: $ => seq($.breaks_marker, $._block_end),

    admonition: $ =>
      seq(
        choice(
          $.admonition_note,
          $.admonition_tip,
          $.admonition_important,
          $.admonition_caution,
          $.admonition_warning,
        ),
        ':',
        token.immediate(' '),
        alias($._item_line, $.line),
      ),
    block_macro: $ =>
      seq(
        $.block_macro_name,
        '::',
        alias(repeat(escaped_ch('[')), $.target),
        '[',
        optional(seq(commaSep1($.block_macro_attr), optional(','))),
        ']',
        $._block_end,
      ),
    block_macro_attr: $ =>
      seq($.attribute_name, optional(seq('=', optional($.attribute_value)))),
    // A block macro sits on one line. A name ends at `=`, `,`, `]` or the
    // line end, a value at `,`, `]` or the line end. Only a value or a name
    // that starts with a quote (after blanks) may hold a comma, up to the
    // closing quote; a quote further in is plain text, as in Asciidoctor.
    attribute_name: _ =>
      token(
        choice(
          /[ \t]*"[^"\r\n]*"[^=,\]\r\n]*/,
          /[ \t]*'[^'\r\n]*'[^=,\]\r\n]*/,
          /[^=,\]\r\n]+/,
        ),
      ),
    attribute_value: _ =>
      token(
        choice(
          /[ \t]*"[^"\r\n]*"[^,\]\r\n]*/,
          /[ \t]*'[^'\r\n]*'[^,\]\r\n]*/,
          /[^,\]\r\n]+/,
        ),
      ),

    // A `/` may be followed by anything: the value of a document attribute is
    // opaque text (paths, globs such as `src/**/*.kt`, URLs).  Requiring a
    // non-`*` after the slash made `/*` unmatchable and errored the whole header.
    escaped_line: $ =>
      repeat1(choice(/[^/\n]/, /\//, /\\\r?\n/, seq($.hard_wrap))),
    hard_wrap: $ => ' +',
    // A block attribute list, e.g. `[source#id.role%opt,ruby,cols="1,2"]`.
    // The first entry is the positional "style" slot and may carry the id
    // (`#`), role (`.`) and option (`%`) shorthand; later entries are plain
    // positional values or `name=value` pairs.  Commas separate entries
    // except inside a quoted value.
    element_attr: $ => seq($.element_attr_marker, $._element_attr_body),
    _element_attr_body: $ =>
      seq(
        optional($._WHITE_SPACE),
        optional(seq($._lead_attr, optional($._WHITE_SPACE))),
        repeat(
          seq(',', optional($._WHITE_SPACE), optional(seq($._attr, optional($._WHITE_SPACE)))),
        ),
        alias(']', $.element_attr_marker),
        optional($._WHITE_SPACE),
        $._NEWLINE,
      ),
    _lead_attr: $ =>
      choice($.named_attr, alias($._lead_positional, $.positional_attr)),
    _attr: $ => choice($.named_attr, $.positional_attr),
    _lead_positional: $ =>
      choice(
        seq(alias($._attr_word, $.block_style), repeat($._shorthand)),
        repeat1($._shorthand),
      ),
    _shorthand: $ =>
      choice(
        seq('#', alias($._attr_word, $.id)),
        seq('.', alias($._attr_word, $.role)),
        seq('%', alias($._attr_word, $.option)),
      ),
    named_attr: $ =>
      seq(
        alias($._attr_word, $.attribute_name),
        '=',
        optional(alias($._named_value, $.attribute_value)),
      ),
    // A named value may be quoted (allowing commas inside) or bare.  A bare
    // value, unlike a positional, may contain `=` (e.g. a URL query string).
    _named_value: $ =>
      choice(
        seq('"', optional(alias(repeat(escaped_ch('"', true)), $.value)), '"'),
        seq("'", optional(alias(repeat(escaped_ch("'", true)), $.value)), "'"),
        alias($._value_run_eq, $.value),
      ),
    positional_attr: $ => $._value_run,
    // A value never starts or ends with whitespace (the run after a comma is the
    // separator, and a trailing run is consumed before `]`), but interior
    // spaces are allowed, as in `quote,Monty Python`.
    _value_run: $ =>
      seq($._value_token, repeat(seq(optional($._WHITE_SPACE), $._value_token))),
    _value_run_eq: $ =>
      seq($._value_token_eq, repeat(seq(optional($._WHITE_SPACE), $._value_token_eq))),
    _value_token: $ => choice($._attr_word, '#', '.', '%'),
    _value_token_eq: $ => choice($._attr_word, '#', '.', '%', '='),
    _attr_word: _ => token(/[^,=#.%\]"'\s]+/),
    block_title: $ => seq($.block_title_marker, $.line),
    // A block anchor, `[[id]]` or `[[id,reftext]]`, which names the block
    // that follows. The scanner opens it only when the whole line is a valid
    // anchor (Asciidoctor's BlockAnchorRx) and a block follows.
    block_anchor: $ => seq($.block_anchor_marker, $._block_anchor_body),
    _block_anchor_body: $ =>
      seq(
        optional(
          seq(
            alias(/[^,\]\r\n]+/, $.id),
            optional(seq(',', optional($._WHITE_SPACE), alias(/[^\]\s][^\]\r\n]*/, $.reftext))),
          ),
        ),
        alias(']]', $.block_anchor_marker),
        optional($._WHITE_SPACE),
        $._NEWLINE,
      ),

    delimited_block: $ =>
      prec.left(
        seq(
          $.delimited_block_start_marker,
          repeat($.section_block),
          $.delimited_block_end_marker,
        ),
      ),
    open_block: $ =>
      prec.left(
        seq($.open_block_marker, repeat($.section_block), $.open_block_marker),
      ),
    sidebar_block: $ =>
      prec.left(
        seq(
          $.sidebar_block_start_marker,
          repeat($.section_block),
          $.sidebar_block_end_marker,
        ),
      ),
    passthrough_block: $ =>
      seq(
        $.passthrough_block_marker,
        alias(repeat(seq(/[^\r\n]*/, $._NEWLINE)), $.listing_block_body),
        $.passthrough_block_marker,
      ),
    listing_block: $ =>
      prec.left(
        seq(
          $.listing_block_start_marker,
          alias(
            repeat(
              choice(
                seq(repeat1(choice(/[^\r\n]/, $.callout_marker)), $._block_end),
                $.block_macro,
              ),
            ),
            $.listing_block_body,
          ),
          $.listing_block_end_marker,
          optional($.callout_list),
        ),
      ),
    literal_block: $ =>
      prec.left(
        seq(
          $.literal_block_marker,
          alias(
            repeat(
              choice(
                seq(repeat1(choice(/[^\r\n]/, $.callout_marker)), $._block_end),
                $.block_macro,
              ),
            ),
            $.literal_block_body,
          ),
          $.literal_block_marker,
          optional($.callout_list),
        ),
      ),
    ident_block: $ =>
      prec.left(seq(repeat1($.ident_block_line), optional($.callout_list))),
    ident_block_line: $ =>
      seq(
        $.ident_marker,
        repeat1(choice(/[^\r\n]/, $.callout_marker)),
        $._block_end,
      ),

    line: $ => seq(/[^\r\n]+/, $._block_end),
    // The text of a list item, a description list item or an admonition
    // paragraph. As in Asciidoctor, a prose line right below it (no blank line
    // between, indented or not) wraps the text, and the next list line starts
    // the next item. An admonition paragraph ends at a list line too, as it
    // may sit in a list continuation.
    _item_line: $ =>
      seq(
        /[^\r\n]+/,
        repeat(seq($._list_paragraph_soft_break, /[^\r\n]+/)),
        $._block_end,
      ),
    // A paragraph runs over consecutive lines of prose.  The line ending
    // between two of its lines is `_paragraph_soft_break`, which the scanner
    // supplies only when the next line is plain prose; a blank line, the end
    // of input or a line that could open a block is left to `_block_end`,
    // which ends the paragraph.
    paragraph: $ => paragraph($, $._paragraph_soft_break),
    _list_paragraph: $ => paragraph($, $._list_paragraph_soft_break),
    quoted_line: $ =>
      seq($.quoted_paragraph_marker, token.immediate(' '), $.line),

    line_comment: $ =>
      seq(
        $.line_comment_marker,
        optional(alias(/[^\r\n]+/, $.body)),
        $._block_end,
      ),
    block_comment: $ =>
      seq(
        $.block_comment_start_marker,
        alias(repeat(seq(/[^\r\n]+/, $._NEWLINE)), $.body),
        $.block_comment_end_marker,
      ),

    quoted_block: $ =>
      prec.left(
        seq(
          $.quoted_block_start_marker,
          repeat($.section_block),
          $.quoted_block_end_marker,
        ),
      ),
    quoted_md_block: $ =>
      prec.right(
        repeat1(
          choice(
            seq($.quoted_block_md_marker, $._NEWLINE),
            seq($.quoted_block_md_marker, token.immediate(' '), $.line),
          ),
        ),
      ),

    _block_end: $ => choice($._NEWLINE, $._eof),
    _NEWLINE: _ => /\r?\n/,
    _WHITE_SPACE: $ => /[ \t]+/,
  },

  externals: $ => [
    $._eof,
    $.title_h0_marker,
    $.title_h1_marker,
    $.title_h2_marker,
    $.title_h3_marker,
    $.title_h4_marker,
    $.title_h5_marker,
    $.list_marker_star,
    $.list_marker_hyphen,
    $.list_marker_dot,
    $.list_marker_digit,
    $.list_marker_geek,
    $.list_marker_alpha,
    $.document_attr_marker,
    $.element_attr_marker,
    $.block_title_marker,
    $.breaks_marker,
    $.table_block_marker,
    $.ntable_block_marker,
    $.table_cell_attr,
    $.delimited_block_start_marker,
    $.delimited_block_end_marker,
    $.listing_block_start_marker,
    $.listing_block_end_marker,
    $.literal_block_marker,
    $.quoted_block_start_marker,
    $.quoted_block_end_marker,
    $.quoted_block_md_marker,
    $.quoted_paragraph_marker,
    $.open_block_marker,
    $.passthrough_block_marker,
    $.block_macro_name,
    $.callout_marker,
    $.callout_list_marker,
    $.line_comment_marker,
    $.block_comment_start_marker,
    $.block_comment_end_marker,
    $.admonition_note,
    $.admonition_tip,
    $.admonition_important,
    $.admonition_caution,
    $.admonition_warning,
    $.ident_marker,
    $.list_continuation,
    $.sidebar_block_start_marker,
    $.sidebar_block_end_marker,
    $.csv_table_block_marker,
    $.dsv_table_block_marker,
    $.term,
    $.description_marker,
    $._table_header_start,
    $._paragraph_soft_break,
    $._list_paragraph_soft_break,
    $.block_anchor_marker,
    // The first marker of an attribute, title or anchor run above a heading
    // of level 1-5. The scanner looks ahead to the heading and hands out the
    // variant for its level, so the parser can close the open section before
    // the run instead of claiming the run for it.
    ...LEVELS.map(n => $[`_section_attr_marker_${n}`]),
    ...LEVELS.map(n => $[`_section_title_marker_${n}`]),
    ...LEVELS.map(n => $[`_section_anchor_marker_${n}`]),
    // The same for a level-0 heading, the document title or a book part.
    $._doc_title_attr_marker,
    $._doc_title_anchor_marker,
    // A zero-width token at the start of a `:` line in the header slot
    // (after the author line or any header comment) that is no attribute
    // entry. It ends the header; the line stays with the body.
    $._header_end,
    // The same position, when the `:` line is an attribute entry: the entry
    // stays in the header. The token has no width and only tells the parser
    // that the scanner has looked at the line, so the next scan reads the
    // entry's marker as usual.
    $._header_entry,
    // After a comment among the header entries: a zero-width token in front
    // of a line that goes on with the header (an entry, a block macro or a
    // comment). Any other line gets `_header_end` there.
    $._header_more,
    // The line ending of a paragraph that is directly followed by an
    // attribution line (`-- Someone`). The attribution belongs to the
    // paragraph only on the next line, not across a blank line.
    $._attribution_break,
    // A zero-width token at the start of an indented line right below a term
    // with no definition on its line (`Term::` / `  text`). Asciidoctor
    // reads that line as the definition, so the scanner hands this out in
    // place of the marker of a literal paragraph.
    $._dlist_def_indent,
    // A token the scanner never produces. It is valid only inside a section,
    // so a parse state inside a section never shares its lexer mode with one
    // at the document level, where a section of any level may open too.
    // Tree-sitter reuses a token from the old tree in any state of the same
    // lexer mode, and it does not note that the scanner turned the token down
    // for its column: without the mark a line read as paragraph text in the
    // middle of a line, after an error at the document level, came back after
    // an edit at the start of a line inside a section, as text instead of the
    // attribute line of the next heading.
    $._in_section,
  ],
});

// The attribute, title and anchor lines above a heading of each level. The
// first line carries the level-tagged marker, under the same node names as
// in `_block_attrs`.
function section_attrs_rules() {
  const rules = {};
  for (const n of LEVELS) {
    rules[`_section_attrs_${n}`] = $ =>
      seq(
        choice(
          alias($[`_section_element_attr_${n}`], $.element_attr),
          alias($[`_section_block_title_${n}`], $.block_title),
          alias($[`_section_block_anchor_${n}`], $.block_anchor),
        ),
        repeat(choice($.element_attr, $.block_title, $.block_anchor, $._section_comment)),
      );
    rules[`_section_element_attr_${n}`] = $ =>
      seq(alias($[`_section_attr_marker_${n}`], $.element_attr_marker), $._element_attr_body);
    rules[`_section_block_title_${n}`] = $ =>
      seq(alias($[`_section_title_marker_${n}`], $.block_title_marker), $.line);
    rules[`_section_block_anchor_${n}`] = $ =>
      seq(alias($[`_section_anchor_marker_${n}`], $.block_anchor_marker), $._block_anchor_body);
  }
  return rules;
}

// A top-level block: a document title or attribute, a section of one of the
// given `levels`, a content block (`doc_block`, aliased to `section_block`) or
// a comment.
function block_element($, doc_block, levels) {
  return prec.left(
    seq(
      choice(
        seq(optional($._doc_title_attrs), $.document_title),
        $.document_attr,
        ...levels.map(n => alias($[`_section${n}`], $.section)),
        alias(doc_block, $.section_block),
        $.line_comment,
        $.block_comment,
      ),
    ),
  );
}

// A content block with its optional attribute run.
function doc_block($, paragraph_rule) {
  return seq(optional($._block_attrs), choice(paragraph_rule, $._block));
}

function paragraph($, soft_break) {
  return prec.left(
    prec(
      -1,
      seq(
        alias(/[^\r\n]+/, $.line),
        repeat(seq(soft_break, alias(/[^\r\n]+/, $.line))),
        choice($._block_end, seq($._attribution_break, $.quoted_line)),
      ),
    ),
  );
}
