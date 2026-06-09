---
name: swiftui-view-modifier
description: Use when about to extract a SwiftUI view-modifier chain (a stack of `.font` / `.padding` / `.background` / `.foregroundStyle` / `.frame` / etc. on a single View) into a named modifier or extension - OR when reviewing whether such an extraction is justified. The HARD rule has two conditions, both required: (1) the same chain appears in >= 2 call sites; (2) the chain is purely VISUAL (no `.onTapGesture` / `.task` / `.onChange` / `.onAppear` / `.gesture` / behavior). One-off chains, and chains that bundle behavior, stay inline. SKIP when the chain is a one-off, mixes styling with behavior, or you are not in a SwiftUI source file.
---

# swiftui-view-modifier

A stack of `.font(...) / .padding(...) / .background(...) / .frame(...) / .foregroundStyle(...) / .cornerRadius(...) / .opacity(...) / .shadow(...) / .offset(...) / .transition(...)` on one View becomes vertically wordy fast. Swift offers several CSS-class-like ways to name and reuse such a chain. Each has a real cost. Apply this rule before extracting.

## The HARD rule (two conditions, both required)

EXTRACT a chain into a named modifier ONLY when BOTH hold:

1. **Sample size >= 2.** The same chain (or the same chain with a small set of parameterized values) appears in at least TWO call sites. A one-off chain stays inline - the chain IS its own documentation, and extracting it for a single use buys nothing and costs one indirection. Naming from sample size of one tends to lock in the WRONG name; the second occurrence is what clarifies what the style is actually for.

2. **Visual only, no behavior.** The chain contains ONLY visual modifiers (`.font`, `.padding`, `.background`, `.foregroundStyle`, `.frame`, `.cornerRadius`, `.opacity`, `.shadow`, `.offset`, `.transition`, `.contentTransition`, `.clipShape`, `.overlay` of a decoration). A chain that mixes in `.onTapGesture` / `.task` / `.onChange` / `.onAppear` / `.gesture` / `.focusable` / `.onReceive` is NOT a style; that is a **component**, and bundling behavior with style locks every call site out of customizing either independently. Behavior belongs in a small `View` struct (with the visual chain inline inside its body), not in a shared modifier.

When EITHER condition fails, keep the chain inline.

## Extraction mechanisms (lightest to heaviest)

Pick the lightest one that fits the case.

### A. `View` extension method (cheapest, default)

```swift
extension View {
    func pillBadge() -> some View {
        self.font(.caption)
            .lineLimit(1)
            .fixedSize()
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(.regularMaterial, in: Capsule())
    }
}
// call site collapses to:
Text("Copied").pillBadge()
```

No struct, no protocol, one method. Use when the style takes no parameters and no `@State`.

### B. `ViewModifier` struct (for parameters and `@State`)

```swift
struct PillBadge: ViewModifier {
    let tint: Color
    func body(content: Content) -> some View {
        content
            .font(.caption)
            .padding(.horizontal, 8)
            .padding(.vertical, 3)
            .background(tint, in: Capsule())
    }
}
extension View {
    func pillBadge(tint: Color = .accentColor) -> some View {
        modifier(PillBadge(tint: tint))
    }
}
```

Use when the modifier takes parameters, holds `@State`, or has multiple variants. The extension method is the public surface; the struct is the implementation.

### C. Apple-style `*Style` protocol (for environment cascade)

The closest Swift analog to CSS's selector cascade. Define a `MyBadgeStyle` (or follow Apple's `ButtonStyle` / `LabelStyle` shape), apply at an ancestor via `.environment(\.appBadgeStyle, .pill)`, every descendant inherits. Heavyweight. Use only when many sites need to share the same visual language AND you want the option to override at a subtree boundary.

For a small-surface app, this almost never pays for itself. For a design-system module shipping to multiple apps, it does.

## Cascading the SwiftUI way

CSS cascades by selector specificity. SwiftUI cascades by **environment propagation**:

- `.environment(\.font, .caption)` propagates to every descendant.
- A custom `EnvironmentKey` lets a parent set a token (accent color, density, default font for a section) that descendants read.
- Modifiers compose hierarchically; parent-set modifiers apply first.

Use environment for "design tokens" shared by a subtree, NOT for one-off styling.

## Cost of extraction

Every named modifier is ONE indirection for the reader. At the call site they see a name and have to navigate to the definition to know what it does. Worth it only when:

- The chain appears 2+ times (DRY value beats indirection cost).
- The name reads BETTER than the chain (`.cardPanel` reads better than seven lines).
- The chain is genuinely visual, not bundled behavior.

Worth NOT doing when:

- Used once. The chain IS the documentation; a name from a sample of one is more likely to mislead than help.
- The name would be tautological (`copiedCapsule` for the one "Copied" capsule).
- The chain mixes behavior - those belong in a small `View` struct, with the visual chain still inline inside its body.

## Pre-extract checklist

Tick every box before extracting:

- [ ] Same chain (or same chain with a parameterized value) appears in **>= 2 call sites**?
- [ ] Chain is **purely visual** - no `.onTapGesture` / `.task` / `.onChange` / `.onAppear` / `.gesture` / `.focusable` / `.onReceive`?
- [ ] Name reads BETTER than the chain at the call site (not tautological, not vaguer than the chain)?
- [ ] Picked the lightest mechanism (extension method unless params / state demand `ViewModifier` struct or environment cascade)?

If any answer is no, keep the chain inline.

## For code review

When reviewing SwiftUI diffs, flag a 2+-occurrence purely-visual chain as an extraction candidate (suggestion, not blocker). Do NOT flag a single-occurrence chain; that is correct as-is. Do NOT flag a chain that mixes behavior; suggest a `View` component instead, with the visual chain inline inside it.
