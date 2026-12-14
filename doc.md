# Documentation audit

This audit covers all 66 Markdown files matching `doc/*/*.md`. The review
compared the documentation with the current KC3 source and exercised selected
examples with the built `ikc3` interpreter. No external package or URL
availability was verified.

## Broken examples and obsolete APIs

### Tutorial map example

The map tutorial assigns `a = %{}` but shows the previous non-empty map as its
output. The following destructuring therefore fails because `a` is empty:

- [English tutorial](doc/3_Guides/3.5_Tutorial.en.md#L14)
- [French tutorial](doc/3_Guides/3.5_Tutorial.fr.md#L14)

### Other obsolete tutorial APIs

The tutorial contains several calls which fail with the current interpreter:

- `access(a, :id)` passes a `Sym` where `KC3.access` requires a `List`, such as
  `[:id]`: [English example](doc/3_Guides/3.5_Tutorial.en.md#L38) and
  [French example](doc/3_Guides/3.5_Tutorial.fr.md#L40).
- `%KC3.Operator{...}` no longer exists. The current type is `%KC3.Op{...}` and
  its function field is named `callable`:
  [English example](doc/3_Guides/3.5_Tutorial.en.md#L239),
  [French example](doc/3_Guides/3.5_Tutorial.fr.md#L251), and
  [current definition](lib/kc3/0.2/kc3/op.kc3#L13).
- `Facts.env_facts()` no longer exists. The current function is
  `Facts.env_db()`:
  [English example](doc/3_Guides/3.5_Tutorial.en.md#L263),
  [French example](doc/3_Guides/3.5_Tutorial.fr.md#L276), and
  [current definition](lib/kc3/0.2/facts.kc3#L80).

### Facts API

The Facts documentation uses several outdated signatures:

- It describes and demonstrates `Facts.open(db, path)`, while the current API
  is `Facts.open(path)`:
  [English documentation](doc/1_KC3/1.25_Facts.en.md#L20),
  [French documentation](doc/1_KC3/1.25_Facts.fr.md#L21), and
  [current signature](lib/kc3/0.2/facts.kc3#L93).
- `Facts.connect` now requires a fourth TLS configuration argument, but the
  examples supply only the database, host, and service.
- `Facts.accept` now requires a TLS argument, but the examples supply only the
  database and socket:
  [English networking examples](doc/1_KC3/1.25_Facts.en.md#L128),
  [French networking examples](doc/1_KC3/1.25_Facts.fr.md#L154), and
  [current signatures](lib/kc3/0.2/facts.kc3#L42).
- The example displays the result of `Facts.database()` as `(Ptr)`, while the
  current interpreter displays a `Facts*`:
  [English example](doc/1_KC3/1.25_Facts.en.md#L96) and
  [French example](doc/1_KC3/1.25_Facts.fr.md#L122).

### Cow API

Both Cow pages recommend calling `Cow.freeze`, but the KC3 `Cow` module does
not expose that function. Calling it produces an unresolved identifier error:
# 1.9 Cow

`Cow` is a copy on write data structure based on `List`.
You can call `Cow.freeze` to get a read-only value. Call it as many
times as you want and each time a new writable `Tag` will be added to
the `Cow`.

## 1.9.1 Examples

```elixir
ikc3> c = cow %{a: 1, b: 2}
cow %{a: 1,
      b: 2}
```

---

Top : [KC3 documentation](../)

Previous : [1.08 Complex](1.08_Complex)

Next : [1.10 F32](1.10_F32)

- [English documentation](doc/1_KC3/1.09_Cow.en.md#L3)
- [French documentation](doc/1_KC3/1.09_Cow.fr.md#L3)
- [Current Cow module](lib/kc3/0.2/cow.kc3#L13)

### Structure guide

The live-editing exercise instructs the reader to replace a KC3 implementation
of `List.reverse`. That snippet is no longer present in `list.kc3`;
`List.reverse` is currently a C function wrapper:

- [English guide](doc/3_Guides/3.4_Structure.en.md#L77)
- [French guide](doc/3_Guides/3.4_Structure.fr.md#L77)
- [Current List.reverse definition](lib/kc3/0.2/list.kc3#L65)

The same guide refers readers to `env_eval_block` in `libkc3/env.c`. The
current function is named `env_eval_do_block` and is implemented in
`libkc3/env_eval.c`:

- [English guide](doc/3_Guides/3.4_Structure.en.md#L29)
- [French guide](doc/3_Guides/3.4_Structure.fr.md#L29)
- [Current declaration](libkc3/env_eval.h#L23)

## Other inconsistencies

### Array and List function descriptions

The Array page shows `List.to_array` using the obsolete C symbol
`kc3_list_to_array`. The interpreter currently reports
`kc3_plist_to_array`:

- [English Array page](doc/1_KC3/1.02_Array.en.md#L22)
- [French Array page](doc/1_KC3/1.02_Array.fr.md#L22)
- [Current definition](lib/kc3/0.2/list.kc3#L73)

The List pages describe `List.map` as accepting `Fn`, while its current
signature accepts `Callable`:

- [English List page](doc/1_KC3/1.15_List.en.md#L22)
- [French List page](doc/1_KC3/1.15_List.fr.md#L26)
- [Current definition](lib/kc3/0.2/list.kc3#L55)

### Quote and unquote syntax

The Quote pages say that `unquote` takes parentheses, but their working macro
examples use `unquote x`. These forms do not parse with identical semantics:

- [English prose](doc/1_KC3/1.18_Quote.en.md#L12) and
  [example](doc/1_KC3/1.18_Quote.en.md#L29)
- [French prose](doc/1_KC3/1.18_Quote.fr.md#L13) and
  [example](doc/1_KC3/1.18_Quote.fr.md#L35)

### C language version

The English introduction and both Structure guides describe libkc3 as C99.
The current build uses C11, and the French introduction already says C11:

- [English introduction](doc/1_KC3/1.01_Introduction.en.md#L3)
- [English Structure guide](doc/3_Guides/3.4_Structure.en.md#L4)
- [French Structure guide](doc/3_Guides/3.4_Structure.fr.md#L3)
- [Current build configuration](config_common#L4)

### Markdown heading structure

Several pages have malformed or inconsistent heading levels:

- The English Facts subsections `1.25.1` and `1.25.2` use additional H1
  headings, and their children consequently use H2:
  [Facts page](doc/1_KC3/1.25_Facts.en.md#L91).
- Both Structure guides start at H2 and have no H1:
  [English](doc/3_Guides/3.4_Structure.en.md#L2) and
  [French](doc/3_Guides/3.4_Structure.fr.md#L1).
- The French introduction has two duplicate `## Exemple` headings under its
  Modules section:
  [first occurrence](doc/1_KC3/1.01_Introduction.fr.md#L31) and
  [second occurrence](doc/1_KC3/1.01_Introduction.fr.md#L45).

### Installation guide package list

The English installation guide's binary package list omits macOS, although
the following section explicitly documents a macOS package. The French list
includes macOS:

- [English guide](doc/3_Guides/3.1_Install.en.md#L5)
- [French guide](doc/3_Guides/3.1_Install.fr.md#L6)

## Checks that passed

- All fenced code blocks are balanced.
- Every English document in the reviewed set has a French counterpart.
- The reviewed Markdown files currently have identical copies under
  `test/httpd/doc`. Changes must keep both trees synchronized unless one tree
  is generated from the other.

