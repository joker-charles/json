### Description

This is a proposal, not a bug report.

Following your reply in [#5384](https://github.com/nlohmann/json/discussions/5384) (thank you for the detailed conditions), this issue proposes the minimal API surface for an opt-in C++26 P2996 static-reflection extension.

The proposal has been revised after the opt-in comparison requested there. The primary opt-in is now plain functions in `nlohmann::reflection`, opted in per namespace with a `using`-declaration pair; `enable<T>` and the `[[=nlohmann::json_serializable{}]]` annotation remain available as per-type routes. The comparison, the corrected results and the open design choices are in the comments below and on the [`reflection-5959`](https://github.com/joker-charles/json/tree/reflection-5959) branch.

The constraints from your reply are unchanged:

- separate add-on header(s), never included by `json.hpp` or `single_include`;
- public `basic_json` interface only — no reflection of `basic_json`'s private layout;
- no core-header changes in this effort, and no concepts-layer changes;
- flat structs only, with public non-static data members;
- no binary formats, enum/string mapping, or member rename/skip/default annotations in v1.

For packaging, the closest precedent is #5610 (an optional header plus a feature macro, with default behavior unchanged).

### Summary

| Item | Proposal | Notes |
|---|---|---|
| Header | `<nlohmann/reflection.hpp>` | Add-on; never included by `json.hpp` or `single_include`. The current experiment also ships `reflection_namespace.hpp` for the C2/C3 routes; whether to merge both into one header is question 5. |
| Primary opt-in | `using nlohmann::reflection::to_json;` / `using nlohmann::reflection::from_json;` in the type's namespace | Namespace-wide; structurally ineligible types are excluded by a constraint (see below). |
| Per-type alternatives | `nlohmann::reflection::enable<T>`, or `struct [[=nlohmann::json_serializable{}]] S` | Optional safety mode / sugar. |
| Feature macro | `JSON_USE_REFLECTION` | Undefined by default; consulted only by the add-on header. |

### Usage

The final API would expose the following. In the current experiment the wide namespace route is behind `JSON_REFLECTION_NAMESPACE_UNCONSTRAINED` and lives in `reflection_namespace.hpp`; if the direction is accepted, that mode should become the default surface.

```cpp
#define JSON_USE_REFLECTION
// Experiment only: the wide route is currently opt-in behind this flag.
#define JSON_REFLECTION_NAMESPACE_UNCONSTRAINED
#include <nlohmann/reflection_namespace.hpp>

namespace dto
{
struct point
{
    double x{};
    double y{};
};

// one declaration pair per namespace
using nlohmann::reflection::to_json;
using nlohmann::reflection::from_json;
}

nlohmann::json j = dto::point{1.0, 2.0};   // {"x":1.0,"y":2.0}
const auto p = j.get<dto::point>();        // round-trip
```

The per-type alternatives remain available when the namespace is not the right boundary:

```cpp
// per-type opt-in for a type you do not own; no `using` required
namespace nlohmann::reflection
{
template<> inline constexpr bool enable<third_party::widget> = true;
}

// optional sugar for a type you own
struct [[=nlohmann::json_serializable{}]] owned
{
    int id{};
};
```

The namespace is the boundary, deliberately:

- the using-declaration must be `using nlohmann::reflection::to_json;` / `using nlohmann::reflection::from_json;` — a `using namespace` directive is not found by ADL;
- it must appear in the type's own namespace, before the first use, and in every TU;
- it covers structurally eligible flat structs in that namespace (a non-inline nested namespace needs its own declaration);
- a non-template custom `to_json`/`from_json` still wins, so a type with its own serializer is unaffected; a fully generic custom `to_json` plus the reflection template is ambiguous;
- the opt-in is external to the type definition: ODR/visibility requires the declaration to be visible consistently before first use.

Precedence (verified by `tests/static-reflection/optin_conflicts.cpp`): an explicit `adl_serializer<T, void>` specialization wins over everything; annotation and `enable<T>` select an `adl_serializer` specialization and bypass a hand-written ADL serializer; namespace `using` goes through ADL, so a non-template hand-written serializer wins.

### Diagnostics and structural constraints

Flat structs only: complete classes with public non-static data members; no base classes, unions, private/protected members, anonymous members, reference members or const data members.

For the wide namespace route, the plain functions are constrained on a structural `is_flat_reflectable_v<T>` trait. Structurally ineligible types are therefore not candidates: `std::is_constructible_v<json, T>` stays false and they keep today's ordinary "no serialization path" error rather than failing inside the serializer body. A named member whose type is not JSON-serializable still gets a targeted `static_assert`.

The explicit per-type routes (annotation and `enable<T>`) keep their targeted `static_assert`s for the rejected shapes. One trade-off to decide (question 6): they still satisfy `std::is_constructible_v<json, T>` for a structurally invalid type until the conversion is instantiated; making them constraints as well would keep the trait honest but replace those diagnostics with the library's generic conversion error.

### Wire contract

- Keys are the member identifiers; serialization emits one key per member.
- `from_json` treats a missing key like `NLOHMANN_DEFINE_TYPE_*`: `out_of_range.403` (also for a missing key of type `std::optional`; a present `null` gives `nullopt`).
- A value of the wrong type gives `type_error.302`; a non-object top level gives `type_error.304`; extra keys are ignored.
- `WITH_NAMES`, `WITH_DEFAULT` and `ONLY_SERIALIZE` have no reflection-v1 equivalent; this is a complement, not a drop-in macro replacement.
- Nested annotated/enabled types use the normal serialization path; unannotated nested structs are not recursed into.
- There is no catch-all for unannotated types: e.g. `std::variant<int, float>` is not made constructible by including the header.

### What the first PR contains

No core-library changes. The experiment adds:

| File | Content |
|---|---|
| `include/nlohmann/reflection.hpp` (and, in the experiment, `reflection_namespace.hpp`) | annotation/open points + the shared public-API core; `enable<T>` and namespace `using` front-ends |
| `tests/src/unit-static_reflection.cpp` | doctest coverage, gated on `JSON_USE_REFLECTION`, C++26 target |
| `tests/CMakeLists.txt` | one C++26 target with `-freflection`; registered only for multi-header builds |
| `tests/static-reflection/` | runtime fixtures, both include layouts, the negative-compile harnesses, boundary/semantics/migration/precedence/delegation evidence, ODR TUs |
| `docs/mkdocs/docs/features/reflection.md` (+ nav) | user-facing feature page |
| `.github/workflows/ubuntu.yml` | one GCC 16 job (`ci_test_reflection_gcc16`) running the doctest and harnesses |

Whether the negative-compile harness ships in the first PR or stays branch-local, and whether the dedicated GCC 16 job is accepted as-is, were open questions in the original draft. The harness now has 14 annotation negative TUs plus the gate (15/15 checks) and 14 namespace negative TUs plus the gate (15/15 checks), including reference/const guards and the wide-route constraint cases. My recommendation is to ship it: the maintainer's review of #6040 asked for negative-compile tests, and this is the harness we already have.

### Experimental status and CI

Only GCC 16 implements P2996 today, so the extension stays experimental until a second implementation exists, and the API may change. With `JSON_USE_REFLECTION` undefined the add-on header is a no-op, so C++11–C++20 builds and the per-header self-containment check are unaffected. `JSON_USE_REFLECTION` is only consulted by the add-on header; a P2996 toolchain is required when it is defined (and both `__cpp_impl_reflection` and `__cpp_lib_reflection` are checked, because the header also needs `<meta>`).

The add-on is deliberately not amalgamated into `single_include`. The latest `develop` has a `nlohmann.json` module (`src/modules/json.cppm`); the add-on is header-only today and is not exported from that module. In a local test, importing `nlohmann.json` and then textually including the add-on hits GCC's known module redefinition issue (#5103); a separate `nlohmann.reflection` module (including the add-on headers in its global module fragment) did compile and round-trip on GCC 16.2.0. Whether a module interface is required for v1 is question 8.

### Verification

- `GXX=g++-16 bash tests/static-reflection/optin_matrix.sh` — 15/15 groups pass: runtime fixtures in split and `single_include` layouts, precedence, boundary/semantics/migration evidence, delegation fixtures, ODR TUs, both negative harnesses.
- `compile_fail.sh` — 15/15; `namespace_compile_fail.sh` — 15/15.
- `check_docs_examples.sh` — 3/3; the reflection doctest target — 6 cases / 42 assertions.
- Type-trait probe: `std::is_constructible_v<json, T>` is false for a wide-route type with a private member or base class (and for `std::variant<int, float>`), and remains true for a structurally eligible flat struct.
- Codegen, 40 types at `-O2`: C1/C2 objects are identical; C3 is in the same range (71,057 text bytes in one run, 71,003 in another; absolute numbers are compiler/run-specific). C3 compile time at `-O0` is within run-to-run noise of C1/C2.
- The add-on headers and branch fixtures were also run against the 2026-12-29 `develop` snapshot: `optin_matrix.sh` 15/15.

### Questions to settle

1. **Primary opt-in:** is the namespace-wide `using` route acceptable as the primary surface now that structurally ineligible types are excluded by a constraint? If not, `enable<T>` remains the per-type fallback.
2. **Namespace name:** `nlohmann::reflection`?
3. **`enable<T>`:** is the spelling/mechanism right, and should it stay in the same header?
4. **Annotation:** keep as optional sugar, or drop it?
5. **Header packaging:** one `<nlohmann/reflection.hpp>` or two headers?
6. **C1/C2 trait behavior:** should the explicit per-type routes also constrain structurally invalid types (`is_constructible_v` false, generic conversion error) or keep their targeted `static_assert` diagnostics? What is the preferred trade-off?
7. **Default wide mode:** should the namespace-wide route ship as the default (no `JSON_REFLECTION_NAMESPACE_UNCONSTRAINED`) with the constrained mode as an explicit opt-in?
8. **Modules:** should the extension be exported through a module interface, or is the header-only add-on acceptable for v1?

### Prototype

The mechanism and the full opt-in comparison are implemented and tested on [`joker-charles/json@reflection-5959`](https://github.com/joker-charles/json/tree/reflection-5959), based on `develop`; the add-on headers and fixtures were also run against the 2026-12-29 `develop` snapshot (see above). The original annotation-only prototype is on [`joker-charles/json@feature/static-reflection`](https://github.com/joker-charles/json/tree/feature/static-reflection).

Local verification (GCC 16.2.0, Debian sid, `-std=c++26 -freflection`):

```sh
GXX=g++-16 bash tests/static-reflection/optin_matrix.sh
GXX=g++-16 bash tests/static-reflection/compile_fail.sh
GXX=g++-16 bash tests/static-reflection/namespace_compile_fail.sh
GXX=g++-16 bash tests/static-reflection/check_docs_examples.sh
```
