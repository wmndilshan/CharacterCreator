# Groom expression language

Per-strand expressions for groom attributes, in the spirit of XGen's per-primitive expressions: an attribute
written as an expression takes a different value for every strand, which breaks the uniformity that makes a groom
look CG. The engine is `core/include/fbhair/GroomExpr.hpp` (header-only, no dependencies beyond the C++ standard
library and glm); the tests are `tests/native/groom_expr_test.cpp`.

## Where expressions are accepted

| Owner | Attribute keys |
|---|---|
| Description | `length_scale`, `width_mm` |
| Clump modifier | `clump` |
| Noise modifier | `magnitude_cm` |
| Cut modifier | `amount` |
| Curl modifier | `period_cm`, `radius_mm` |
| Frizz modifier | `magnitude_mm` |

An attribute holds either a plain number or an expression string. Setting a number removes the expression.
The plain number stays stored next to the expression and is available inside it as `value`.

## Grammar

```
expr     := choice
choice   := or ( '?' choice ':' choice )?
or       := and ( '||' and )*
and      := cmp ( '&&' cmp )*
cmp      := sum ( ('<' | '<=' | '>' | '>=' | '==' | '!=') sum )*
sum      := term ( ('+' | '-') term )*
term     := unary ( ('*' | '/') unary )*
unary    := ('-' | '+' | '!') unary | primary
primary  := number | variable | 'pi' | function '(' args ')' | '(' expr ')'
```

Numbers are decimal floats (`0.5`, `.5`, `1e-3`). Comparisons and logic yield 1 or 0, and any non-zero value
counts as true. Both branches of `?:` are evaluated, and the unselected one is discarded.

## Context variables

| Name | Meaning |
|---|---|
| `strand_id` | Strand index in its description (stable for a given root sampling). |
| `guide_id` | Index of the guide with the largest interpolation weight at the root. |
| `root_u` | Position around the head, measured in the head's frame from the description's root centroid: 0 = front (+z), 0.25 = model's left (+x), 0.5 = back, 0.75 = right. |
| `root_v` | Height of the root within the description: 0 = lowest root (nape), 1 = highest (crown). |
| `length` | Strand length in cm after interpolation and `length_scale`, before modifiers. For `length_scale` itself, the interpolated length before scaling. |
| `normalized_length` | `length` divided by the longest strand of the description (0..1). |
| `region_id` | Region-map id at the root (0 without a region map). |
| `seed` | The seed of the description or modifier that owns the attribute. |
| `value` | The attribute's plain value. Useful for jitter around a slider: `value * rand(0.8, 1.2)`. |

## Functions

| Function | Result |
|---|---|
| `rand(lo, hi)` | Uniform in [lo, hi] per strand. Deterministic: a hash of strand, seed, attribute key and call site, so two `rand()` calls in one expression are independent. |
| `noise(x)`, `noise(x, y)`, `noise(x, y, z)` | Smooth 3D value noise in [0, 1] (lattice spacing 1). Deterministic per seed and attribute. |
| `clamp(x, lo, hi)`, `lerp(a, b, t)`, `smoothstep(e0, e1, x)` | As in GLSL. |
| `min(a, b)`, `max(a, b)`, `abs(x)`, `pow(x, y)`, `sin(x)`, `cos(x)`, `floor(x)`, `sqrt(x)` | As in C. |

## Examples

```
value * rand(0.8, 1.2)                                    jitter a slider value per strand
rand(0.05, 0.09)                                          the original rand-only form, unchanged
lerp(0.6, 1.0, smoothstep(0.1, 0.6, root_v))              shorter at the nape, full length from mid-head up
region_id == 2 ? 0.2 : value                              weaker clumping in region 2 (e.g. the fringe)
value + 0.4 * (noise(root_u * 12, root_v * 12) - 0.5)     coherent patches rather than per-strand salt
clamp(rand(0.7, 1.0) * (1.2 - normalized_length), 0, 1)   cut more from the longest strands
```

## Safety and limits

- **No host access.** The grammar has no assignment, loops, strings, user functions, file, process or network
  access. An evaluation reads only its context and its compiled program.
- **Bounded cost.** Text is at most 512 characters, 256 tokens, 32 nesting levels and 256 operations, with an
  evaluation stack of at most 32 entries. These limits are checked at compile time. With no loops, each strand
  costs at most 256 stack operations.
- **Compile errors are rejected, never replaced.** An invalid expression is refused with its character position
  and a message (`unknown function 'foo'`, `rand() takes 2 arguments, got 1`, `expected ')'`, ...). The attribute
  keeps its previous state; it is never silently replaced by a random or default value.
- **Non-finite results are counted, not hidden.** If a strand's result is not a finite number (e.g. `1/0`,
  `sqrt(-1)`), that strand uses the attribute's plain value, and the build reports how many strands of which
  attribute failed in its warnings.
- **Deterministic.** The same document, seed and surface rebuild bit-identically. There is no clock and no global
  random state.

## Compatibility

Documents written before this engine stored `rand(lo, hi)` strings. They load and rebuild unchanged. A lone
`rand(lo, hi)` with constant bounds is evaluated with the original per-strand hash, so every strand keeps exactly its
old value. It also still sets the plain value to the midpoint, and the UI shows it as a range slider. Any other
expression keeps the plain value, which the expression can read as `value`.

## Tools

- **UI.** The groom inspector's `expr` toggle next to each attribute above starts a `rand()` range around the slider.
  The text field below it accepts any expression and applies it on Enter or when leaving the field. Invalid text is
  shown in red with its position and is not applied.
- **Bridge / agent.** `groom.expression.check` (agent tool `groom.expression`) compiles an expression and previews it
  without changing the document. It reports min, mean and max over 512 synthetic sample strands: 16 positions around
  the head × 8 heights × 4 lengths, `value` as given. `groom.description.set` and `groom.modifier.set` accept
  expression strings and refuse invalid ones with `INVALID_EXPRESSION`; the message carries the character position.
