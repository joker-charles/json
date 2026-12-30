# Opt-in comparison: type annotation vs reflection-namespace functions

Status: experiment for [issue #5959](https://github.com/nlohmann/json/issues/5959)
and the maintainer's request in
[discussion #5384](https://github.com/nlohmann/json/discussions/5384)
("please compare both opt-in styles in your API issue. Nothing is decided yet.").

This document compares the **opt-in mechanisms** on the same public-API-only
serialization core. It is not a comparison of the retired `refl2` codec: the
legacy branch is used only as evidence for why a catch-all and private-layout
reflection were dropped.

Toolchain: `g++-16 16.2.0`, `-std=c++26 -freflection`, nlohmann/json 3.12.0,
Ubuntu x86-64. All numbers below are single-toolchain measurements; the durable
part is the method and the same-toolchain comparison.

---

## 1. The opt-in routes

### A. Type annotation (current issue #5959)

```cpp
struct [[=nlohmann::json_serializable{}]] point
{
    double x{};
    double y{};
};
```

A constrained partial specialization of `adl_serializer<T, void>` is selected
for annotated types. `basic_json`'s constructor and `get<T>()` call it
directly; no ADL and no `using` declaration are involved.

### B1. Per-type `nlohmann::reflection::enable<T>` (Anketell's addendum)

```cpp
namespace third_party
{
struct widget { int id{}; };
} // namespace third_party

namespace nlohmann::reflection
{
template<> inline constexpr bool enable<third_party::widget> = true;
}
```

A constrained `adl_serializer` specialization (in
`reflection_namespace.hpp`) forwards to the plain functions
`nlohmann::reflection::to_json/from_json`. This is the route for a type you do
not own: it needs neither an annotation nor a `using` declaration, and the
third-party namespace does not have to be reopened.

### B2. Namespace-wide `using` (Anketell's first proposal)

```cpp
namespace dm
{
using nlohmann::reflection::to_json;
using nlohmann::reflection::from_json;
}
```

The functions are ordinary templates. The `using`-declaration introduces them
into `dm`, which is an associated namespace of `dm::T`; the library's internal
unqualified `to_json(j, t)` / `from_json(j, t)` find them through ADL.

There are two modes:

- **constrained (default)**: the functions are constrained on
  `is_reflectable_v<T>` (annotation or `enable<T>`). `using` alone is only a
  visibility declaration; it does **not** opt a type in.
- **unconstrained** (`JSON_REFLECTION_NAMESPACE_UNCONSTRAINED`): `using` alone
  opts in every structurally eligible flat struct in the namespace. The
  functions remain constrained on `is_flat_reflectable_v<T>`, so a union, a
  type with a base or non-public member, an anonymous member, or a
  reference/const member is not a candidate and keeps today's "no serialization
  path" error (`std::is_constructible_v<json, T>` stays false). A member that
  is itself unserializable still reaches the serializer body and its targeted
  `static_assert`.

### C. Annotation as optional sugar

Both per-type routes end in an `adl_serializer` specialization, so annotation is
no longer the only entry point. In the current experiment `enable<T>` uses the
forwarding specialization and annotation keeps its existing dedicated
specialization; the serialization behavior is the same (both call the shared
core) and the precedence is tested below.

---

## 2. Results

### 2.1 Opt-in scope and declaration cost

| Criterion | A annotation | B1 `enable<T>` | B2 `using` (constrained) | B2 `using` (unconstrained) |
|---|---|---|---|---|
| Opt-in unit | type | type | none — visibility only | namespace |
| Declarations per type | 1 (on the definition) | 1 (in `nlohmann::reflection`) | 0 (but a type still needs `enable<T>`/annotation) | 0 per type |
| Declarations per namespace | 0 | 0 | 1 `using` | 1 `using` |
| Works for a type you do not own | no | **yes** | only via `enable<T>` | yes, if the namespace can be reopened |
| Works for `std::` or a closed namespace | no | **yes** | only via `enable<T>` | no |
| Type definition depends on nlohmann | yes | **no** | no | no |
| Unannotated/unenabled types unchanged | yes | yes | yes | **no** |
| Unsupported type with opt-in | targeted `static_assert` | targeted `static_assert` | n/a (not an opt-in) | structural errors excluded by constraint (`is_constructible_v` false); member-type errors get a targeted `static_assert` |

The decisive result is the "type you do not own" row: `enable<T>` is the only
route that covers both owned and unowned types without touching the type
definition or reopening its namespace. It is one declaration in a serialization
header. `enable<T>` alone is sufficient: the forwarding `adl_serializer`
specialization is selected before ADL, so no `using` declaration is needed
(`reflection_namespace.cpp` asserts a third-party type with neither an
annotation nor a `using`).

### 2.2 Which serializer wins

Verified by `tests/static-reflection/optin_conflicts.cpp`:

| Scenario | Winner | Why |
|---|---|---|
| annotation + custom ADL `to_json` | annotation | `adl_serializer` specialization bypasses ADL |
| `enable<T>` + custom ADL `to_json` | `enable<T>` | forwarding `adl_serializer` specialization bypasses ADL |
| `using` only + custom ADL `to_json` (either mode) | custom | ADL overload resolution prefers the non-template |
| `enable<T>` + `using` + custom ADL | `enable<T>` | the `adl_serializer` specialization is selected first |
| annotation + `enable<T>` + custom ADL | annotation | dedicated annotation specialization; no ambiguity |
| annotation + `NLOHMANN_DEFINE_TYPE_*` (macro lists only `x`) | annotation | annotation sees every member |
| `enable<T>` + `NLOHMANN_DEFINE_TYPE_*` | `enable<T>` | forwarding specialization bypasses the macro's ADL function |
| `using` only + `NLOHMANN_DEFINE_TYPE_*` (either mode) | macro | non-template ADL function wins |
| `using` only + fully generic custom `to_json` (unconstrained) | ambiguous | neither function template is more specialized |
| explicit `adl_serializer<T, void>` + `enable<T>` | explicit specialization | user customization point is most specific |

The asymmetry is the main design consequence:
**annotation and `enable<T>` silently own the type; namespace `using` composes
with custom serializers.** That is why the primary recommendation is C3. If
`enable<T>` is kept as a per-type safety mode, a compile-time diagnostic when a
custom ADL serializer is also visible would be safer than silently ignoring it.

The generic-custom row is a `using`-only edge case: a fully generic user
`to_json(BasicJsonType&, const T&)` in the same namespace is not partially
ordered against the reflection template and is ambiguous
(`namespace_compile_fail/cf_wide_generic_ambiguity.cpp`). A non-template custom
serializer is fine.

### 2.3 Namespace scope

- A `using`-declaration is effective for the namespace it appears in. It is
  **not** inherited by a non-inline nested namespace:
  `outer_scope::inner::nested` is not covered by a `using` in `outer_scope`
  (`reflection_namespace.cpp` asserts this).
- The `enable<T>` route does not depend on namespace nesting at all.
- A type in `std` (or another namespace you must not reopen) cannot use the
  `using` route; `enable<T>` and an explicit `adl_serializer` specialization are
  the options.

### 2.4 Visibility and ODR

`using` and `enable<T>` are external declarations, not part of the type
definition. They must be visible **before the first instantiation** that asks
`has_to_json`/`has_from_json`, and consistently in every TU.

`tests/static-reflection/optin_odr/` demonstrates the hazard: `a.cpp` sees
`enable<odr::type>` and asserts `is_constructible_v<json, odr::type> == true`;
`b.cpp` does not see it and asserts the opposite. Both TUs compile. This is an
ODR/IFNDR hazard, not a diagnostic.

Practical rule: put the opt-in (`enable<T>`, `using`, or the annotation) in a
shared header included before any JSON conversion in every TU. Annotation is
structurally safer because it travels with the type definition.

`namespace_compile_fail/cf_ns_enable_after_use.cpp` and
`cf_wide_using_after_use.cpp` lock the "must precede first use" rule.

### 2.5 Diagnostics

For an enabled type with an unsupported member, the `enable<T>` route produces
the same targeted `static_assert` as annotation
(`namespace_compile_fail/cf_ns_unsupported_member.cpp`). The unconstrained
`using` route instead excludes a structurally ineligible type (for example a
private member) with the constraint: it is not a candidate, so
`is_constructible_v` is false and the user gets the library's ordinary
"conversion ... requested" error rather than a serializer-body assertion. A
member that is itself unserializable still reaches the body's targeted
`static_assert` (`namespace_compile_fail/cf_ns_unsupported_member.cpp`).

`using`-only in the constrained mode keeps the main library's error
(`conversion from 'dm::plain' to non-scalar type ... requested`), which is the
same diagnostic an unannotated type gets today.

### 2.6 Code size and compile time

A 40-type fixture with two members per type was compiled at `-O2 -c` with A,
B1 and the wide B2 route (`tests/static-reflection/measure_optin.sh`, GCC
16.2.0):

| | text | data | bss |
|---|---|---|---|
| annotation | 71,057 | 136 | 0 |
| `enable<T>` | 71,057 | 136 | 0 |
| wide `using` | 71,057 | 136 | 0 |

All three front-ends call the same `detail::reflection_flat::to_object/
from_object` core, so the object sizes are essentially the same. The durable
claim is the C1/C2 identity (both are `adl_serializer` specializations); C3
goes through ADL and was measured separately: one run gave 71,057 for C1/C2
and 71,003 for C3 (54 bytes, 0.08%, smaller), while the same run above gave
71,057 for all three. Absolute text size is environment-specific. A three-run
`-O0` wall-time check was 1.64–1.66 s (A), 1.55–1.62 s (B1) and 1.60–1.68 s
(C3): within run-to-run noise; no claim of a systematic difference. This is
still **not** a claim of zero overhead versus the macro path (the legacy branch
measured a per-type reflection cost).

### 2.7 Boundary evidence

`tests/static-reflection/boundary_matrix.cpp` and the two negative harnesses
cover the shared access/type contract:

| Case | Result |
|---|---|
| named bit-field | supported, round-trips (`{"x":3,"y":7}`) |
| unnamed bit-field | not a subobject, not emitted |
| non-default-constructible | `from_json(existing)` works; `json.get<T>()` keeps the library's default-constructibility rule |
| standalone polymorphic type (no base) | data members only; dynamic type is not part of the format |
| private/protected, any base, union, anonymous member | rejected with the existing targeted `static_assert` |
| reference member | rejected: `does not support reference members; use a value member or a custom serializer` |
| const data member | rejected: `does not support const data members; use a non-const member or a custom serializer` |

The reference/const guards were added after the experiment showed their
`from_json` previously failed with a library-internal error
(`get() cannot be used with reference types`) rather than an actionable
diagnostic. They apply to all three opt-in routes because the core is shared.

### 2.8 Semantics and migration evidence

`tests/static-reflection/semantics_matrix.cpp` locks the wire contract:

| Input | Reflection | Plain macro |
|---|---|---|
| missing scalar / nested key | 403 | 403 |
| missing `optional` key | **403** | 403 |
| present `null` for `optional` | `nullopt` | `nullopt` |
| `null`/wrong scalar type | 302 | 302 |
| wrong container type | 302 | 302 |
| top-level array / null | 304 | 304 |
| extra key | ignored | ignored |

`_WITH_DEFAULT` remains a real gap: missing keys are filled from a default
object there, while reflection v1 throws 403. `tests/static-reflection/
migration_matrix.cpp` also shows `WITH_NAMES` renames keys and
`ONLY_SERIALIZE` omits `from_json`, neither of which reflection v1 can express.

Consequently v1 is a **complement**, not a drop-in replacement; replacement
would require rename/skip/default/one-way and private/INTRUSIVE-equivalent
slices first.

### 2.9 Delegation use case

The maintainer's request explicitly includes using the plain functions from a
type's own `to_json`/`from_json`. `tests/static-reflection/delegation_matrix.cpp`
and `delegation_matrix_wide.cpp` test that pattern with a wrapper that
delegates and sets a marker:

| Route | Own wrapper runs? | Can delegate? |
|---|---|---|
| C1 annotation | no — annotation `adl_serializer` specialization wins | n/a |
| C2 `enable<T>` | no — forwarding `adl_serializer` specialization wins | n/a |
| C3 `using` + `enable<T>` (constrained) | no — forwarding specialization wins | n/a |
| C3 `using` (unconstrained) | **yes** — non-template ADL wrapper wins | **yes** (marker present) |

This is an ergonomic constraint on the recommendation: **C2 primary cannot
satisfy the "own serializer delegates" use case without an explicit
`adl_serializer<T, void>` specialization** — an explicit specialization also
wins over C1/C2 and can delegate, but requires the boilerplate this extension
removes. C3 is the only route where the type's own ADL `to_json`/`from_json`
runs and can call the plain functions directly. The viable options are:

1. use C3 unconstrained for such types and accept its namespace-wide caveat;
2. add a C2 variant that removes the forwarding specialization and requires
   `using` as well (two declarations; the custom serializer then wins and can
   delegate);
3. declare the delegation pattern out of scope and document that C1/C2 own the
   type.

The first two must be decided by the maintainer; the current comparison cannot
choose between them on evidence alone.

---

## 3. Recommendation

The current direction is **C3 unconstrained as the primary layer**, with C2 and
C1 as optional fallbacks:

1. **Keep the plain functions as the implementation surface**:
   `nlohmann::reflection::to_json/from_json` are directly callable and are the
   one place that builds/reads values.
2. **Make namespace `using` (unconstrained) the primary opt-in.** One
   using-declaration pair per namespace opts in every structurally eligible
   flat struct in that namespace; no per-type annotation or `enable<T>` is
   required. Structurally ineligible types are excluded by the
   `is_flat_reflectable_v<T>` constraint and keep `is_constructible_v` false,
   rather than failing in the serializer body. A
   non-template custom serializer still wins, so the type's own
   `to_json`/`from_json` can delegate to the plain functions (§2.9).
3. **Treat the namespace as the safety boundary.** The using-declaration must
   be `using nlohmann::reflection::to_json;` /
   `using nlohmann::reflection::from_json;` (a using-directive is not found by
   ADL), in the type's own namespace, before the first use and consistently in
   every TU. Recommend a dedicated DTO/transport namespace, not a general
   domain namespace.
4. **Keep `enable<T>` as an optional safety mode** for namespaces that mix
   reflectable and non-reflectable types, or when per-type control is wanted.
   Annotation remains optional sugar for owned types. Neither is required for
   the primary route.
5. **Make unconstrained the default if this direction is accepted.** The
   experiment currently puts it behind `JSON_REFLECTION_NAMESPACE_UNCONSTRAINED`;
   the final API should not hide its primary mode behind a macro. A constrained
   mode can remain as an explicit safety opt-in.
6. **Document the caveat as a feature of the boundary**: every structurally
   eligible flat struct in the opted-in namespace becomes a candidate;
   structurally ineligible types are not candidates (`is_constructible_v`
   stays false); member-level failures still get the targeted `static_assert`;
   a fully generic custom `to_json` plus the reflection template is ambiguous.
   Users who cannot accept that should use C2 or a narrower namespace.
7. **Document ODR/visibility**: the using-declaration must be visible before the
   first instantiation and in every TU; annotation remains the only route whose
   opt-in travels with the type definition.

A possible upstream surface:

```cpp
#define JSON_USE_REFLECTION
#include <nlohmann/reflection.hpp>   // plain functions, unconstrained

namespace dto
{
struct point { double x, y; };

// one declaration pair per namespace; all reflectable structs in `dto`
// are now serializable and a custom serializer still wins
using nlohmann::reflection::to_json;
using nlohmann::reflection::from_json;
}

nlohmann::json j = dto::point{1.0, 2.0};   // {"x":1.0,"y":2.0}
```

The per-type alternatives remain available when the namespace is not a good
boundary:

```cpp
// optional per-type safety mode: no `using` required
namespace nlohmann::reflection
{
template<> inline constexpr bool enable<third_party::widget> = true;
}

// optional sugar for an owned type
struct [[=nlohmann::json_serializable{}]] owned { int id{}; };
```

The main open question for the maintainer is now explicit: **is the
namespace-wide `using` caveat acceptable as the primary opt-in?** If not, C2
remains the fallback, and the delegation use case needs the no-forwarding
variant.

---

## 4. Reproduction

```sh
# everything (runtime, precedence, ODR, both negative harnesses)
GXX=g++-16 bash tests/static-reflection/optin_matrix.sh

# just the namespace routes
g++-16 -std=c++26 -freflection -O1 -g -fsanitize=address,undefined \
  -Iinclude -o build/scratch/reflection_namespace \
  tests/static-reflection/reflection_namespace.cpp
./build/scratch/reflection_namespace

# precedence matrix
g++-16 -std=c++26 -freflection -O1 -g -fsanitize=address,undefined \
  -Iinclude -o build/scratch/optin_conflicts \
  tests/static-reflection/optin_conflicts.cpp
./build/scratch/optin_conflicts

# unconstrained namespace-wide mode
g++-16 -std=c++26 -freflection -O1 -g -fsanitize=address,undefined \
  -Iinclude -o build/scratch/optin_namespace_wide \
  tests/static-reflection/optin_namespace_wide.cpp
./build/scratch/optin_namespace_wide

# negative harnesses
GXX=g++-16 bash tests/static-reflection/namespace_compile_fail.sh
GXX=g++-16 bash tests/static-reflection/compile_fail.sh

# same-core codegen check (40 types, -O2 object sizes)
GXX=g++-16 bash tests/static-reflection/measure_optin.sh
```

`tests/static-reflection/optin_matrix.sh` also builds the annotation fixture
and the namespace fixture against `single_include` (`-Isingle_include
-Iinclude`), confirming the add-on works alongside the amalgamated core.

---

## 5. Open questions for the API issue

1. Is the namespace-wide `using` caveat acceptable as the primary opt-in?
2. Namespace name: `nlohmann::reflection`?
3. If C2 is kept as a safety mode: is `enable<T>` the right spelling/mechanism,
   or should it be a trait class or an ADL customization point that does not
   require opening `nlohmann`?
4. Is annotation kept as sugar or dropped?
5. Should `enable<T>`/annotation refuse to compile when a custom ADL serializer
   is also visible, or is "the opt-in owns the type" the documented contract?
6. Should the final surface be one header (`<nlohmann/reflection.hpp>`) or two
   (`reflection.hpp` + `reflection_namespace.hpp`)?
7. If the namespace-wide caveat is rejected but delegation is required, add the
   no-forwarding `enable<T>` + `using` variant?
