# Repository Guidelines

## Project Structure & Module Organization
- src/: C++20 sources (entry: main.cpp), plus Vulkan helpers `volk_impl.cpp` and `vma_impl.cpp`.
- shaders/: GLSL sources named by stage (e.g., particles.comp.glsl, wireframe.vert). Built to .spv and copied next to the binary.
- CMakeLists.txt and CMakePresets.json: CMake/Ninja configuration with vcpkg toolchain support.
- markdown/: Engineering notes, build/run guides, triage packs. See PRESET_TESTING_GUIDE.md and CROSS_PLATFORM_BUILD_GUIDE.md.
- Screenshots/: Visual references for PRs and regressions.

## Build, Test, and Development Commands
- Configure (Linux/WSL): `cmake --preset linux-gcc`
- Build (Debug): `cmake --build --preset linux-debug`  • Run: `./build-linux/Debug/plasma_vk`
- Configure (Windows MSVC): `cmake --preset windows-msvc`
- Build (Debug): `cmake --build --preset windows-debug` • Run: `build-msvc/Debug/plasma_vk.exe`
- Manual alternative: `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release && cmake --build build -j`
Notes: glslc is auto-detected; if missing, prebuilt .spv fallback is used. Shaders are staged to `$<TARGET_FILE_DIR>/shaders` on build.

## Coding Style & Naming Conventions
- Indentation: 4 spaces; UTF-8; Unix line endings where possible.
- C++: C++20, RAII-first, `-Wall -Wextra -Wpedantic` (or `/W4`). Types UpperCamelCase; functions lowerCamelCase; files lower_snake_case.
- Shaders: keep stage suffixes (`.vert`, `.frag`, `.comp`, `.mesh`). Add new shaders to CMake shader section.

## Testing Guidelines
- No formal unit tests yet. Validate behavior by running the app with Vulkan validation layers and scenarios in PRESET_TESTING_GUIDE.md.
- If adding tests, place under `tests/`, name `<module>_tests.cpp`, integrate with CTest, and target ≥80% coverage for new code.

## Commit & Pull Request Guidelines
- Commits: imperative mood, scoped and small (e.g., `render: fix pipeline barrier for particles`). Reference issues.
- PRs: include summary, platforms tested (Windows/Linux), build preset used, and before/after screenshots (place in `Screenshots/`).
- Update relevant docs under `markdown/` and note any shader additions/changes (.glsl and generated .spv).

## Security & Configuration Tips
- Ensure `VULKAN_SDK` is set; validate `glslc` availability. vcpkg toolchain path is configured via CMakePresets.
- Do not commit build outputs or generated `.spv`. Avoid absolute paths; prefer cache variables and presets.

## Communication & Session Preferences
- Date reminder: At the start of each session, state today's date is Aug 29, 2025, and note model knowledge cutoff (2024‑10).
- Tone: Concise, friendly, and supportive; explain concepts in plain language with brief definitions when introducing jargon.
- Structure: Use short bullets and small, verifiable steps. For multi‑step tasks, maintain a brief plan with exactly one step in progress.
- Why + What: When changing code or config, include a one‑sentence “why” alongside the “what”.
- Pace: Prefer quick iterations with visible progress; ask before long/expensive operations.
- Safety guardrails (non‑restrictive):
  - Default to sandboxed reads; no destructive writes or network unless explicitly requested.
  - Group tool calls with a short preamble explaining purpose.
  - Validate locally where feasible; avoid fixing unrelated issues.

See `markdown/SESSION_PREFERENCES.md` for details and examples.
