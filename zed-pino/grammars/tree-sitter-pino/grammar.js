/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

const PREC = {
  ASSIGN: 1,
  OR: 2,
  AND: 3,
  EQUALITY: 4,
  COMPARE: 5,
  RANGE: 6,
  ADD: 7,
  MUL: 8,
  UNARY: 9,
  RECOVERY: 10,
  POSTFIX: 11,
  CALL: 12,
  MEMBER: 13,
};

module.exports = grammar({
  name: 'pino',

  extras: $ => [
    /\s/,
    ';',
    $.comment,
  ],

  word: $ => $.identifier,

  conflicts: $ => [
    [$._primary_expression, $.type_identifier],
    [$.struct_literal, $._primary_expression],
    [$.match_expression, $.match_statement],
    [$.recovery_expression, $.binary_expression],
    [$.binary_expression, $.unary_expression, $.recovery_expression],
    [$.struct_declaration, $.interface_declaration, $.union_declaration, $.function_declaration],
    [$.struct_declaration, $.interface_declaration, $.union_declaration, $.function_declaration, $.enum_declaration, $.test_declaration],
    [$.vector_expression],
    [$.vector_type, $.vector_expression],
    [$.map_expression],
    [$.set_expression],
    [$._type, $.vector_expression],
    [$._type, $.map_expression],
    [$._type, $.set_expression],
    [$._type, $.pool_expression],
    [$._type, $.handle_expression],
    [$.loop_binding, $._primary_expression],
    [$._argument, $.parenthesized_expression],
    [$.field_declaration, $.embedded_struct],
    [$.interface_method],
    [$.tuple_field_type, $.tuple_field],
    [$.function_type, $.lambda_parameter_list],
    [$.type_identifier, $.lambda_parameter_list],
    [$.parameter, $.type_identifier],
  ],

  rules: {
    source_file: $ => repeat($._statement),

    comment: _ => token(seq('#', /[^\n\r]*/)),

    _statement: $ => choice(
      $.module_declaration,
      $.import_statement,
      $.from_import_statement,
      $.struct_declaration,
      $.interface_declaration,
      $.enum_declaration,
      $.union_declaration,
      $.function_declaration,
      $.test_declaration,
      $.variable_declaration,
      $.tuple_destructuring,
      $.return_statement,
      $.break_statement,
      $.continue_statement,
      $.yield_statement,
      $.assert_statement,
      $.if_statement,
      $.match_statement,
      $.for_statement,
      $.block,
      $.expression_statement,
    ),

    expression_statement: $ => $._expression,

    // Modules & Imports
    module_declaration: $ => seq('module', field('name', $.identifier)),

    import_statement: $ => seq('import', field('name', $.identifier)),

    from_import_statement: $ => prec.right(seq(
      'from',
      field('module', $.identifier),
      'import',
      field('name', $.identifier),
      repeat(seq(optional(','), field('name', $.identifier))),
    )),

    // Attributes & Generic Decorators
    generic_decorator: $ => seq(
      '@@Generic',
      '[',
      $.generic_parameter,
      repeat(seq(optional(','), $.generic_parameter)),
      ']',
    ),

    generic_parameter: $ => seq(
      field('name', $.identifier),
      optional(seq('is', field('constraint', $._type))),
    ),

    testable_decorator: _ => '@@Testable',

    attribute: $ => prec.right(seq(
      '@',
      field('name', $.identifier),
      optional(seq(
        '(',
        optional(seq($._argument, repeat(seq(optional(','), $._argument)))),
        ')',
      )),
    )),

    // Declarations
    struct_declaration: $ => seq(
      repeat(choice($.generic_decorator, $.attribute)),
      optional('pub'),
      'struct',
      field('name', $.identifier),
      field('body', $.struct_body),
    ),

    struct_body: $ => seq(
      '{',
      repeat($._struct_member),
      '}',
    ),

    _struct_member: $ => choice(
      $.method_declaration,
      $.field_declaration,
      $.embedded_struct,
    ),

    field_declaration: $ => seq(
      optional('pub'),
      optional('mut'),
      field('name', $.identifier),
      field('type', $._type),
    ),

    embedded_struct: $ => field('type', $.identifier),

    method_declaration: $ => seq(
      repeat(choice($.generic_decorator, $.attribute)),
      optional('pub'),
      optional(choice('static', 'mut')),
      'fn',
      field('name', $.identifier),
      optional($.parameter_list),
      optional(field('return_type', $._return_type)),
      field('body', $.block),
    ),

    interface_declaration: $ => seq(
      repeat(choice($.generic_decorator, $.attribute)),
      optional('pub'),
      'interface',
      field('name', $.identifier),
      field('body', $.interface_body),
    ),

    interface_body: $ => seq(
      '{',
      repeat($._interface_member),
      '}',
    ),

    _interface_member: $ => choice(
      $.interface_method,
      $.interface_property,
    ),

    interface_property: $ => seq(
      optional('mut'),
      field('name', $.identifier),
      field('type', $._type),
    ),

    interface_method: $ => seq(
      optional('mut'),
      'fn',
      field('name', $.identifier),
      optional($.parameter_list),
      optional(field('return_type', $._return_type)),
    ),

    enum_declaration: $ => seq(
      repeat($.attribute),
      optional('pub'),
      'enum',
      field('name', $.identifier),
      field('body', $.enum_body),
    ),

    enum_body: $ => seq(
      '{',
      optional(seq(
        $.enum_variant,
        repeat(seq(optional(','), $.enum_variant)),
      )),
      '}',
    ),

    enum_variant: $ => field('name', $.identifier),

    union_declaration: $ => seq(
      repeat(choice($.generic_decorator, $.attribute)),
      optional('pub'),
      'union',
      field('name', $.identifier),
      field('body', $.union_body),
    ),

    union_body: $ => seq(
      '{',
      repeat($.union_variant),
      '}',
    ),

    union_variant: $ => seq(
      field('name', $.identifier),
      optional(seq(
        '(',
        optional(choice(
          seq($._type, repeat(seq(',', $._type))),
          seq($.parameter, repeat(seq(optional(','), $.parameter))),
        )),
        ')',
      )),
    ),

    function_declaration: $ => seq(
      repeat(choice($.generic_decorator, $.testable_decorator, $.attribute)),
      optional('pub'),
      'fn',
      field('name', $.identifier),
      optional($.parameter_list),
      optional(field('return_type', $._return_type)),
      field('body', $.block),
    ),

    test_declaration: $ => seq(
      repeat($.attribute),
      'test',
      field('name', $.string_literal),
      field('body', $.block),
    ),

    parameter_list: $ => seq(
      '(',
      optional(seq($.parameter, repeat(seq(optional(','), $.parameter)))),
      ')',
    ),

    parameter: $ => seq(
      optional('mut'),
      field('name', $.identifier),
      choice(
        seq(field('type', $._type), optional(seq('=', field('default', $._expression)))),
        seq('=', field('default', $._expression)),
      ),
    ),

    variable_declaration: $ => seq(
      choice(seq('val', optional('mut')), 'var'),
      field('name', $.identifier),
      optional(field('type', $._type)),
      '=',
      field('value', $._expression),
    ),

    tuple_destructuring: $ => seq(
      choice('val', 'var'),
      '@',
      '(',
      $.destructure_field,
      repeat(seq(optional(','), $.destructure_field)),
      ')',
      '=',
      field('value', $._expression),
    ),

    destructure_field: $ => seq(
      field('label', $.identifier),
      optional(seq(':', field('name', $.identifier))),
    ),

    // Statements
    block: $ => seq('{', repeat($._statement), '}'),

    return_statement: $ => prec.right(seq('return', optional($._expression))),

    break_statement: _ => 'break',

    continue_statement: _ => 'continue',

    yield_statement: $ => seq('yield', $._expression),

    assert_statement: $ => seq('assert', $._expression),

    if_statement: $ => prec.right(seq(
      'if',
      field('condition', $._expression),
      field('consequence', $.block),
      optional(seq('else', field('alternative', choice($.if_statement, $.block)))),
    )),

    match_statement: $ => seq(
      'match',
      field('value', $._expression),
      '{',
      repeat($.when_arm),
      optional($.else_arm),
      '}',
    ),

    for_statement: $ => seq(
      'for',
      optional(choice(
        seq(
          field('binding', $.loop_binding),
          'in',
          field('iterable', $._expression),
        ),
        field('condition', $._expression),
      )),
      field('body', $.block),
    ),

    loop_binding: $ => seq(
      $.identifier,
      optional(seq(optional(','), $.identifier)),
    ),

    // Types
    _return_type: $ => $._type,

    _type: $ => choice(
      $.primitive_type,
      $.vector_type,
      $.map_type,
      $.set_type,
      $.pool_type,
      $.handle_type,
      $.function_type,
      $.generic_type,
      $.type_identifier,
      $.tuple_type,
    ),

    primitive_type: _ => choice(
      'int',
      'float',
      'bool',
      'string',
      'byte',
      'rune',
      'regex',
      'void',
      'never',
      'any',
    ),

    type_identifier: $ => $.identifier,

    vector_type: $ => seq('[', ']', field('element', $._type)),

    map_type: $ => seq('map', '[', field('key', $._type), ',', field('value', $._type), ']'),

    set_type: $ => seq('set', '[', field('element', $._type), ']'),

    pool_type: $ => seq('Pool', '[', field('element', $._type), ']'),

    handle_type: $ => seq('Handle', '[', field('element', $._type), ']'),

    generic_type: $ => prec(1, seq(
      field('name', $.identifier),
      $.type_arguments,
    )),

    type_arguments: $ => seq(
      '[',
      $._type,
      repeat(seq(',', $._type)),
      ']',
    ),

    function_type: $ => prec.right(seq(
      'fn',
      optional(seq(
        '(',
        optional(seq(
          seq(optional('mut'), $._type),
          repeat(seq(optional(','), optional('mut'), $._type)),
        )),
        ')',
      )),
      optional(seq('->', $._return_type)),
    )),

    tuple_type: $ => seq(
      '@',
      '(',
      $.tuple_field_type,
      repeat(seq(optional(','), $.tuple_field_type)),
      ')',
    ),

    tuple_field_type: $ => seq(
      field('name', $.identifier),
      field('type', $._type),
    ),

    // Expressions
    _expression: $ => choice(
      $.assignment_expression,
      $.binary_expression,
      $.unary_expression,
      $.is_expression,
      $.recovery_expression,
      $._postfix_expression,
      $._primary_expression,
    ),

    assignment_expression: $ => prec.right(PREC.ASSIGN, seq(
      field('left', $._expression),
      field('operator', choice('=', '+=', '-=', '*=', '/=', '//=', '%=')),
      field('right', $._expression),
    )),

    binary_expression: $ => choice(
      prec.left(PREC.OR, seq($._expression, 'or', $._expression)),
      prec.left(PREC.AND, seq($._expression, 'and', $._expression)),
      prec.left(PREC.EQUALITY, seq($._expression, choice('==', '!='), $._expression)),
      prec.left(PREC.COMPARE, seq($._expression, choice('<', '<=', '>', '>=', 'in', seq('not', 'in')), $._expression)),
      prec.left(PREC.RANGE, seq($._expression, choice('..', '..='), $._expression)),
      prec.left(PREC.ADD, seq($._expression, choice('+', '-'), $._expression)),
      prec.left(PREC.MUL, seq($._expression, choice('*', '/', '//', '%'), $._expression)),
    ),

    is_expression: $ => prec.left(PREC.EQUALITY, seq(
      field('value', $._expression),
      'is',
      optional('not'),
      field('pattern', $.pattern),
    )),

    unary_expression: $ => prec.right(PREC.UNARY, seq(
      field('operator', choice('-', 'not')),
      field('operand', $._expression),
    )),

    recovery_expression: $ => prec.left(PREC.RECOVERY, seq(
      field('value', $._expression),
      'or',
      field('handler', $.block),
    )),

    _postfix_expression: $ => choice(
      $.index_expression,
      $.member_expression,
      $.method_call_expression,
      $.path_expression,
      $.call_expression,
      $.bubble_expression,
    ),

    index_expression: $ => prec.left(PREC.POSTFIX, seq(
      field('object', $._expression),
      '[',
      field('index', $._expression),
      ']',
    )),

    member_expression: $ => prec.left(PREC.MEMBER, seq(
      field('object', $._expression),
      ':',
      field('property', $.identifier),
    )),

    method_call_expression: $ => prec.left(PREC.MEMBER, seq(
      field('object', $._expression),
      ':',
      field('method', $.identifier),
      optional($.type_arguments),
      $.argument_list,
    )),

    path_expression: $ => prec.left(PREC.MEMBER, seq(
      field('scope', $._expression),
      '::',
      field('name', $.identifier),
      optional($.type_arguments),
      optional($.argument_list),
    )),

    call_expression: $ => prec.left(PREC.CALL, seq(
      field('function', choice($._expression, $.primitive_type)),
      optional($.type_arguments),
      $.argument_list,
    )),

    bubble_expression: $ => prec.left(PREC.POSTFIX, seq(
      field('value', $._expression),
      '?',
    )),

    argument_list: $ => seq(
      '(',
      optional(seq($._argument, repeat(seq(optional(','), $._argument)))),
      ')',
    ),

    _argument: $ => seq(
      optional('mut'),
      $._expression,
    ),

    _primary_expression: $ => choice(
      $.integer_literal,
      $.float_literal,
      $.boolean_literal,
      $.char_literal,
      $.raw_string_literal,
      $.regex_literal,
      $.string_literal,
      $.identifier,
      $.parenthesized_expression,
      $.vector_expression,
      $.map_expression,
      $.set_expression,
      $.pool_expression,
      $.handle_expression,
      $.struct_literal,
      $.tuple_literal,
      $.lambda_expression,
      $.if_expression,
      $.match_expression,
    ),

    parenthesized_expression: $ => seq('(', $._expression, ')'),

    vector_expression: $ => choice(
      seq('[', optional(seq($._expression, repeat(seq(optional(','), $._expression)))), ']'),
      seq(
        $.vector_type,
        optional(seq(
          '{',
          optional(seq($.vector_property, repeat(seq(optional(','), $.vector_property)))),
          '}',
        )),
      ),
    ),

    vector_property: $ => seq(
      field('name', choice('len', 'length', 'init', 'cap', 'capacity')),
      ':',
      field('value', $._expression),
    ),

    map_expression: $ => seq(
      $.map_type,
      optional(seq(
        '{',
        optional(seq($.map_entry, repeat(seq(optional(','), $.map_entry)))),
        '}',
      )),
    ),

    map_entry: $ => seq(
      field('key', $._expression),
      '->',
      field('value', $._expression),
    ),

    set_expression: $ => seq(
      $.set_type,
      optional(seq(
        '{',
        optional(seq($._expression, repeat(seq(optional(','), $._expression)))),
        '}',
      )),
    ),

    pool_expression: $ => $.pool_type,

    handle_expression: $ => $.handle_type,

    struct_literal: $ => seq(
      field('type', $.identifier),
      optional($.type_arguments),
      '{',
      optional(seq($.field_initializer, repeat(seq(optional(','), $.field_initializer)))),
      '}',
    ),

    field_initializer: $ => seq(
      field('name', $.identifier),
      optional(seq(':', field('value', $._expression))),
    ),

    tuple_literal: $ => seq(
      '@',
      '(',
      $.tuple_field,
      repeat(seq(optional(','), $.tuple_field)),
      ')',
    ),

    tuple_field: $ => seq(
      field('name', $.identifier),
      optional(seq(':', field('value', $._expression))),
    ),

    lambda_expression: $ => seq(
      'fn',
      $.lambda_parameter_list,
      choice(
        seq('->', $._expression),
        $.block,
      ),
    ),

    lambda_parameter_list: $ => seq(
      '(',
      optional(choice(
        seq($.parameter, repeat(seq(optional(','), $.parameter))),
        seq(
          optional('mut'), $.identifier,
          repeat(seq(',', optional('mut'), $.identifier)),
        ),
      )),
      ')',
    ),

    if_expression: $ => prec.right(seq(
      'if',
      field('condition', $._expression),
      'then',
      field('consequence', $._expression),
      'else',
      field('alternative', $._expression),
    )),

    match_expression: $ => seq(
      'match',
      field('value', $._expression),
      '{',
      repeat($.when_arm),
      optional($.else_arm),
      '}',
    ),

    when_arm: $ => seq(
      'when',
      $.pattern,
      repeat(seq(optional(','), $.pattern)),
      choice($.block, seq('->', $._expression)),
    ),

    else_arm: $ => seq(
      'else',
      choice($.block, seq('->', $._expression)),
    ),

    pattern: $ => choice(
      $.variant_pattern,
      $.boolean_literal,
      $.integer_literal,
      $.float_literal,
      $.char_literal,
      $.string_literal,
      $.identifier,
    ),

    variant_pattern: $ => prec.right(1, seq(
      field('type', $.identifier),
      optional($.type_arguments),
      '::',
      field('variant', $.identifier),
      optional(seq(
        '(',
        optional(choice(
          seq($.label_binding, repeat(seq(optional(','), $.label_binding))),
          seq($.pattern, repeat(seq(optional(','), $.pattern))),
        )),
        ')',
      )),
    )),

    label_binding: $ => seq(
      '@',
      field('field', $.identifier),
      optional(seq(':', field('alias', $.identifier))),
    ),

    // Literals
    identifier: _ => /[a-zA-Z_][a-zA-Z0-9_]*/,

    integer_literal: _ => token(choice(
      /0[xX][0-9a-fA-F](_?[0-9a-fA-F])*/,
      /0[bB][01](_?[01])*/,
      /[0-9](_?[0-9])*/,
    )),

    float_literal: _ => token(seq(
      /[0-9](_?[0-9])*/,
      '.',
      /[0-9](_?[0-9])*/,
      optional(/[eE][+-]?[0-9](_?[0-9])*/),
    )),

    boolean_literal: _ => choice('true', 'false'),

    char_literal: $ => seq(
      "'",
      choice(
        $.escape_sequence,
        /[^'\\]/,
      ),
      "'",
    ),

    raw_string_literal: _ => token(seq('r"', /[^"]*/, '"')),

    regex_literal: _ => token(seq('re"', /([^"\\]|\\.)*/, '"')),

    string_literal: $ => choice(
      seq(
        '"',
        repeat(choice(
          $.escape_sequence,
          $.interpolation,
          $.string_content,
        )),
        '"',
      ),
      seq(
        '"""',
        repeat(choice(
          $.escape_sequence,
          $.interpolation,
          $.multiline_string_content,
        )),
        '"""',
      ),
    ),

    string_content: _ => token.immediate(prec(1, /[^"\\$\n\r]+/)),

    multiline_string_content: _ => token.immediate(prec(1, /([^"\\$]|"[^"]|""[^"])+/)),

    escape_sequence: _ => token.immediate(/\\([ntr"\\'$]|x[0-9a-fA-F]{2}|u\{[0-9a-fA-F]+\})/),

    interpolation: $ => choice(
      seq(token.immediate('$'), field('name', $.identifier)),
      seq(token.immediate('$('), $._expression, ')'),
    ),
  },
});
