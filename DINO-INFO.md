# DINO-INFO.md

License and provenance for every third-party component the dino
feature touches. CC0 imposes no obligations; MIT and Apache-2.0
require their notices to be retained in distributed source. Keep the
upstream license text inside each vendored file/folder.

---

## 1. Apatosaurus.glb — the model

- **Author:** Quaternius
- **Pack:** Animated Dinosaur Pack (a.k.a. "Animated LowPoly
  Dinosaurs", Dec 2018) — Apatosaurus member.
- **License:** CC0 1.0 Universal (Public Domain Dedication). No
  attribution required, royalty-free, commercial use allowed.
- **Generative AI:** the itch.io page states no generative AI was
  used to create the pack.

Original sources (canonical):
- https://quaternius.com/packs/animateddinosaurs.html
- https://quaternius.itch.io/animated-lowpoly-dinosaurs
- https://poly.pizza/bundle/Animated-Dinosaur-Bundle-SmoLdBLO2K

Provenance of this exact `.glb` (redistribution we pulled it from):
- https://github.com/trebeljahr/quaternius-showcase
- path: `public/glb/dinosaurs_pack/Apatosaurus.glb`
- Original author remains Quaternius; CC0 permits redistribution.

License text:
- https://creativecommons.org/publicdomain/zero/1.0/
- https://creativecommons.org/publicdomain/zero/1.0/legalcode

Support the author (optional, no obligation under CC0):
- https://www.patreon.com/quaternius

---

## 2. metal-cpp — C++ Metal bindings

- **Author:** Apple Inc.
- **License:** Apache License 2.0 (the binding headers). Note the
  Metal **API** itself is proprietary Apple platform SDK; only the
  metal-cpp wrapper is Apache-2.0 and redistributable.
- **Obligations:** retain the `LICENSE.txt` and any `NOTICE` shipped
  in the metal-cpp download; preserve copyright and attribution
  notices in modified source. No trademark grant.

URLs:
- https://developer.apple.com/metal/cpp/
- License text: https://www.apache.org/licenses/LICENSE-2.0

Build notes carried from the download's read-me: C++17 or higher;
link the Foundation, QuartzCore, and Metal frameworks; the
`*_PRIVATE_IMPLEMENTATION` defines belong in exactly one `.cpp` TU.

---

## 3. cgltf — single-file glTF/GLB parser (recommended in DINO-PLAN §3)

- **Author:** Johannes Kuhlmann
- **License:** MIT
- **Version pinned:** 1.15 (record the exact version/commit you
  vendor).
- **Obligations:** retain the MIT copyright + permission notice; it
  lives at the bottom of `cgltf.h`. Keeping the unmodified header
  satisfies this.

URLs:
- https://github.com/jkuhlmann/cgltf
- LICENSE: https://github.com/jkuhlmann/cgltf/blob/master/LICENSE

### 3a. JSMN — embedded inside cgltf

- **Author:** Serge Zaitsev
- **License:** MIT
- **Note:** cgltf bundles a copy of the JSMN JSON parser in its
  source. Its MIT notice travels with `cgltf.h`; no separate vendoring
  needed.
- URL: https://github.com/zserge/jsmn

---

## 4. Metal & Metal Shading Language — platform SDK

- **Author:** Apple Inc.
- **License:** Proprietary (Apple SDK / Xcode license). Not vendored;
  used through the installed SDK. `dino.metal` is your own source.
- URL: https://developer.apple.com/metal/

---

## 5. Talking Frog app code and the dino glue

- `dino.h`, `dino.cpp`, `dino.metal`, `metalcpp_impl.cpp`,
  `DinoView.swift`, and the `ContentView.swift` / `App.swift` edits
  are first-party project code. License them under the project's own
  terms; no third-party obligation attaches to them.

---

## Summary

| Component        | License      | Attribution req. | URL |
|------------------|--------------|------------------|-----|
| Apatosaurus.glb  | CC0 1.0      | none             | quaternius.com |
| metal-cpp        | Apache 2.0   | yes (NOTICE)     | developer.apple.com/metal/cpp |
| cgltf            | MIT          | yes (notice)     | github.com/jkuhlmann/cgltf |
| JSMN (in cgltf)  | MIT          | yes (in cgltf)   | github.com/zserge/jsmn |
| Metal / MSL      | Proprietary  | SDK terms        | developer.apple.com/metal |

To stay clean: keep `LICENSE`/`NOTICE` beside `vendor/metal-cpp/`,
keep `cgltf.h` unmodified (its MIT + JSMN notices ride along), and
record the Apatosaurus provenance above even though CC0 asks for
nothing.
