# C++ code style

These conventions apply to new and refactored code. Existing code is brought in line when it is touched for another
reason, not in bulk reformatting commits.

## Language and structure

- C++20, compiled with GCC 12+ / Clang 14+ (MinGW-w64 on Windows). Warnings: `-Wall -Wextra` on project code.
- Include what you use. libstdc++ on Linux pulls in `<algorithm>` transitively through many headers; on other standard
  libraries it does not (`std::clamp` failed in `Camera.hpp` and `BodyMotion.hpp` during the Windows port).
- New code goes into a namespace that names its layer: `cc::platform`, `cc::assets`, `cc::rendering`, `cc::app`.
  Existing editor code lives in `fb::`; keep it there until a module is extracted.
- Headers for new modules live under `app/include/cc/<module>/`, sources under `app/src/<module>/`.
- Platform-specific code lives only in `app/src/platform/{windows,posix}`; the rest of the code calls
  `cc/platform/Platform.hpp`. `#ifdef _WIN32` outside the platform layer is limited to narrow, commented exceptions
  (e.g. a Linux-only diagnostic such as `/proc/vmstat`).
- No new global mutable state or singletons without a comment explaining why (see `cc::assets`: configured once at
  startup, read-only afterwards).

## Ownership and errors

- RAII for every resource: `std::unique_ptr` for exclusive ownership, handles wrapped in a class with a destructor.
- Errors are returned (`bool` + `std::string& err`, or a result struct), not swallowed. A failure that the program
  survives is logged once with a component tag: `[gpu]`, `[assets]`, `[bridge]`, `[photo]`.
- Never report a missing measurement as zero: use `nlohmann::json()` (null) or a `has*` flag (see
  `cc::platform::ProcessUsage`).

## Paths and text

- `std::filesystem::path` for paths. Convert to text with `cc::platform::toUtf8()` for JSON, logs and ImGui; build
  paths from UTF-8 with `cc::platform::fromUtf8()`.
- Child processes get an argument vector (`cc::platform::ProcessSpec`), never a shell command string.
- Asset paths are relative to the asset root and resolved with `cc::assets::resolve("heads/x.obj")`; never assume the
  working directory or a fixed build-directory depth.

## Comments

Explain what the code cannot say: why an algorithm exists, units and coordinate conventions, numerical assumptions,
platform constraints, GPU synchronisation requirements, topology assumptions, licence restrictions, safety invariants,
the reason for a non-obvious optimisation.

```cpp
// Bad
++i;   // increment i

// Good
// Keep the head-relative transform in millimetres here; convert to renderer metres only at the GPU upload boundary.
```

Public interfaces of stable modules get Doxygen comments (`///`, `@file`) including thread ownership and object
lifetime (see `LocalIpcServer.hpp`). No large blocks of commented-out code; history is in git. Keep the research notes
that explain past measurements (`// Phase 19 measurement: ...`) when refactoring: they are the evidence for the
current defaults.

## Formatting

4-space indentation, 120-column lines, braces on the same line, `.editorconfig` for whitespace. Match the
surrounding code in files that are not being restructured.
