# Documentation audit

Date: 2026-12-30.

This audit covers the 68 English and French Markdown files under `doc/`.
Findings were checked against the repository source and, where applicable,
the local `ikc3` interpreter. External release downloads and package
repository availability were not verified. This document records findings;
it does not apply the suggested corrections.

Unless stated otherwise, a finding affects both language versions. Links
point to the English version, with French references where the examples
differ. Line references describe the files at the time of this audit.

## Functional and technical errors

### 1. Incorrect return type for `plist_map`

Location: [Callable, line 16](1_KC3/1.05_Callable.en.md#L16).

The declaration uses `cfn Tag "plist_map" (List, Callable, Result)`.
The C function takes a `p_list *` destination and returns `p_list *`, so
the KC3 return type must be `List`. Declaring `Tag` gives the destination
the wrong representation and creates an ABI mismatch.

Correction: use `cfn List "plist_map" (List, Callable, Result)`, matching
`lib/kc3/0.2/list.kc3` and `libkc3/plist.h`.

### 2. Incorrect `str_init` signature

Location: [Callable, line 98](1_KC3/1.05_Callable.en.md#L98).

The example `cfn Str "str_init" (Result, Str)` supplies two C arguments,
but `str_init` takes four: destination, allocation to free, size, and
data pointer. The two-argument copy operation is `str_init_copy`.

Correction: use `cfn Str "str_init_copy" (Result, Str)`. Calling this
declaration with `"abc"` was verified to return `"abc"`.

### 3. Syntax errors in callable declarations

Locations: [Callable, line 15](1_KC3/1.05_Callable.en.md#L15) and
[line 41](1_KC3/1.05_Callable.en.md#L41).

The module example omits `do` after `defmodule List`. The macro example
uses the reserved word `do` as an unescaped identifier. Both documented
forms fail in the interpreter.

Corrections:

```elixir
defmodule List do
  def map = cfn List "plist_map" (List, Callable, Result)
end
```

```elixir
def _"do" = cfn_macro Tag "plist_do" (Tag, Tag, Tag, Result)
```

### 4. Wrong pointer indirection for `TLS*`

Location: [Callable, line 94](1_KC3/1.05_Callable.en.md#L94).

The text says that `TLS*` is passed as the underlying `struct tls *`.
Current wrappers such as `kc3_facts_accept` receive `p_tls *`, which is
`struct tls **`, rather than the underlying handle directly.

Correction: explain the pointer representation used by the KC3 FFI and
match examples to the actual wrapper signatures.

### 5. Missing pin operator in map destructuring

Location: [Tutorial, line 14](3_Guides/3.5_Tutorial.en.md#L14).

The example uses `%{id: id, title: "My title", message: message} = a`.
This fails with an unbound-identifier error. The existing map must be
pinned, as it is in the Map reference chapter.

Correction: use `= ^ a`. The corrected example was verified to bind
`id` and `message` successfully.

### 6. The operator tutorial does not define the operator

Locations: [English tutorial, line 237](3_Guides/3.5_Tutorial.en.md#L237)
and [French tutorial, line 249](3_Guides/3.5_Tutorial.fr.md#L249).

The English example references nonexistent `KC3.Operator`. The French
example uses `KC3.Op`, but supplies `symbol_value` instead of `callable`,
leaves the default arity of two, and never registers the operator.
Consequently, the later `double 21` example fails.

Correction: register a unary operator with `defoperator`. The following
declaration was verified inside the example module:

```elixir
defoperator %KC3.Op{sym: :double, arity: 1,
                   callable: fn (x) { x * 2 }}
```

### 7. Incorrect parentheses requirement for `unquote`

Location: [Quote, line 12](1_KC3/1.18_Quote.en.md#L12).

The text says that `unquote` requires parentheses. The current syntax is
`unquote x`; `unquote(x)` is parsed as a function call and fails when
evaluated because that function is not defined.

Correction: document `unquote x`, update the displayed macro output,
and correct the parenthesized examples in the Introduction chapter.
The macro using `unquote x` was verified to return `42` for `m(41)`.

### 8. `Cow.freeze` is not exposed by the module

Location: [Cow, line 4](1_KC3/1.09_Cow.en.md#L4).

The page instructs readers to call `Cow.freeze`, but the current Cow
module has no such binding. Evaluating it reports an unbound identifier.

Correction: describe the currently available KC3 interface, or explicitly
identify `cow_freeze` as a C function until a KC3 binding exists.

### 9. Incorrect integer-type outputs

Location: [Integer, line 23](1_KC3/1.14_Integer.en.md#L23).

Three signed minimum values are shown with types one size too large.
The interpreter returns:

| Expression | Documented type | Actual type |
| --- | --- | --- |
| `type(-128)` | `S16` | `S8` |
| `type(-32768)` | `S32` | `S16` |
| `type(-2147483648)` | `S64` | `S32` |

### 10. Incomplete description of false values

Location: [Bool, line 8](1_KC3/1.04_Bool.en.md#L8).

The text says everything except integer zero and the NUL character is
true. Floating zero, zero ratios, zero complex numbers, null pointers,
`void`, and `false` also convert to false.

Correction: describe these cases consistently with `bool_init_cast` in
`libkc3/bool.c`. Representative casts were verified in the interpreter.

### 11. Replication examples lack valid TLS setup

Locations: [Facts, line 140](1_KC3/1.25_Facts.en.md#L140) and
[line 157](1_KC3/1.25_Facts.en.md#L157).

The client example uses an undefined `tls_config`. The server example
supplies an unbound `?` where a `TLS*` value is expected. Neither example
provides the initialization needed to run it as written. The displayed
`true` results also disagree with the bindings' declared return types.

Correction: show the required `TLS.Config*` and `TLS*` initialization,
then update expected results to match the bindings. These findings were
checked against source signatures; no network connections were opened.

### 12. Incorrect documented arity for `Facts.open`

Location: [Facts, line 21](1_KC3/1.25_Facts.en.md#L21).

The prose says that `Facts.open` takes a database and pathname. The KC3
binding takes only the pathname and returns a database pointer. The
later `Config` example already uses the correct call.

Correction: describe the one-argument KC3 API separately from any C API.

### 13. The tutorial's operator query returns nothing

Location: [Tutorial, line 261](3_Guides/3.5_Tutorial.en.md#L261).

The query using subject `KC3` and predicate `:operator` returns `void`,
not the displayed operator names. The French variant using `:op` also
returns `void`.

Correction: use the working join query in the Facts chapter, which
queries `:is_a, :op` and `:op_sym`, and regenerate the expected output.

### 14. Outdated Facts callback output

Location: [Facts, line 105](1_KC3/1.25_Facts.en.md#L105).

The callback receives a `%FactW{}` structure. `puts(inspect(fact))`
prints its `subject`, `predicate`, `object`, and `id` fields, not the
documented three-element tuple. The interpreter also displays the
callback result after the printed structure.

Correction: regenerate this transcript with the current interpreter.

### 15. Outdated live-editing example for `List.reverse`

Location: [Structure, line 86](3_Guides/3.4_Structure.en.md#L86).

The guide asks readers to replace a KC3 implementation that no longer
exists in `list.kc3`: `List.reverse` is now a C binding. The proposed
implementation also uses `()` where an empty list should be `[]`.

Correction: update the starting definition and use `[]` for the
accumulator, or choose another function for the live-editing example.
The recursive implementation with `[]` was verified independently.

### 16. Installation commands leave the wrong working directory

Location: [Install, line 71](3_Guides/3.1_Install.en.md#L71).

The dependency instructions enter `runj`, then enter a nested
`kmx_sort`, without returning to the KC3 source directory before the
compilation instructions. Following the commands sequentially therefore
runs the later `./configure` and `make` in the wrong project.

Correction: use subshells for dependency builds or explicitly restore
the KC3 working directory.

### 17. Missing Debian build dependency

Location: [Install, line 89](3_Guides/3.1_Install.en.md#L89).

The dependency list omits `libqrencode-dev`. The default build includes
the `qrencode` component, whose source includes `<qrencode.h>` and whose
configuration uses `libqrencode`.

Correction: add `libqrencode-dev` to the Debian dependency command.

### 18. Incorrect dot-product formula

Location: [Struct, line 11](1_KC3/1.21_Struct.en.md#L11).

The repeated dot-product example uses `a.x * b.y + a.y * b.y`.

Correction: use `a.x * b.x + a.y * b.y` throughout the examples and
their expected output.

### 19. Unsupported machine-instruction bound

Location: [Documentation index, line 7](index.en.md#L7).

Logarithmic complexity does not imply fewer than 30 machine instructions
for a billion triples. Comparisons, constant factors, and the number of
query results contribute to the work performed. A complexity statement
must also identify which operation it describes.

Correction: describe the expected complexity of specific index
operations without presenting the logarithm as a machine-instruction
count or a bound on arbitrary queries.

### 20. Incorrect register-based optimization explanation

Location: [Callable, line 117](1_KC3/1.05_Callable.en.md#L117).

The explanation suggests that the first pointer argument and return
value will use `rax`, eliminating moves. Under the local x86-64 System V
ABI, the first pointer argument arrives in `rdi` and the return value
uses `rax`. Compiling a function that simply returns its first pointer
argument produces a `movq %rdi, %rax` instruction.

Correction: make any optimization claim specific to an ABI and measured
generated code; putting `Result` first does not inherently remove moves.

## Smaller inconsistencies and omissions

### 21. Stale C99 references

Locations: [Introduction, line 7](1_KC3/1.01_Introduction.en.md#L7) and
[Structure, line 6](3_Guides/3.4_Structure.en.md#L6).

The English introduction and both Structure guides refer to C99, while
the current build uses C11. The French introduction already says C11.

### 22. Incorrect evaluator source references

Location: [Structure, line 31](3_Guides/3.4_Structure.en.md#L31).

The listed evaluation functions are implemented in `libkc3/env_eval.c`,
not `libkc3/env.c`. The block evaluator is named `env_eval_do_block`,
not `env_eval_block`.

### 23. Outdated `List.map` argument type

Location: [List, line 25](1_KC3/1.15_List.en.md#L25).

`List.map` accepts `Callable`, not only `Fn`. Update the signature to
reflect support for both KC3 and C functions.

### 24. Missing availability caveat for F128

Location: [F128, line 3](1_KC3/1.12_F128.en.md#L3).

The page should state that availability depends on the build's
`HAVE_F128` support. The example fails on the local build where that
support is unavailable.

### 25. Reference to a nonexistent Packages section

Location: [Sym, line 11](1_KC3/1.22_Sym.en.md#L11).

The text says to see Packages, but no such section exists in the
documentation. Use the module terminology and link to the Introduction's
Modules section.

### 26. Incorrect spelling of `unwind_protect`

Location: [English tutorial, line 193](3_Guides/3.5_Tutorial.en.md#L193).

The function is written as `unwind-protect`; the KC3 name is
`unwind_protect`. The French tutorial already uses the correct spelling.
