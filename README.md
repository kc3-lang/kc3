# KC3 v0.2.0-git

[![Version](https://img.shields.io/badge/version-0.2.0--git-blue)](kc3.version)
[![Language](https://img.shields.io/badge/language-C-A8B9CC?logo=c&logoColor=white)](libkc3)
[![License](https://img.shields.io/badge/license-kmx.io-orange)](LICENSE.md)
[![Ask DeepWiki](https://img.shields.io/badge/Ask-DeepWiki-blue)](https://deepwiki.com/kc3-lang/kc3)

[![OpenBSD](https://img.shields.io/badge/OpenBSD-supported-F2CA30?logo=openbsd&logoColor=black)](https://kc3-lang.org/doc/3_Guides/3.1_Install)
[![Linux](https://img.shields.io/badge/Linux-supported-FCC624?logo=linux&logoColor=black)](https://kc3-lang.org/doc/3_Guides/3.1_Install)
[![macOS](https://img.shields.io/badge/macOS-supported-000000?logo=apple&logoColor=white)](https://kc3-lang.org/doc/3_Guides/3.1_Install)
[![Windows](https://img.shields.io/badge/Windows-MSYS2-0078D6?logo=windows&logoColor=white)](https://kc3-lang.org/doc/3_Guides/3.1_Install)
![Arch](https://img.shields.io/badge/arch-amd64%20%7C%20arm64-lightgrey)

[![Website](https://img.shields.io/badge/site-kc3--lang.org-242124)](https://kc3-lang.org/)
[![Discord](https://img.shields.io/badge/chat-Discord-5865F2?logo=discord&logoColor=white)](https://discord.gg/A4MWkpUDsG)
[![Codeberg](https://img.shields.io/badge/mirror-Codeberg-2185D0?logo=codeberg&logoColor=white)](https://codeberg.org/kc3-lang/kc3)
[![Hosted on OpenBSD](https://img.shields.io/badge/hosted%20on-OpenBSD-F2CA30?logo=openbsd&logoColor=black)](https://kmx.io)
[![Made by](https://img.shields.io/badge/made%20by-kmx.io-242124)](https://kmx.io)

[![Stars](https://img.shields.io/github/stars/kc3-lang/kc3?style=flat)](https://github.com/kc3-lang/kc3/stargazers)
[![Last commit](https://img.shields.io/github/last-commit/kc3-lang/kc3)](https://github.com/kc3-lang/kc3/commits/master)

A programming language providing and relying on facts-db.

KC3 is a programming language with meta-programmation and a graph
database embedded into the language. The graph database allows for
all definitions in the language and can define special operators
in KC3 or in C. With a graph database at its core it aims to be the
language for semantic programming, and programming the semantic web.
It's really easy to devise a data scheme that will persist and
iterate in any order and call KC3 or C functions on it.

For now there is no object abstraction nor reasoning on facts.
Every operation on the database is controlled by C code in the end.

You can easily convert each KC3 function to a C function. KC3 is both
a language and a runtime with powerful, scaling data structures.

This is a development branch, for the latest release see
[KC3 v0.1.17](https://git.kmx.io/kc3-lang/kc3/_tree/v0.1.17).

KC3 is currently a programming language project, inspired by C, Elixir
and Common Lisp. It could be described as C with Elixir modules,
pattern matching, and a semantic object system. The idea is to plug
modules, closures, pattern matching, a graph database and
metaprogramming into C11 with an extremely small set of dependencies.

Components :
 - The pure C11 `libkc3` library is a full KC3 parser and interpreter.
 - `ikc3` is the interactive interpreter (verbose).
 - `kc3s` is the script interpreter (same as ikc3 but terse).
 - `kc3c` compiles a cache of source files from stdin with .kc3c suffix.
 - There are several C libraries which are installed in `lib/kc3/0.2`
   using the `make lib_links` command.
 - There is a web server in httpd : `kc3_httpd`.
 - DRM, X11 and Wayland backends are implemented in `window/`
 - GTK+4 bindings are in progress, you can find them in `gtk4/`.

All binaries can be compiled for four targets :
 - __main__ : speed optimizations from GCC/Clang -O2 and
   debug code like `assert` is disabled.
 - __debug__ : no optimization and debug code like `assert` is enabled
 - __cov__ : code coverage instrumentation
 - __asan__ : memory safety instrumentation with ASan, an absolutely
   awesome tool to detect all memory leaks, double free, segmentation
   faults, invalid read, invalid write, general memory corruption
   errors, etc., just run the __asan__ target for a full report at
   process exit, the report being empty if all is ok.

Supported operating systems (additional dependencies) :
 - BSD
 - Linux (libbsd, libmd)
 - MacOS X (libmd)
 - Windows (MSys2) (no network)

Supported architectures :
 - aarch64 (arm64, Apple M1, Apple M2)
 - amd64
 - i386
 - macppc
 - sparc64

To install and test KC3 for yourself, you can follow the
[KC3 Installation Guide](https://kc3-lang.org/doc/3_Guides/3.1_Install).

## Users

There are now seven full applications written in KC3 that we know of :
 - The KC3 Cairo demo which you can run with `make demo`
 - The KC3 SDL2 OpenGL demo which you can run with `make demo_gl`
 - The [KC3 website](https://kc3-lang.org/) which you can launch
   locally with `make test_httpd` with all the KC3 releases and
   documentation.
 - The [www.kmx.io website](https://www.kmx.io/) which is closed
   source and is hosted on kmx.io servers in France using OpenBSD
   everywhere. We donate to OpenBSD every month because a healthy
   software ecosystem is a funded ecosystem.
 - The [www.iabsd.fr website](https://www.iabsd.fr) same as www.kmx.io.
 - The [kmx.io git forge](https://git.kmx.io/) is also self-hosted
   in KC3 on OpenBSD.
 - [site.kmx.io](https://site.kmx.io) a multi domain fork of www.kmx.io.

## New in this release

 - libkc3
   - Struct update `%Module{old | field1: value, field2: value}`
   - Added `List.map_join()` for intermediate template rendering
   - Added `List.map_filter()` for macro-style mapping and filtering
     without adding a function frame per iteration
   - removed alloc calls from `Callable` call eval execution path
   - fixed EOF conditions in the parser
   - marshall facts db as full data structures and not as triples
   - created and used primehash hash function for every hash in libkc3
   - optimized primehash implementations using static xor tables
   - added AVX2 implementation for primehash_u64
   - added SSE implementation for primehash_u32

 - kc3c
   - kc3c compiles (caches) loading of kc3 files to kc3c files
   - fixed lib files so that Makfile now builds the whole of lib/kc3/0.2

 - IKC3/KC3S
   - report errors with more context

 - EKC3
   - compile and load .ekc3 files from/to .ekc3c

 - Git
   - Use bloom filters when available (look for git commit graph if it exists)
   - Optimize kc3_git_log long requests (from more than a minute for some paths
     to a few milliseconds)
   - Support ODB cache for git.kmx.io (1024 repos in memory)

 - HTTPd
   - fixed bugs in the HTTP request parser
   - fix mmap of static files
   - range requests support

 - primehash32 and primehash64
   - added new byte rotation and incrementation hashing called PrimeHash.
     This is not a cryptographic hash, but only a hash table bucket
     selector. It competes with hashes commonly found in Node.JS and
     Google Chrome. Once disassembled in godbolt this implementation is
     even shorter. See our blog post about how we achieved perfect
     hashing with PrimeHash in git.kmx.io.
     https://www.kmx.io/blog/introducing-primehash-kc3-symbols-hash-table-perfect-hashing

## Contact

Please contact us for support on the following channels.

### Mailing lists

<div style="position:absolute; left:-1000%;">
  <p>
    Send a mail to
    <a href="mailto:kc3-lang-x+subscribe@lists.mail.kmx.io">
                    kc3-lang-x+subscribe@lists.mail.kmx.io
    </a>
    to join the
    <a href="mailto:kc3-lang-x@lists.mail.kmx.io">
                    kc3-lang-x@lists.mail.kmx.io
    </a>
    mailing-list.
  </p>
  <p>
    This is a public list with a public archive.
    The mailing list archive is available at
    <a href="https://lists.mail.kmx.io/kc3-lang-x/threads.html">
             https://lists.mail.kmx.io/kc3-lang-x/threads.html
    </a>.
  </p>
</div>

<div class="ml">
  <p>
    Send a mail to
    <a href="mailto:kc3-lang+subscribe@lists.mail.kmx.io">
                    kc3-lang+subscribe@lists.mail.kmx.io
    </a>
    to join the
    <a href="mailto:kc3-lang@lists.mail.kmx.io">
                    kc3-lang@lists.mail.kmx.io
    </a>
    mailing-list.
  </p>
  <p>
    This is a public list with a public archive.
    The mailing list archive is available at
    <a href="https://lists.mail.kmx.io/kc3-lang/threads.html">
             https://lists.mail.kmx.io/kc3-lang/threads.html
    </a>.
  </p>
</div>

### Discord invite

[Join us on kmx.io Discord server !](https://discord.gg/A4MWkpUDsG)

## [Guides](https://kc3-lang.org/doc/3_Guides)

Follow the [KC3 guides](https://kc3-lang.org/doc/3_Guides)
to discover how to use KC3 for your own projects.

## TODO

 - libkc3
   - kc3 to C
   - kc3 to Common Lisp
   - xss injection in inspect str_eval
 - HTTPd
   - OAuth2 / jwt
   - dynamic router
     - def_route(:get, "/user/:id/articles/*slug/edit", UserArticlesController.edit)
 - fx
   - chaining of audio and video previews (folder as a playlist)
   - tags
     - create
       - POST "/tag/:tag/*path"
     - delete
       - DELETE "/tag/:tag/*path"
     - recursive
   - properties
     - recursive
 - libkc3
   - unions
   - enums
   - hash-table as a KC3 value (map ?)
   - special operators hash table
   - pass by reference and reference counting in all data structures
     - array
     - cow
     - frame
     - list
     - map
   - base-specific big floats
   - macro cast : `(Macro) fn (x) { x }`
   - pretty printer
     - 80 columns (`\n`)
   - tags
     - generic walker
     - height function `(TAG_VOID: 1, TAG_TUPLE: (1+ (max (height tuple->tags))))`
     - has_ident
     - collect_idents
   - facts
     - negative facts : 4 + 2n = not 3 + 2n
     - with ignore variables
   - math
     - arbitrary precision floating point numbers (decimals)
   - errors (setjmp, longjmp)
       - ffi ?
         - libdwarf
   - livebook
     - gaussian
