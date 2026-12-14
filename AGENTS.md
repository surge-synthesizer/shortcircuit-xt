# AGENTS.md

Before doing anything else, read `libs/sst/sst-basic-blocks/doc/AGENTS-SHARED.md`
(or https://github.com/surge-synthesizer/sst-basic-blocks/blob/main/doc/AGENTS-SHARED.md
if it isn't checked out): the Surge Synth Team rules for agent-assisted contributions.

## This repo: Shortcircuit XT

- Read the threading model at the top of `src/scxt-core/messaging/messaging.h` before
  writing any code. There are three threads: audio, serialization and client. The UI
  never touches engine memory; it talks to the engine through `c2s` / `s2c` messages.
- `src/scxt-core` is the engine, in `scxt::`. It has no JUCE and no UI code.
- `src/scxt-plugin` is where all UI goes, in `scxt::ui::`.
- There are two clients, the plugin UI and the console UI (`src/clients/console-ui`),
  which the tests use. Both need maintaining when you add a message.
- Saved state streams through the traits in `src/scxt-core/json/`. A change to it needs
  a stream-version bump and a test that loads the old form.
- Build: `cmake -S . -B ignore/build -GNinja -DCMAKE_BUILD_TYPE=Debug`, then
  `cmake --build ignore/build --target scxt-test` and run `ignore/build/tests/scxt-test`.
- CI uses unity builds (`-DCMAKE_UNITY_BUILD=TRUE`), which catch clashing file-local
  names. Build that way once before you open a PR.
- The format check covers `src/` and `tests/`.
- We no longer require a CLA; all code here is MIT. Please add your human identity to
  `AUTHORS`.
- More detail: `doc/CoreArchitecture.md`, `doc/UIConcepts.md` and the rest of `doc/`.
