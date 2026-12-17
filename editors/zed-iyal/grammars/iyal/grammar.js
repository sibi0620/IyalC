/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

const PREC = {
  ASSIGN: 1,
  TERNARY: 2,
  PIPE: 3,
  COALESCE: 4,
  OR: 5,
  AND: 6,
  BIT_OR: 7,
  BIT_XOR: 8,
  BIT_AND: 9,
  EQ: 10,
  REL: 11,
  SHIFT: 12,
  ADD: 13,
  MUL: 14,
  CAST: 15,
  UNARY: 16,
  CALL: 17,
  MEMBER: 18,
};

module.exports = grammar({
  name: "iyal",

  extras: ($) => [/\s+/, $.line_comment, $.block_comment],

  word: ($) => $.identifier,

  conflicts: ($) => [
    [$.type_expression, $.primary_expression],
    [$.generic_expression, $.primary_expression],
    [$.member_expression],
    [$.struct_literal, $.primary_expression],
    [$.if_statement],
    [$.match_arm],
    [$.statement, $.primary_expression],
    [$.variable_declaration],
    [$.block],
  ],

  rules: {
    source_file: ($) => repeat($._item),

    _item: ($) =>
      choice(
        $.module_declaration,
        $.import_declaration,
        $.function_declaration,
        $.type_declaration,
        $.extension_declaration,
        $.extern_block,
        $.global_asm_declaration,
        $.test_declaration,
        $.variable_declaration,
        $.ffi_declaration
      ),

    // Comments
    line_comment: (_) => token(seq("//", /[^\r\n]*/)),
    block_comment: (_) => token(seq("/*", /[^*]*\*+([^/*][^*]*\*+)*/, "/")),

    // Attributes & modifiers
    attribute: ($) =>
      seq(
        "@",
        field("name", $.identifier),
        optional(seq("(", commaSep($.expression), ")"))
      ),

    visibility_modifier: (_) => choice("pothu", "thani"),
    visibility_label: ($) => seq(choice("pothu", "thani"), ":"),

    // Module & Imports
    module_path: ($) =>
      sep1($.identifier, choice(".", "/")),

    module_declaration: ($) =>
      seq(
        optional("veliyil"),
        "thoguppu",
        field("name", $.module_path),
        ";"
      ),

    import_declaration: ($) =>
      seq(
        repeat($.attribute),
        optional($.visibility_modifier),
        "serku",
        choice(
          seq(field("alias", $.identifier), "aaga", field("module", $.module_path)),
          seq(
            field("module", $.module_path),
            optional(seq("{", commaSep($.import_symbol), optional(","), "}"))
          )
        ),
        ";"
      ),

    import_symbol: ($) =>
      seq(
        field("name", $.identifier),
        optional(seq("aaga", field("alias", $.identifier)))
      ),

    // Type Declarations
    type_declaration: ($) =>
      prec(
        2,
        seq(
          repeat($.attribute),
          optional($.visibility_modifier),
          "vagai",
          field("name", $.identifier),
          optional($.type_parameters),
          choice(
            seq(
              field("kind", choice("kattamaippu", "vaguppu", "oppu", "pattiyal")),
              optional(seq(":", commaSep1($.type_expression))),
              "{",
              repeat($._type_member),
              "}"
            ),
            seq("=", field("target", $.type_expression), ";")
          )
        )
      ),

    _type_member: ($) =>
      choice(
        $.visibility_label,
        $.function_declaration,
        $.constructor_declaration,
        $.destructor_declaration,
        $.field_declaration,
        $.enum_variant
      ),

    field_declaration: ($) =>
      prec(
        2,
        seq(
          optional($.visibility_modifier),
          field("name", $.identifier),
          ":",
          field("type", $.type_expression),
          optional(seq("=", field("default", $.expression))),
          ";"
        )
      ),

    enum_variant: ($) =>
      prec(
        1,
        seq(
          field("name", $.identifier),
          optional(seq("(", commaSep($.type_expression), ")")),
          optional(seq("=", field("value", $.expression))),
          optional(",")
        )
      ),

    extension_declaration: ($) =>
      seq(
        repeat($.attribute),
        optional($.visibility_modifier),
        "virivu",
        field("target", $.type_expression),
        optional(seq(":", commaSep1($.type_expression))),
        "{",
        repeat(choice($.visibility_label, $.function_declaration)),
        "}"
      ),

    test_declaration: ($) =>
      seq("sothanai", field("name", $.string_literal), field("body", $.block)),

    // Functions, Constructors, Destructors, FFI bindings
    function_declaration: ($) =>
      prec(
        3,
        seq(
          repeat($.attribute),
          optional($.visibility_modifier),
          optional("veliyil"),
          choice(
            seq(
              "seyal",
              field("name", $.identifier),
              optional($.type_parameters)
            ),
            field("name", alias("thodakkam", $.identifier))
          ),
          field("parameters", $.parameter_list),
          optional(seq(choice(":", "->"), field("return_type", $.type_expression))),
          choice(field("body", $.block), ";")
        )
      ),

    extern_block: ($) =>
      prec(
        2,
        seq(
          repeat($.attribute),
          optional($.visibility_modifier),
          "veliyil",
          optional($.string_literal),
          "{",
          repeat(choice($.function_declaration, $.ffi_declaration)),
          "}"
        )
      ),

    global_asm_declaration: ($) =>
      prec(
        2,
        seq(
          repeat($.attribute),
          optional($.visibility_modifier),
          choice("asm_global", "asm_global_intel", "asm", "asm_intel"),
          "!",
          "(",
          $.string_literal,
          ")",
          optional(";")
        )
      ),

    ffi_declaration: ($) =>
      seq(
        optional(seq(field("alias", $.identifier), "=")),
        field("name", $.identifier),
        field("parameters", $.parameter_list),
        optional(seq(choice(":", "->"), field("return_type", $.type_expression))),
        ";"
      ),

    constructor_declaration: ($) =>
      seq(
        optional($.visibility_modifier),
        "uruvakku",
        field("parameters", $.parameter_list),
        field("body", $.block)
      ),

    destructor_declaration: ($) =>
      seq(
        optional($.visibility_modifier),
        "azhi",
        field("parameters", $.parameter_list),
        field("body", $.block)
      ),

    type_parameters: ($) =>
      seq("<", commaSep1($.type_parameter), optional(","), ">"),

    type_parameter: ($) =>
      seq(
        field("name", $.identifier),
        optional(seq(":", sep1($.type_expression, "+")))
      ),

    parameter_list: ($) =>
      seq("(", commaSep(choice($.parameter, $.variadic_parameter)), optional(","), ")"),

    parameter: ($) =>
      seq(
        optional("maari"),
        field("name", $.identifier),
        ":",
        field("type", $.type_expression),
        optional(seq("=", field("default", $.expression)))
      ),

    variadic_parameter: (_) => "...",

    // Variables
    variable_declaration: ($) =>
      prec(
        2,
        choice(
          seq(
            "edu",
            optional("maari"),
            field("name", $.identifier),
            optional(seq(":", field("type", $.type_expression))),
            optional(seq(choice(":=", "="), field("value", $.expression))),
            choice(";", seq("illayanil", $.block))
          ),
          seq(
            "edu",
            optional("maari"),
            field("pattern", $.expression),
            choice(":=", "="),
            field("value", $.expression),
            choice(";", seq("illayanil", $.block))
          ),
          seq(
            "maradha",
            field("name", $.identifier),
            optional(seq(":", field("type", $.type_expression))),
            choice(":=", "="),
            field("value", $.expression),
            ";"
          )
        )
      ),

    // Types
    primitive_type: (_) =>
      choice(
        "en8",
        "en16",
        "en32",
        "en64",
        "u_en8",
        "u_en16",
        "u_en32",
        "u_en64",
        "thasam32",
        "thasam64",
        "ezhuthu",
        "sorgal",
        "alavu",
        "u_alavu",
        "boolium",
        "inmai",
        "v4f32",
        "v4f64",
        "v4i32"
      ),

    type_expression: ($) =>
      choice(
        $.primitive_type,
        $.pointer_type,
        $.array_type,
        $.tuple_type,
        $.function_type,
        $.generic_type,
        $.qualified_type,
        $.identifier
      ),

    pointer_type: ($) => prec.right(seq("*", $.type_expression)),

    array_type: ($) =>
      seq("[", $.type_expression, optional(seq(";", $.expression)), "]"),

    tuple_type: ($) =>
      seq("(", commaSep1($.type_expression), optional(","), ")"),

    function_type: ($) =>
      prec.right(
        seq(
          "seyal",
          "(",
          commaSep($.type_expression),
          optional(","),
          ")",
          optional(seq(choice(":", "->"), $.type_expression))
        )
      ),

    generic_type: ($) =>
      prec(
        2,
        seq(field("base", choice($.identifier, $.qualified_type)), $.generic_arguments)
      ),

    generic_arguments: ($) =>
      seq("<", commaSep1($.type_expression), optional(","), ">"),

    qualified_type: ($) =>
      prec.left(1, seq($.identifier, repeat1(seq(".", $.identifier)))),

    // Blocks & Statements
    block: ($) =>
      seq(
        "{",
        repeat(
          choice(
            $.variable_declaration,
            $.function_declaration,
            $.statement
          )
        ),
        optional($.expression),
        "}"
      ),

    condition_clause: ($) =>
      seq(
        "@",
        "(",
        optional(seq("edu", optional("maari"), field("pattern", $.expression), ":=")),
        field("condition", $.expression),
        ")"
      ),

    loop_label: ($) => seq("@", field("label", $.identifier), ":"),

    statement: ($) =>
      choice(
        $.if_statement,
        $.while_statement,
        $.do_while_statement,
        $.for_statement,
        $.match_statement,
        $.return_statement,
        $.break_statement,
        $.continue_statement,
        $.defer_statement,
        $.block,
        $.expression_statement
      ),

    if_statement: ($) =>
      seq(
        $.condition_clause,
        "enil",
        field("consequence", $.block),
        repeat($.else_if_clause),
        optional($.else_clause)
      ),

    else_if_clause: ($) =>
      seq(
        $.condition_clause,
        "allathu",
        "enil",
        field("body", $.block)
      ),

    else_clause: ($) =>
      seq(
        choice("illayanil", seq("allathu", "illayanil")),
        field("body", $.block)
      ),

    while_statement: ($) =>
      seq(optional($.loop_label), $.condition_clause, "varai", field("body", $.block)),

    do_while_statement: ($) =>
      seq(
        optional($.loop_label),
        "sei",
        field("body", $.block),
        choice(
          seq(choice($.condition_clause, seq("(", $.expression, ")")), "varai", optional(";")),
          seq("varai", choice($.condition_clause, seq("(", $.expression, ")")), optional(";"))
        )
      ),

    for_statement: ($) =>
      seq(
        optional($.loop_label),
        choice(
          seq(
            choice("ovvoru", "ovvondraga"),
            field("binding", choice($.identifier, seq("(", commaSep1($.identifier), ")"))),
            "ul",
            field("iterable", $.expression),
            field("body", $.block)
          ),
          seq(
            "ovvoru",
            "(",
            optional(choice($.variable_declaration, seq($.expression, ";"), ";")),
            optional($.expression),
            ";",
            optional($.expression),
            ")",
            field("body", $.block)
          )
        )
      ),

    match_statement: ($) =>
      seq(
        "poruthu",
        field("value", $.expression),
        "{",
        repeat($.match_arm),
        "}"
      ),

    match_arm: ($) =>
      choice(
        seq(
          "nilai",
          field("pattern", commaSep1($.expression)),
          choice(
            field("body", $.block),
            seq(choice("=>", ":"), field("body", choice($.block, seq($.expression, optional(choice(",", ";"))))))
          ),
          optional(",")
        ),
        seq(
          "matravai",
          choice(
            field("body", $.block),
            seq(choice("=>", ":"), field("body", choice($.block, seq($.expression, optional(choice(",", ";"))))))
          ),
          optional(",")
        )
      ),

    return_statement: ($) => seq("thiruppu", optional($.expression), ";"),
    break_statement: ($) => seq("niruthu", optional(seq("@", field("label", $.identifier))), ";"),
    continue_statement: ($) => seq("thodaru", optional(seq("@", field("label", $.identifier))), ";"),
    defer_statement: ($) => seq("mudivil", optional("?"), choice($.block, $.expression_statement)),

    expression_statement: ($) => seq($.expression, ";"),

    // Expressions
    expression: ($) =>
      choice(
        $.assignment_expression,
        $.ternary_expression,
        $.lambda_expression,
        $.pipeline_expression,
        $.binary_expression,
        $.cast_expression,
        $.unary_expression,
        $.range_expression,
        $.call_expression,
        $.macro_call,
        $.index_expression,
        $.member_expression,
        $.struct_literal,
        $.sizeof_expression,
        $.primary_expression
      ),

    ternary_expression: ($) =>
      prec.right(
        PREC.TERNARY,
        seq(
          field("condition", $.expression),
          "?",
          field("consequence", $.expression),
          ":",
          field("alternative", $.expression)
        )
      ),

    assignment_expression: ($) =>
      prec.right(
        PREC.ASSIGN,
        seq(
          field("left", $.expression),
          field("operator", choice("=", "+=", "-=", "*=", "/=", "%=")),
          field("right", $.expression)
        )
      ),

    lambda_expression: ($) =>
      prec.right(
        PREC.ASSIGN,
        seq(
          field("parameters", choice($.parameter_list, seq("(", commaSep($.identifier), ")"), $.identifier)),
          "=>",
          field("body", choice($.block, $.expression))
        )
      ),

    pipeline_expression: ($) =>
      prec.left(
        PREC.PIPE,
        seq(field("left", $.expression), "|>", field("right", $.expression))
      ),

    range_expression: ($) =>
      prec.left(
        PREC.REL,
        seq($.expression, choice("..", "..="), $.expression)
      ),

    binary_expression: ($) => {
      /** @type {[number, string][]} */
      const table = [
        [PREC.COALESCE, "??"],
        [PREC.OR, "||"],
        [PREC.AND, "&&"],
        [PREC.BIT_OR, "|"],
        [PREC.BIT_XOR, "^"],
        [PREC.BIT_AND, "&"],
        [PREC.EQ, "=="],
        [PREC.EQ, "!="],
        [PREC.REL, "<"],
        [PREC.REL, "<="],
        [PREC.REL, ">"],
        [PREC.REL, ">="],
        [PREC.SHIFT, "<<"],
        [PREC.SHIFT, ">>"],
        [PREC.ADD, "+"],
        [PREC.ADD, "-"],
        [PREC.MUL, "*"],
        [PREC.MUL, "/"],
        [PREC.MUL, "%"],
      ];
      return choice(
        ...table.map(([p, op]) =>
          prec.left(p, seq(field("left", $.expression), op, field("right", $.expression)))
        )
      );
    },

    cast_expression: ($) =>
      prec.left(
        PREC.CAST,
        seq(field("value", $.expression), "aaga", field("type", $.type_expression))
      ),

    unary_expression: ($) =>
      prec.right(
        PREC.UNARY,
        seq(field("operator", choice("!", "-", "~", "*", "&")), $.expression)
      ),

    sizeof_expression: ($) =>
      seq("alavu_of", "(", choice($.type_expression, $.expression), ")"),

    macro_call: ($) =>
      prec(
        PREC.CALL,
        seq(
          field("name", alias(choice($.identifier, "sorgal", "v4f32", "v4f64", "v4i32"), $.macro_identifier)),
          "!",
          "(",
          commaSep(choice($.expression, $.type_expression)),
          optional(","),
          ")"
        )
      ),

    call_expression: ($) =>
      prec(
        PREC.CALL,
        seq(
          field("function", $.expression),
          "(",
          commaSep($.expression),
          optional(","),
          ")"
        )
      ),

    index_expression: ($) =>
      prec(
        PREC.MEMBER,
        seq(
          field("target", $.expression),
          "[",
          choice(
            $.expression,
            seq(optional($.expression), "..", optional($.expression))
          ),
          "]"
        )
      ),

    struct_literal: ($) =>
      seq(
        field("type", $.identifier),
        "{",
        commaSep1($.struct_field_init),
        optional(","),
        "}"
      ),

    struct_field_init: ($) =>
      seq(field("name", $.identifier), ":", field("value", $.expression)),

    member_expression: ($) =>
      prec(
        PREC.MEMBER,
        seq(
          field("object", $.expression),
          ".",
          field("property", $.identifier),
          optional($.generic_arguments)
        )
      ),

    generic_expression: ($) =>
      seq(
        field("target", $.identifier),
        $.generic_arguments,
        choice(
          seq(".", field("property", $.identifier)),
          seq("(", commaSep($.expression), optional(","), ")")
        )
      ),

    primary_expression: ($) =>
      choice(
        $.generic_expression,
        $.identifier,
        $.primitive_type,
        $.self_keyword,
        $.boolean_literal,
        $.null_literal,
        $.integer_literal,
        $.float_literal,
        $.char_literal,
        $.string_literal,
        $.interpolated_string,
        $.array_literal,
        $.tuple_expression,
        $.parenthesized_expression,
        prec(-1, $.if_statement),
        prec(-1, $.match_statement),
        prec(-1, $.block)
      ),

    parenthesized_expression: ($) => seq("(", $.expression, ")"),

    tuple_expression: ($) =>
      seq("(", $.expression, ",", commaSep($.expression), optional(","), ")"),

    array_literal: ($) =>
      seq(
        "[",
        choice(
          seq($.expression, ";", $.expression),
          seq(commaSep($.expression), optional(","))
        ),
        "]"
      ),

    self_keyword: (_) => "suya",
    boolean_literal: (_) => choice("aam", "illai"),
    null_literal: (_) => "verumai",

    integer_literal: (_) =>
      token(
        seq(
          choice(
            /0[xX][0-9a-fA-F_]+/,
            /0[bB][01_]+/,
            /[0-9][0-9_]*/
          ),
          optional(/(en(8|16|32|64)|u_en(8|16|32|64)|i(8|16|32|64)|u(8|16|32|64)|isize|usize|alavu|u_alavu|f32|f64|thasam32|thasam64)/)
        )
      ),

    float_literal: (_) =>
      token(
        seq(
          /[0-9][0-9_]*\.[0-9][0-9_]*([eE][+-]?[0-9_]+)?/,
          optional(/(f32|f64|thasam32|thasam64)/)
        )
      ),

    char_literal: (_) =>
      token(seq("'", choice(/[^'\\]/, /\\./), "'")),

    string_literal: ($) =>
      choice(
        token(/r"""([^"]|"[^"]|""[^"])*"""/),
        token(/r"[^"]*"/),
        token(/"""([^"\\]|\\.|"[^"]|""[^"])*"""/),
        seq(
          '"',
          repeat(choice(token.immediate(prec(1, /[^"\\]+/)), $.escape_sequence)),
          '"'
        )
      ),

    interpolated_string: ($) =>
      choice(
        seq(
          '$"""',
          repeat(
            choice(
              token.immediate(prec(1, /([^"\\{]|"[^"]|""[^"])+/)),
              $.escape_sequence,
              $.interpolation
            )
          ),
          '"""'
        ),
        seq(
          '$"',
          repeat(
            choice(
              token.immediate(prec(1, /[^"\\{]+/)),
              $.escape_sequence,
              $.interpolation
            )
          ),
          '"'
        )
      ),

    interpolation: ($) => seq("{", $.expression, "}"),

    escape_sequence: (_) => token.immediate(/\\./),

    identifier: (_) => /[a-zA-Z_][a-zA-Z0-9_]*/,
  },
});

/**
 * @param {RuleOrLiteral} rule
 */
function commaSep(rule) {
  return optional(commaSep1(rule));
}

/**
 * @param {RuleOrLiteral} rule
 */
function commaSep1(rule) {
  return sep1(rule, ",");
}

/**
 * @param {RuleOrLiteral} rule
 * @param {RuleOrLiteral} sep
 */
function sep1(rule, sep) {
  return seq(rule, repeat(seq(sep, rule)));
}
