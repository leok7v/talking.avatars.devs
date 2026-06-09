---
name: Swift headless gate + SourceKit-LSP config
description: The Frog app can't be run in the sandbox; verify Swift edits with a whole-module swiftc typecheck (both platforms) using bridge.h. SourceKit-LSP's false cross-file errors are silenced by buildServer.json (xcode-build-server), not by swiftc flags or -IApp.
type: reference
---

Dino is an Xcode project (`Dino.xcodeproj`, no `Package.swift`), scheme
`Dino`, deployment iOS 26 (SpeechAnalyzer) + macOS. It cannot be
run in the agent sandbox (Speech / AVFoundation / Metal / signing).

## Authoritative headless gate for Swift edits (run after every edit)

Whole-module typecheck WITH the bridging header (resolves the C-engine
symbols `trace` / `llm_*` / `tts_*`). Run BOTH platforms. Per-platform
files (`Name-iOS.swift` / `Name-macOS.swift`, excluded per SDK by
`config/platform.xcconfig`) mean each gate compiles its own file set —
NEVER plain `App/*.swift`:

    MAC=$(ls App/*.swift | grep -v -- '-iOS.swift')
    IOS=$(ls App/*.swift | grep -v -- '-macOS.swift')
    xcrun swiftc -typecheck -sdk "$(xcrun --show-sdk-path)" \
      -import-objc-header bridge.h \
      -Iinclude -Itts/include -Illm/include -Igguf $MAC

    xcrun swiftc -typecheck -sdk "$(xcrun --sdk iphoneos --show-sdk-path)" \
      -target arm64-apple-ios26.0 -import-objc-header bridge.h \
      -Iinclude -Itts/include -Illm/include -Igguf $IOS

Exit 0 == clean. This is type-level only, not a runtime gate — scroll
layout, audio, etc. still need a device/simulator run by Leo. C-engine
gate: `clang -fsyntax-only` per TU with the flags in `rnd/cli/build.sh`;
`tts/src/tensor.c` has embedded smoke tests (`clang -DTENSOR_TESTS`).

## Editor noise: "cannot find Talk / AgeSelection / fillContainer in scope"

Config-induced single-file false errors from SourceKit-LSP, NOT bugs and
NOT from the swiftc gate above (which passes all `App/*.swift` together).
`-IApp` does nothing — Swift sources aren't found via `-I`. Fix is
`buildServer.json` (already set up; regenerate when needed):

    xcode-build-server config -scheme Dino -project Dino.xcodeproj
    xcodebuild -project Dino.xcodeproj -scheme Dino \
      -configuration Debug -destination 'platform=macOS' \
      clean build CODE_SIGNING_ALLOWED=NO | xcode-build-server parse
    pkill -f xcode-build-server; pkill -f sourcekit-lsp   # reads config only at startup

Re-run the `xcodebuild ... | parse` line after ADDING or REMOVING a Swift
file (the module file list is captured at parse time and goes stale).
`buildServer.json`, `.compile`, `.bsp/` are gitignored (machine-specific).
A live `pgrep xcode-build-server` child while editing Swift == whole-module
mode == quiet. See [[cardinal-rules]] only for code style; this is tooling.
