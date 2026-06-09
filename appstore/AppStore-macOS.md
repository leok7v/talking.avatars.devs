# App Store submission — Talking Frog (macOS)

Everything a browser agent needs to fill the **macOS App** version page in App
Store Connect. Account: **Dmitry Kuznetsov (117319106)**. App: **Dino**.
Most metadata is identical to the iOS version; differences are noted. **[FILL]**
marks values only Leo can provide.

## App Information (General → App Information)
- **Name** (≤30): `Talking Frog`
- **Subtitle** (≤30): `Ask the curious frog anything`
- **Bundle ID**: `io.github.leok7v.Dino`
- **Primary Category**: `Education`
- **Secondary Category**: `Entertainment`
- **Age Rating**: **4+** — every questionnaire item *None / No*; not Made for Kids.

## This version (26.06.01)
- **Version**: `26.06.01`
- **Promotional Text** (≤170):
  `A friendly talking frog that listens and answers out loud — right on your Mac. From curious kids to grown-ups: tap the frog, ask anything, and learn something.`
- **Description** (≤4000): same as iOS, with "iPhone or iPad" → "Mac":
```
Talking Frog is a friendly voice companion that listens and talks back — all on
your Mac. Tap the frog, ask a question out loud, and it answers in a clear,
spoken voice, kept short and easy to follow.

It runs a small AI "brain" right on your Mac. After a one-time download it works
offline, and your voice is turned into text on the device — no account, no
sign-up, nothing recorded or sent away.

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
- **Keywords** (≤100): `talking frog,voice,kids,questions,curious,learn,science,animals,speech,offline,education,fun,assistant`
- **Support URL**: `https://leok7v.github.io/talking.frog/` (website home). **Marketing URL** (optional): same.
- **Copyright** (≤200): `© 2026 Dmitry Kuznetsov`
- **Game Center**: none.

## Screenshots (App Previews and Screenshots — Mac)
Up to **3 app previews + 10 screenshots**.
- **Mac** — EXACT: `1280×800`, `1440×900`, `2560×1600`, or `2880×1800`.
- macOS shots come from the **real app on a Mac** (not a simulator — there is no
  Mac simulator anyway). A window capture (⌘⇧4 then Space) yields a PNG with a
  transparent shadow margin; normalize to an exact size — flattening the
  transparency onto an opaque background — with:
  `appstore/fit-screenshot.sh shot.png 2880x1800`
  Put raw shots and the fitted output in `appstore/screenshots/mac`.
- Suggested shots: the frog start screen; mid-conversation with the caption; the
  Questions list (Debug → Questions); the age picker.

## Build
- `26.06.01 (260601.…)`. **Included Assets**: App Icon. Encryption: app declares
  `ITSAppUsesNonExemptEncryption = NO` (no export-compliance prompt).
- **App Sandbox Information** (macOS-only, optional): the app is sandboxed and
  uses microphone (audio input) and outgoing network (one-time model download);
  no other sandbox capabilities.

## App Privacy
- **Data Not Collected.** Mic audio is transcribed on-device, never stored/sent.
- **Privacy Policy URL**: `https://leok7v.github.io/talking.frog/privacy.html`.

## App Review Information
- **Sign-In required**: **No** (uncheck).
- **Contact** **[FILL]**: first/last name, phone, email.
- **Notes** (≤4000):
```
No login. First launch shows a short liability agreement (click Agree), then a
one-time age picker (scroll and click Continue).

The frog downloads its AI "brain" once on first run: when it says it forgot its
brain, click the magic-wand button (or say "yes") and wait for the ~600 MB
download. After that it works offline.

To use it: click the big frog to start, allow Microphone and Speech Recognition
when prompted, then speak a question or click a suggested one. The frog answers
out loud. Double-click the frog to start a fresh conversation. A hidden developer
Debug overlay (hold Option ~3s) shows logs; it is diagnostic only.
```

## Release
- **Manually release** or **Automatically release after approval** — Leo's call.
