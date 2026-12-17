; Comments
(line_comment) @comment
(block_comment) @comment

; Strings, Characters & Interpolation
(string_literal) @string
(interpolated_string) @string
(char_literal) @string.special
(escape_sequence) @string.escape
(interpolation
  "{" @punctuation.special
  "}" @punctuation.special)

; Numbers, Booleans, Null & Self
(integer_literal) @number
(float_literal) @number.float
(boolean_literal) @boolean
(null_literal) @constant.builtin
(self_keyword) @variable.special

; Module & Import Keywords
[
  "thoguppu"
  "serku"
  "veliyil"
  "aaga"
  "alavu_of"
] @keyword.import

(module_declaration
  name: (module_path
    (identifier) @namespace))

(import_declaration
  module: (module_path
    (identifier) @namespace))

(import_declaration
  alias: (identifier) @namespace)

(import_symbol
  name: (identifier) @variable
  alias: (identifier)? @variable)

; Declaration & Visibility Keywords
[
  "seyal"
  "edu"
  "maradha"
  "maari"
  "vagai"
  "kattamaippu"
  "vaguppu"
  "oppu"
  "pattiyal"
  "virivu"
  "uruvakku"
  "azhi"
  "sothanai"
] @keyword

((function_declaration
  name: (identifier) @function.builtin)
  (#eq? @function.builtin "thodakkam"))

[
  "pothu"
  "thani"
] @keyword.modifier

; Control Flow
[
  "enil"
  "allathu"
  "illayanil"
  "varai"
  "sei"
  "ovvoru"
  "ovvondraga"
  "ul"
  "poruthu"
  "nilai"
  "matravai"
  "mudivil"
] @keyword.control

[
  "thiruppu"
  "thodaru"
  "niruthu"
] @keyword.return

; Attributes & Condition Marker
(attribute
  "@" @attribute
  name: (identifier) @attribute)

(condition_clause
  "@" @punctuation.special)

(loop_label
  "@" @punctuation.special
  label: (identifier) @label)

(break_statement
  "@" @punctuation.special
  label: (identifier) @label)

(continue_statement
  "@" @punctuation.special
  label: (identifier) @label)

; Types
(primitive_type) @type.builtin

(type_declaration
  name: (identifier) @type)

(type_parameter
  name: (identifier) @type)

(type_expression
  (identifier) @type)

(qualified_type
  (identifier) @type)

(generic_type
  base: (identifier) @type)

(struct_literal
  type: (identifier) @type)

(generic_expression
  target: (identifier) @type
  property: (identifier)? @variant)

(enum_variant
  name: (identifier) @variant)

; Functions & Methods
(function_declaration
  name: (identifier) @function)

(ffi_declaration
  alias: (identifier)? @function
  name: (identifier) @function)

(constructor_declaration
  "uruvakku" @constructor)

(destructor_declaration
  "azhi" @constructor)

(call_expression
  function: (expression
    (primary_expression
      (identifier) @function.call)))

(call_expression
  function: (expression
    (member_expression
      property: (identifier) @function.method)))

(macro_call
  name: (macro_identifier) @function.builtin
  "!" @function.builtin)

((identifier) @function.builtin
  (#any-of? @function.builtin "achidu" "achiduVari"))

; Parameters, Fields & Properties
(parameter
  name: (identifier) @variable.parameter)

(field_declaration
  name: (identifier) @property)

(struct_field_init
  name: (identifier) @property)

(member_expression
  property: (identifier) @property)

(variable_declaration
  name: (identifier) @variable)

(variadic_parameter) @operator

; Operators & Punctuation
[
  ":="
  "=>"
  "|>"
  "??"
  "+="
  "-="
  "*="
  "/="
  "%="
  "=="
  "!="
  "<="
  ">="
  "<<"
  ">>"
  "&&"
  "||"
  ".."
  "+"
  "-"
  "*"
  "/"
  "%"
  "!"
  "<"
  ">"
  "&"
  "|"
  "^"
  "~"
  "?"
  "="
] @operator

[
  "("
  ")"
  "["
  "]"
  "{"
  "}"
] @punctuation.bracket

[
  ","
  "."
  ":"
  ";"
] @punctuation.delimiter
