; Modules
(module_declaration
  "thoguppu" @context
  name: (module_path) @name) @item

; Types & Enums & Extensions
(type_declaration
  "vagai" @context
  name: (identifier) @name) @item

(extension_declaration
  "virivu" @context
  target: (type_expression) @name) @item

; Functions & Constructors & Tests
(function_declaration
  "seyal"? @context
  name: (identifier) @name) @item

(ffi_declaration
  name: (identifier) @name) @item

(constructor_declaration
  "uruvakku" @name) @item

(destructor_declaration
  "azhi" @name) @item

(test_declaration
  "sothanai" @context
  name: (string_literal) @name) @item

; Fields & Enum variants
(field_declaration
  name: (identifier) @name) @item

(enum_variant
  name: (identifier) @name) @item
