# App Store submission — Talking Frog (iOS)

Everything a browser agent needs to fill the **iOS App** version page in App Store
Connect. Account: **Dmitry Kuznetsov (117319106)**. App: **Dino**.
Fields marked **[FILL]** need a value only Leo can provide (URLs, contact, Apple
credentials). Character limits are App Store's.

## App Information (General → App Information)
- **Name** (≤30): `Talking Frog`
- **Subtitle** (≤30): `Ask the curious frog anything`
- **Bundle ID**: `io.github.leok7v.Dino`
- **Primary Category**: `Education`
- **Secondary Category**: `Entertainment`
- **Content Rights**: contains no third-party content (it ships its own models).
- **Age Rating**: **4+** — answer every questionnaire item *None / No*; no
  unrestricted web access; not "Made for Kids" (avoid the Kids-category rules).

## This version (26.06.01)
- **Version**: `26.06.01`
- **Promotional Text** (≤170):
  `A friendly talking frog that listens and answers out loud — right on your device. From curious kids to grown-ups: tap the frog, ask anything, and learn something.`
- **Description** (≤4000):
```
Talking Frog is a friendly voice companion that listens and talks back — all on
your device. Tap the frog, ask a question out loud, and it answers in a clear,
spoken voice, kept short and easy to follow.

It runs a small AI "brain" right on your iPhone or iPad. After a one-time
download it works offline, and your voice is turned into text on the device — no
account, no sign-up, nothing recorded or sent away.

• Just talk. Tap the frog and speak; it listens while it thinks and talks, so you
  can jump in any time.
• Answers that fit the listener. Set an age and the frog tailors how it explains
  things — playful for young children, deeper for teens, grown-ups, and seniors.
• Built-in curiosity. A bank of hand-picked questions for every age — from "How
  many legs does a ladybug have?" to "Why does light travel the same speed for
  everyone?" — nudges the conversation along.
• Kid-friendly by design. A child-lock keeps little hands from wandering off into
  settings, leaving just the frog and its voice.
• Private. Speech recognition and the AI both run on-device.

Talking Frog is for fun and learning. Like any AI it can be wrong or surprising,
so please use it as a playful companion, not a source of truth, and supervise
young children.
```
- **Keywords** (≤100, comma-separated):
  `talking frog,voice,kids,questions,curious,learn,science,animals,speech,offline,education,fun,assistant`
- **Support URL**: `https://leok7v.github.io/talking.frog/` (the website home; not a source repo).
- **Marketing URL** (optional) **[FILL]**.
- **Copyright** (≤200): `© 2026 Dmitry Kuznetsov`
- **Routing App Coverage File**: none.
- **App Clip / iMessage App / Game Center**: none — leave unchecked.

## Screenshots (Previews and Screenshots)
Required for iOS. Up to **3 app previews + 10 screenshots** per size; the **first
3 screenshots** appear on the install sheet. Apple reuses one size across all
display sizes, so the **iPhone 6.5"** set is enough; add iPad if desired.
- **iPhone 6.5"** — EXACT: `1242×2688`, `2688×1242`, `1284×2778`, or `2778×1284`.
- **iPad 13"** (optional) — EXACT: `2064×2752`, `2752×2064`, `2048×2732`, `2732×2048`.
- Take them on a **physical device** (Apple rejects Simulator shots). Drop raw
  shots in `appstore/screenshots/iPhone` (or `/iPad`) and normalize to an exact
  size with: `appstore/fit-screenshot.sh shot.png 1284x2778`.
- Suggested shots: the frog on the start screen; mid-conversation with the
  scrolling caption; the Questions list (Debug → Questions); the age picker.

## Build
- Upload `26.06.01 (260601.…)` from Xcode/Transporter. Encryption: the app sets
  `ITSAppUsesNonExemptEncryption = NO`, so no export-compliance prompt.

## App Privacy (App Privacy section)
- **Data collection**: **Data Not Collected** — no analytics, no tracking.
- Microphone audio is transcribed **on-device** and never stored or transmitted.
- **Privacy Policy URL**: `https://leok7v.github.io/talking.frog/privacy.html`.

## App Review Information
- **Sign-In required**: **No** (uncheck) — there is no account.
- **Contact** **[FILL]**: first name, last name, phone, email.
- **Notes** (≤4000):
```
No login is required. First launch shows a short liability agreement (tap Agree),
then a one-time age picker (scroll and tap Continue).

The frog needs its AI "brain" model, which downloads once on first run: when the
frog says it forgot its brain, tap the magic-wand button (or say "yes") and wait
for the ~600 MB download to finish — please keep the device on Wi-Fi. After that
it works offline.

To use it: tap the big frog to start, allow Microphone and Speech Recognition
when prompted, then speak a question or tap a suggested question. The frog
answers out loud. Double-tap the frog to start a fresh conversation.

A hidden developer Debug overlay (sustained shake) shows logs and a list of
sample questions; it is diagnostic only.
```
- **Attachment**: optional.

## Release
- Choose **Manually release** or **Automatically release after approval** — Leo's
  call.
