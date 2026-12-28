# Modules and imports

Status: [Conformance results](../../conformance/STATUS.md)

## Syntax
Grammar productions: see `spec/grammar.ebnf` section `mod`.
A module header takes the form `module Name`. Another file loads it with `import Name`, reaching its members as `Name::member`, or with `from Name import a, b`, which brings the listed members into the current scope. Only top-level declarations marked `pub` are visible to importers, and a struct's fields are private to its module unless marked `pub` (STRUCT-20). `@@Testable` is a visibility marker that cannot be combined with `pub`. Imported modules cannot define `main`.

## Rules
- MOD-1: A module header, when present, begins the file with `module Name` naming the module. Directory modules require this header and single-file modules may omit it. [src: ParserTests.TestParseModuleAndImports; TranspilerCTests.TestTranspilerModuleCompilation; spec/decisions/D-200-directory-modules.md]
- MOD-2: `import Name` makes the public members of module `Name` reachable as `Name::member`, including functions (`Name::f(x)`) and structs (`Name::S { ... }`). [src: LANGUAGE_REFERENCE.md §6 "Modules and Imports"; TranspilerCTests.TestTranspilerModuleCompilation; ParserTests.TestStaticMemberAccessStructInitialization]
- MOD-3: `from Name import a, b` brings the named public members into the current scope so they are used without the `Name::` prefix. [src: LANGUAGE_REFERENCE.md §6 "Modules and Imports"; TranspilerCTests.TestTranspilerFromImport]
- MOD-5: A top-level declaration marked `pub` (`fn`, `struct`, `interface`, `enum`, `union`, or `val`, but never `var` or `val mut`) is importable by other modules via `Name::member` or `from Name import member` (`pub val` is a deeply immutable data constant, noting that a `pub val` holding a closure over a module-private `var` or `val mut` still observes and mutates that private binding via D-056); private top-level `var` and `val mut` declarations are allowed in non-root modules in strict textual order (VAR-7). [src: TranspilerCTests.TestTranspilerModuleCompilation; CheckerTests.TestNamespacedEntityVisibility; spec/decisions/D-163-visibility-and-testable.md; spec/decisions/D-182-union-payload-and-loop-variable-immutability.md; spec/decisions/D-183-val-mut-and-module-state.md]
- MOD-6: A name that is not listed in a `from` import is not brought into the importing scope. [src: LANGUAGE_REFERENCE.md §6 "Modules and Imports"]
- MOD-7: `import Name` and `from Name import ...` search the `modules/` directory of the importing file's directory and then each parent directory in turn; at each directory, they try `modules/<Name>.pino` first and then `modules/<name lowercased>.pino` before moving to the parent directory. [src: spec/decisions/D-063-module-file-lookup.md]
- MOD-8: A declaration marked `@@Testable` can be imported from a test file (a file named `*_test.pino` or a file inside a `test/` directory) and is private to its module for every other importing file. [src: spec/decisions/D-064-pub-testing-semantics.md; spec/decisions/D-163-visibility-and-testable.md]
- MOD-9: `import STD::Name` exposes `Name::member` and `from STD::Name import a, b` imports the named members under the usual visibility rules. Search only standard library roots in order, taking the first match: `PINO_STDLIB` if set, `stdlib/` in the importing directory and each ancestor nearest first, then `<exe_dir>/stdlib/`. Local `modules/` cannot shadow or supply a standard import. Unprefixed imports remain local. [src: spec/decisions/D-203-stdlib-modules.md] [no-case: native 0.6 feature outside the frozen C# suite]
- MOD-10: Each standard library root accepts `<Name>.pino` or a D-200 directory `<Name>/`. A single-file header is optional. Directory sources must declare `module Name` and load in UTF-8 filename order from direct `*.pino` children excluding `*_test.pino` and subdirectories. [src: spec/decisions/D-203-stdlib-modules.md] [no-case: native 0.6 feature outside the frozen C# suite]

## Errors
- MOD-E1: Using a struct that the module does not mark `pub`, as in `Name::S { ... }`, is rejected with a message containing "Struct 'Name::S' is not public" (with the real names). [src: CheckerTests.TestNamespacedEntityVisibility]
- MOD-E2: Using an interface that the module does not mark `pub` as a type is rejected with a message containing "Interface 'Name::I' is not public" (with the real names). [src: CheckerTests.TestNamespacedEntityVisibility]
- MOD-E3: Naming a struct that the module does not define, as in `Name::Missing { }`, is rejected with a message containing "Struct 'Missing' is not defined in module 'Name'" (with the real names). [src: CheckerTests.TestNamespacedEntityNotDefined]
- MOD-E4: An imported module that defines a `main` function is rejected with a type check error. [src: LANGUAGE_REFERENCE.md §6 "Modules and Imports"; CheckerTests.TestModuleMainFunctionRestriction]
- MOD-E5: Combining `pub` and `@@Testable` on one declaration, in either order, is rejected as a parse error. [src: ParserTests.TestParseModuleAndImports; spec/decisions/D-163-visibility-and-testable.md]
- MOD-E6: A qualified call `Name::f(...)` to a function that the module does not mark `pub` is rejected by the checker with a message containing "is private". [src: spec/decisions/D-062-private-function-access-across-modules.md]
- MOD-E7: `from Name import f` for a function that the module does not mark `pub` is rejected by the checker with a message containing "does not export". [src: spec/decisions/D-062-private-function-access-across-modules.md]
- MOD-E8: Importing a `@@Testable` declaration with `from Name import f` from a file that is not a test file is rejected by the checker with a message containing "does not export". [src: spec/decisions/D-064-pub-testing-semantics.md]
- MOD-E9: Marking a top-level `var` or `val mut` as `pub` (`pub var`, `pub val mut`) or `@@Testable` (`@@Testable var`, `@@Testable val mut`) is rejected by the checker with a message suggesting `pub val` or a `pub fn` (or a `@@Testable fn` for tests). [src: spec/decisions/D-163-visibility-and-testable.md; spec/decisions/D-182-union-payload-and-loop-variable-immutability.md; spec/decisions/D-183-val-mut-and-module-state.md]
- MOD-E10: Reject any spelling of the `STD::` prefix other than uppercase, including `std::`, in both import forms. Reject missing standard modules, directories without qualifying sources and file/directory ambiguity in the same root. [src: spec/decisions/D-203-stdlib-modules.md] [no-case: native 0.6 feature outside the frozen C# suite]

## Examples
Conformance cases: `conformance/modules/`. The helper modules they import are in `conformance/modules/modules/` and are not cases.

## Open questions
None.
