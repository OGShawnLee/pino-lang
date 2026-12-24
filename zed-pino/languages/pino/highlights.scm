; Comments
(comment) @comment

; Keywords
[
  "module"
  "import"
  "from"
  "pub"
  "static"
  "mut"
  "fn"
  "struct"
  "enum"
  "union"
  "interface"
  "val"
  "var"
  "test"
  "if"
  "then"
  "else"
  "match"
  "when"
  "for"
  "in"
  "is"
  "return"
  "yield"
  "assert"
  "and"
  "or"
  "not"
] @keyword

(break_statement) @keyword
(continue_statement) @keyword

; Attributes & decorators
(generic_decorator) @attribute
(testable_decorator) @attribute
(attribute
  name: (identifier) @attribute)

; Operators
[
  "+"
  "-"
  "*"
  "/"
  "//"
  "%"
  "="
  "+="
  "-="
  "*="
  "/="
  "//="
  "%="
  "=="
  "!="
  "<"
  "<="
  ">"
  ">="
  "->"
  ".."
  "..="
  "?"
  ":"
  "::"
] @operator

; Punctuation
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
  "@"
] @punctuation.delimiter

; Types
(primitive_type) @type.builtin
(type_identifier) @type
(generic_type
  name: (identifier) @type)
(struct_declaration
  name: (identifier) @type)
(interface_declaration
  name: (identifier) @type)
(enum_declaration
  name: (identifier) @type)
(union_declaration
  name: (identifier) @type)
(struct_literal
  type: (identifier) @type)
(embedded_struct
  type: (identifier) @type)
(generic_parameter
  name: (identifier) @type)

; Builtin collection type keywords
[
  "map"
  "set"
  "Pool"
  "Handle"
] @type.builtin

; Enum & union constructors / variants
(enum_variant
  name: (identifier) @constructor)
(union_variant
  name: (identifier) @constructor)
(variant_pattern
  type: (identifier) @type
  variant: (identifier) @constructor)

; Functions & methods
(function_declaration
  name: (identifier) @function)
(method_declaration
  name: (identifier) @function.method)
(interface_method
  name: (identifier) @function.method)
(call_expression
  function: (identifier) @function)
(method_call_expression
  method: (identifier) @function.method)
(path_expression
  name: (identifier) @function)

; Fields & properties
(field_declaration
  name: (identifier) @property)
(interface_property
  name: (identifier) @property)
(field_initializer
  name: (identifier) @property)
(member_expression
  property: (identifier) @property)
(call_expression
  function: (member_expression
    property: (identifier) @function.method))
(tuple_field
  name: (identifier) @property)
(tuple_field_type
  name: (identifier) @property)
(vector_property
  name: _ @property)

; Parameters & variables
(parameter
  name: (identifier) @variable.parameter)
(variable_declaration
  name: (identifier) @variable)
(destructure_field
  label: (identifier) @property)
(destructure_field
  name: (identifier) @variable)
(label_binding
  field: (identifier) @property)
(label_binding
  alias: (identifier) @variable)
(module_declaration
  name: (identifier) @constant)
(import_statement
  name: (identifier) @constant)

; Literals
(boolean_literal) @boolean
(integer_literal) @number
(float_literal) @number
(char_literal) @string
(string_literal) @string
(raw_string_literal) @string
(regex_literal) @string
(escape_sequence) @string.escape
(interpolation) @embedded

; Identifiers (fallback)
(identifier) @variable
