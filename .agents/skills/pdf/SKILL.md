---
name: pdf
description: Use when producing a paper-quality 2-column scientific PDF + self-contained HTML + Markdown from one source WITHOUT installing LaTeX. PDF is rendered from HTML by Chrome headless. HTML is a single self-contained file with no external CSS/JS/fonts/images and carries a System/Light/Dark theme toggle. Triggered by "render this as a 2-column PDF", "make this look like a scientific paper", "produce HTML + PDF + MD from this source", "paper-quality output without LaTeX", "single-file shareable HTML with theme toggle". Skip when you need IEEE/ACM/Springer LaTeX class compliance, math-heavy display equations, theorem environments, or 50+ page documents with bibtex/hyperref - LaTeX is genuinely better for those.
---

# pdf -- Produce a 2-Column Scientific PDF + Self-Contained HTML + Markdown from One Source, No LaTeX Required

## READ FIRST

**What it produces.**
Three artefacts from one body of content, no LaTeX required:

1. A 2-column scientific-paper-style PDF -- proper page breaks, justified
   body, monochrome print layout, A4 paper -- rendered from the HTML by
   Chrome headless (or any Chromium-based browser CLI).
2. A self-contained HTML -- no external CSS/JS/fonts/images -- with a
   System/Light/Dark theme toggle that cycles on click and persists in
   localStorage. One file you can email.
3. A Markdown file -- proper headers, tables, code blocks, GitHub-renderable.

**When it fires.**
"Render this as a 2-column PDF", "make this look like a scientific paper",
"produce HTML + PDF + MD from this source", "paper-quality output without
LaTeX", "single-file shareable HTML with theme toggle".

**Skip when:**
IEEE/ACM/Springer LaTeX class compliance, math-heavy display equations,
theorem environments, or 50+ page documents with bibtex/hyperref are
required -- LaTeX is genuinely better for those.

**Hard invariants.**

MUST:
- Use absolute `file://` URIs when calling Chrome -- relative paths silently
  produce an empty PDF.
- Pass `--no-pdf-header-footer` -- without it Chrome overrides your `@page`
  size.
- Inline all CSS/JS/fonts in the HTML -- no external references; they may
  not resolve at print time.
- Reset ALL theme states (`:root`, `html[data-theme="dark"]`,
  `html[data-theme="light"]`) to monochrome inside `@media print`.

MUST NOT:
- Omit `break-inside: avoid-column` on `pre` and `table` -- split code
  blocks are not acceptable.
- Omit `break-after: avoid-column` on `h2/h3/h4` -- orphaned headings are
  not acceptable.
- Show the theme toolbar in the PDF -- hide it with
  `.toolbar { display: none !important; }` inside `@media print`.

**Typography in the output.**

This is GENERATED RICH OUTPUT, not authored text, so the project's
ASCII-only rule does NOT apply here: Unicode and emoji are welcome in the
HTML / PDF body when they serve the content (real arrow glyphs, check
marks, Greek letters, math symbols). The ONE rule that still holds: never
use en-dashes or em-dashes, even here. Recast the sentence with a comma,
colon, or period instead. See `user-leo.md` for the full two-context
typography rule.

**Pipeline at a glance.**

```
Phase 1 -- Locate Chrome (or Edge/Brave/chromium on Linux).
Phase 2 -- Author self-contained HTML: inline CSS + JS, skeleton structure.
           CSS: custom-property theming, 2-col body, break-inside/after,
                @media print + @page.
           JS:  3-state theme toggle (system/light/dark), persisted.
Phase 3 -- Render: Chrome --headless=new --no-pdf-header-footer
                          --print-to-pdf=output.pdf file:///abs/path.html
Phase 4 -- Verify: file output.pdf (page count); open output.pdf (visual).
Phase 5 -- (Optional) Derive Markdown via markdownify or author in MD first
           and convert to HTML via markdown2.
```

See the detailed sections below for the full CSS/JS/script recipes.

---

## What this skill does

`pdf` is the toolchain used to produce `sese.pdf`, `sese.html`, and
`sese.md` in `~/skills/sese.rnd/` from one piece of authored content.

The non-obvious constraint: achievable without installing LaTeX. The PDF
is rendered from the HTML by Chrome headless (or any modern browser with
a CLI print mode). The HTML carries `@media print` and `@page` rules that
switch it into a clean 2-column scientific layout when printed, while
remaining a pleasant reading experience on screen.

This is faster, requires no `sudo`, and produces a self-contained output
suitable for sharing without supplying the source.

## Recommended usage

Default posture: use this skill when you want a paper-quality PDF + a
shareable HTML + a Markdown source from one body of content, without
installing TeX Live.

Use this when:
- You want a paper that looks like a real paper but you do not need
  bibTeX, equation arrays, or theorem environments.
- You want the same content readable on the web (the HTML) and
  printable for distribution (the PDF).
- You do not have `pdflatex` and would rather not install ~100 MB
  for one document.
- The audience will read on a laptop or print on A4 / US Letter.

Do not use this skill when:
- You need IEEE / ACM / Springer LaTeX class compliance (use those
  classes via LaTeX).
- The document is math-heavy with display equations, multi-line
  alignment, theorem numbering (LaTeX is genuinely better).
- The body is long (50+ pages) and needs running heads, ToC,
  bibtex-style citations, hyperref cross-links across hundreds of
  references (LaTeX again).
- You need pixel-perfect typesetting for camera-ready submission
  (LaTeX's hyphenation and microtype are still ahead of browsers).

## Toolchain decision tree

```
Need PDF from formatted source?
+-- Need IEEE/ACM/Springer class compliance?
|      -> install MacTeX or basictex (sudo prompt). Use pdflatex.
+-- Need ASCII math but no native equations?
|      -> install pandoc + a small LaTeX (basictex). pandoc *.md -o *.pdf
+-- Have Chrome / Safari / a Chromium-like browser?
|      -> THIS SKILL: write self-contained HTML with @media print,
|         chrome headless --print-to-pdf
+-- Pure Python preferred, no install prompts?
|      -> pip install weasyprint; same HTML, weasyprint produces PDF
+-- Programmatic control, no HTML layer?
       -> pip install reportlab; build PDF page-by-page in Python
```

For research-grade content with ad-hoc layout, the third path
(Chrome headless) is the sweet spot. It is what `sese.pdf` was
built with.

## Inputs

A single Markdown-equivalent source document. In the sese example
the canonical source was `sese.txt` (plain text, no markdown
markup) and the Markdown and HTML were derived from it manually.
A more automated pipeline could use Python `markdown2` or `pandoc`
to convert Markdown to HTML.

## Outputs

```
<workdir>/
+-- <name>.txt    <- plain-text source (the "meat")
+-- <name>.md     <- Markdown (GitHub-renderable, web-friendly)
+-- <name>.html   <- self-contained HTML (one file, theme toggle)
+-- <name>.pdf    <- PDF produced from the HTML via Chrome headless
```

The four formats overlap in content but serve different purposes:
the `.txt` is the source-of-truth, the `.md` is for web rendering
(GitHub/Bitbucket), the `.html` is for self-contained distribution
(email an attachment), and the `.pdf` is for printing or academic
upload.

## Phase 1 -- Locate the PDF-rendering browser

```sh
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" --version
```

If Chrome is not present, alternatives:
- `/Applications/Safari.app/Contents/MacOS/Safari` (no `--print-to-pdf`
  CLI as of writing -- use AppleScript or `cupsfilter`)
- `/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge`
  (Chromium-based, same `--headless --print-to-pdf` flags)
- `/Applications/Brave Browser.app/Contents/MacOS/Brave Browser`
  (also Chromium-based)
- `chromium`, `google-chrome-stable` on Linux
- On Windows: `"C:\Program Files\Google\Chrome\Application\chrome.exe"`
  or `"C:\Program Files (x86)\Microsoft\Edge\Application\msedge.exe"`

For brevity the rest of this skill assumes `Google Chrome`. Any
Chromium-based browser will accept the same flags.

## Phase 2 -- Author the HTML template

The HTML is the load-bearing artefact. It carries:

1. The screen-readable layout (sticky toolbar, system/light/dark
   theme, single or 2-column body depending on viewport).
2. The print layout (`@media print` rules force monochrome, 2-column
   body, A4 page).
3. The theme toggle JavaScript.
4. All CSS inlined (no external stylesheets).
5. All JS inlined (no external scripts).
6. All fonts as system fonts (no `@import` of Google Fonts).

This makes the HTML one file. Drop it into an email attachment; the
recipient sees the exact paper without any externally-hosted
resource that might disappear in 6 months.

### Skeleton

```html
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>YOUR PAPER TITLE</title>
<style>
  /* CSS goes here -- see CSS patterns below */
</style>
</head>
<body>
  <div class="toolbar">
    <div class="title">YOUR PAPER TITLE</div>
    <div class="controls">
      <span class="hint">theme:</span>
      <button class="theme-toggle" id="themeToggle" aria-label="Toggle theme">
        <svg id="themeIcon" viewBox="0 0 24 24"></svg>
        <span id="themeLabel">System</span>
      </button>
    </div>
  </div>

  <main>
    <header class="paper-head">
      <h1>FULL PAPER TITLE</h1>
      <div class="authors">AUTHOR NAME</div>
      <div class="email">author@example.com</div>
    </header>

    <section class="abstract">
      <span class="label">Abstract</span>
      <!-- abstract text -->
    </section>

    <div class="body-columns">
      <!-- the body: <h2>, <h3>, <p>, <pre>, <table>, etc. -->
    </div>
  </main>

  <script>
    /* Theme toggle goes here -- see JS theme toggle below */
  </script>
</body>
</html>
```

## CSS patterns

### CSS custom-property theming

Define theme colours in `:root` for light, override in
`@media (prefers-color-scheme: dark)` for system dark, override
again under `html[data-theme="dark"]` for explicit user choice.

```css
:root {
  --bg:        #fafafa;
  --bg-card:   #ffffff;
  --fg:        #1a1a1a;
  --fg-muted:  #555;
  --accent:    #1f4e8c;
  --border:    #d8d8d8;
  --code-bg:   #f1f1f1;
  --code-fg:   #1a1a1a;
  --shadow:    0 1px 3px rgba(0,0,0,.06);
  --serif:     "Times New Roman", "Liberation Serif", serif;
  --sans:      -apple-system, BlinkMacSystemFont, "Helvetica Neue", Arial, sans-serif;
  --mono:      "SF Mono", "Menlo", "DejaVu Sans Mono", monospace;
}

@media (prefers-color-scheme: dark) {
  html:not([data-theme="light"]) {
    --bg:        #1a1a1c;
    --bg-card:   #232326;
    --fg:        #ececec;
    --fg-muted:  #a8a8a8;
    --accent:    #6ea0db;
    --border:    #3a3a3f;
    --code-bg:   #2a2a2e;
    --code-fg:   #ececec;
    --shadow:    0 1px 3px rgba(0,0,0,.4);
  }
}

html[data-theme="dark"] {
  --bg:        #1a1a1c;
  --bg-card:   #232326;
  /* ...same set... */
}
```

The `html:not([data-theme="light"])` qualifier is the key trick:
in System mode the user has set `data-theme` to neither `light` nor
`dark`, so the dark CSS applies when the OS is dark and the light
CSS otherwise. In explicit Light mode `data-theme="light"` blocks
the system-dark override.

Apply via `background: var(--bg); color: var(--fg);` etc.

### 2-column body layout (screen)

```css
.body-columns {
  column-count: 2;
  column-gap: 30px;
  column-rule: 1px solid var(--border);
  text-align: justify;
  hyphens: auto;
}
@media (max-width: 920px) {
  .body-columns { column-count: 1; }
}
```

Below 920 px viewport, drop to single column for readability on
phones and narrow windows.

### Avoid broken blocks across columns / pages

```css
pre, table, .callout {
  break-inside: avoid-column;
  page-break-inside: avoid;
}
h2, h3, h4 {
  break-after: avoid-column;
  page-break-after: avoid;
}
```

`break-inside: avoid-column` keeps code blocks and tables on a
single column. `break-after: avoid-column` keeps headings attached
to the following paragraph. Without these you get orphaned headings
at column-bottom and code blocks split across columns mid-line.

### @media print + @page for the PDF render

```css
@page {
  size: A4;
  margin: 18mm 16mm;
}

@media print {
  :root, html[data-theme="dark"], html[data-theme="light"] {
    --bg:       #ffffff;
    --bg-card:  #ffffff;
    --fg:       #000000;
    --fg-muted: #444;
    --accent:   #000000;
    --border:   #999;
    --code-bg:  #f4f4f4;
  }
  html, body {
    background: #fff;
    color: #000;
    font-size: 10.5pt;
    line-height: 1.42;
  }
  .toolbar { display: none !important; }
  main { max-width: none; padding: 0; margin: 0; }
  .body-columns {
    column-count: 2;
    column-gap: 6mm;
    column-rule: none;
  }
  pre { font-size: 8.5pt; line-height: 1.32; }
  table { font-size: 9pt; }
  h2 { font-size: 11pt; }
  h3 { font-size: 10pt; }
  p { orphans: 3; widows: 3; }
}
```

Two forcing decisions worth noting:

1. The print override resets all three theme states (`:root`,
   `html[data-theme="dark"]`, `html[data-theme="light"]`) to the
   same monochrome palette. You always want the PDF light-themed,
   regardless of which theme the user had on screen.
2. The `.toolbar { display: none !important; }` rule hides the
   theme button from the printed page -- the toolbar is for screen
   reading only.

`orphans: 3; widows: 3;` prevents single-line paragraphs from
splitting across pages with one line stranded alone at the top or
bottom.

### Page size selection

| Page | CSS | Use case |
|------|-----|----------|
| A4 (210 x 297 mm) | `@page { size: A4; }` | Europe, most academic |
| US Letter (8.5 x 11 in) | `@page { size: letter; }` | US |
| A5 (148 x 210 mm) | `@page { size: A5; }` | Small handouts |
| A4 landscape | `@page { size: A4 landscape; }` | Wide tables |
| Custom | `@page { size: 200mm 280mm; }` | Specific bound size |

## JS theme toggle (3-state, persisted)

```html
<script>
(function () {
  const KEY = "yourskill-theme";  // unique per document
  const NEXT  = { system: "light", light: "dark", dark: "system" };
  const LABEL = { system: "System", light: "Light", dark: "Dark" };
  const ICONS = {
    system: '<circle cx="12" cy="12" r="4"/>' +
            '<path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41' +
                  'M2 12h2M20 12h2M4.93 19.07l1.41-1.41M17.66 6.34l1.41-1.41"/>' +
            '<path d="M3 21h18" stroke-dasharray="2 2"/>',
    light:  '<circle cx="12" cy="12" r="4"/>' +
            '<path d="M12 2v2M12 20v2M4.93 4.93l1.41 1.41M17.66 17.66l1.41 1.41' +
                  'M2 12h2M20 12h2M4.93 19.07l1.41-1.41M17.66 6.34l1.41-1.41"/>',
    dark:   '<path d="M21 12.79A9 9 0 1 1 11.21 3 7 7 0 0 0 21 12.79z"/>'
  };

  function applyTheme(state) {
    const root = document.documentElement;
    if (state === "system") {
      root.removeAttribute("data-theme");
    } else {
      root.setAttribute("data-theme", state);
    }
    document.getElementById("themeIcon").innerHTML = ICONS[state];
    document.getElementById("themeLabel").textContent = LABEL[state];
  }

  function loadTheme() {
    const saved = localStorage.getItem(KEY);
    return (saved === "light" || saved === "dark" || saved === "system")
      ? saved : "system";
  }

  let current = loadTheme();
  applyTheme(current);

  document.getElementById("themeToggle").addEventListener("click", function () {
    current = NEXT[current];
    localStorage.setItem(KEY, current);
    applyTheme(current);
  });
})();
</script>
```

Why three states, not two:

- `System` (default): the page respects the user's OS-level dark-
  mode preference via `prefers-color-scheme`. This is the polite
  default.
- `Light`: explicit override to always-light, regardless of OS.
- `Dark`: explicit override to always-dark, regardless of OS.

Two-state toggles (light/dark only) ignore OS dark-mode entirely.
Three-state respects the OS by default and lets the user override
only when they actually want to.

The SVG icons live as innerHTML strings to keep the page
self-contained. The `viewBox="0 0 24 24"` and shared
`stroke="currentColor"` mean the icons inherit the current
foreground colour automatically.

## Phase 3 -- Generate the PDF with Chrome headless

The Chrome command:

```sh
"/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" \
  --headless=new \
  --disable-gpu \
  --no-pdf-header-footer \
  --print-to-pdf=output.pdf \
  "file:///absolute/path/to/source.html"
```

### Flag reference

| Flag | Effect |
|------|--------|
| `--headless=new` | Run Chrome without a UI; `new` is the post-2022 implementation with better print fidelity. `--headless` (old form) still works but `=new` is preferred. |
| `--disable-gpu` | Required on macOS for headless Chrome on some configurations; harmless when not. |
| `--no-pdf-header-footer` | Suppresses the default "page 1 / N" header and the file-path footer that Chrome adds for printed pages. Always use this for a paper. |
| `--print-to-pdf=<path>` | Output PDF path. Absolute or relative to CWD. |
| `--virtual-time-budget=10000` | (optional) Wait up to 10 s for JS/fonts to settle before snapshotting. Useful when the page has lazy-loaded resources. |
| `--hide-scrollbars` | (optional) Belt-and-braces; the `@media print` rules already hide them. |
| `"file:///...source.html"` | Input HTML. Must be an absolute file URL (or http(s)://) -- Chrome rejects relative paths. |

### Quirks

1. The URL must be absolute. A `file://./source.html` will silently
   produce an empty PDF. Use `file://$PWD/source.html` in bash, or
   construct via `pathlib.Path(src).absolute().as_uri()` in Python.
   On Windows use `pathlib.Path(src).resolve().as_uri()`.

2. Chrome ignores `@page { size: ...; }` from inline CSS unless
   `--no-pdf-header-footer` is set. Without that flag, Chrome
   overrides your page size to fit its header/footer template. Both
   `sese.pdf` and the template in this skill use the flag.

3. External resources don't load synchronously. If your HTML
   has `<link rel="stylesheet" href="https://...">` or
   `<img src="https://...">`, Chrome may snapshot before they
   finish. Inlining everything sidesteps this. If you must use
   externals, add `--virtual-time-budget=10000` to grant time.

4. Margins set in `@page` are honoured; margins set via the CLI
   `--print-to-pdf-margin-top=...` etc. are not always picked up by
   `--headless=new`. Prefer CSS `@page` for consistency.

5. No line numbers, no figure captions, no ToC. Chrome's print
   layout is good but not a publishing system. For those, you
   genuinely need LaTeX.

## Phase 4 -- Verify the output

```sh
file output.pdf
# -> PDF document, version 1.4, 8 pages
```

The page count depends on body length. A 35 KB body of paper-style
prose at 2-column 10.5 pt produces roughly 8-10 A4 pages.

Inspect visually:

```sh
open output.pdf
```

Check for:

1. 2-column body from page 2 onwards (page 1 starts with title,
   authors, abstract spanning the full width, then transitions to
   2-column for section 1 Introduction).
2. Code blocks intact -- no mid-line column breaks. If broken,
   add `break-inside: avoid-column;` to `pre`.
3. Tables intact -- same fix.
4. Headings not orphaned at column-bottom -- `break-after:
   avoid-column;` on `h2/h3/h4`.
5. No theme toolbar -- `.toolbar { display: none; }` in print
   media.
6. Page numbers absent unless you add them in `@page`. Add via:

   ```css
   @page {
     @bottom-center {
       content: counter(page);
       font-family: var(--serif);
       font-size: 9pt;
     }
   }
   ```

## Phase 5 -- Optional: also produce Markdown

If you authored in HTML directly (as done for `sese.html`), the
Markdown is a derived artefact. Two approaches:

### Manual derivation

Walk the HTML structurally and produce the corresponding Markdown.
Slow but the result is high quality and uses correct Markdown
idioms (proper tables, fenced code blocks, etc.).

### Programmatic conversion

```sh
pip install markdownify
python3 -c "
import markdownify, pathlib
html = pathlib.Path('sese.html').read_text()
md = markdownify.markdownify(html, heading_style='ATX')
pathlib.Path('sese.md').write_text(md)
"
```

`markdownify` does a reasonable job but produces lower-quality
Markdown than hand-authoring. Use it only when the volume justifies
the loss in quality.

A third option: author in Markdown directly and convert to HTML
via Python `markdown2`:

```sh
pip install markdown2
python3 -c "
import markdown2, pathlib
md = pathlib.Path('sese.md').read_text()
body = markdown2.markdown(md, extras=['tables','fenced-code-blocks','header-ids'])
template = pathlib.Path('template.html').read_text()
out = template.replace('<!-- BODY -->', body)
pathlib.Path('sese.html').write_text(out)
"
```

Where `template.html` is the skeleton from Phase 2 with a
`<!-- BODY -->` placeholder in the right place.

## Scripts

### Bash wrapper

Save as `~/skills/bin/make-paper.sh`:

```sh
#!/usr/bin/env bash
# make-paper.sh -- produce <name>.pdf from <name>.html via Chrome headless.
# Usage: make-paper.sh <name>.html

set -euo pipefail

if [ $# -lt 1 ]; then
    echo "Usage: $0 <name>.html [output.pdf]" >&2
    exit 2
fi

SRC="$1"
OUT="${2:-${SRC%.html}.pdf}"

if [ ! -f "$SRC" ]; then
    echo "Source HTML not found: $SRC" >&2
    exit 1
fi

CHROME="/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
for c in \
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" \
    "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge" \
    "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser" \
    "$(which chromium 2>/dev/null)" \
    "$(which google-chrome-stable 2>/dev/null)"
do
    if [ -x "$c" ]; then CHROME="$c"; break; fi
done

SRC_ABS="$(cd "$(dirname "$SRC")" && pwd)/$(basename "$SRC")"
OUT_ABS="$(cd "$(dirname "$OUT")" 2>/dev/null && pwd || pwd)/$(basename "$OUT")"

"$CHROME" \
    --headless=new \
    --disable-gpu \
    --no-pdf-header-footer \
    --print-to-pdf="$OUT_ABS" \
    "file://$SRC_ABS"

echo "Wrote: $OUT_ABS"
```

Make it executable: `chmod +x ~/skills/bin/make-paper.sh`. Then:

```sh
make-paper.sh sese.html
# -> Wrote: ~/skills/sese.rnd/sese.pdf
```

### Python wrapper

Save as `~/skills/bin/make-paper.py`:

```python
#!/usr/bin/env python3
"""make-paper.py -- produce PDF from HTML via Chrome headless.

Usage:
    make-paper.py <source.html> [<output.pdf>]
"""

import pathlib, shutil, subprocess, sys

CANDIDATES = [
    "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
    "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
    "/Applications/Brave Browser.app/Contents/MacOS/Brave Browser",
    shutil.which("chromium") or "",
    shutil.which("google-chrome-stable") or "",
]

def find_chrome():
    for c in CANDIDATES:
        if c and pathlib.Path(c).is_file():
            return c
    sys.exit("No Chromium-based browser found. Install Chrome or Edge.")

def render_pdf(src, out):
    src_uri = pathlib.Path(src).resolve().as_uri()
    out_abs = pathlib.Path(out).resolve()
    subprocess.run([
        find_chrome(),
        "--headless=new",
        "--disable-gpu",
        "--no-pdf-header-footer",
        f"--print-to-pdf={out_abs}",
        src_uri,
    ], check=True)
    print(f"Wrote: {out_abs}")

if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Usage: make-paper.py <source.html> [<output.pdf>]")
    src = sys.argv[1]
    out = sys.argv[2] if len(sys.argv) > 2 else src[:-5] + ".pdf"
    render_pdf(src, out)
```

Use:

```sh
python3 ~/skills/bin/make-paper.py sese.html
```

### Full pipeline: Markdown -> HTML -> PDF

Save as `~/skills/bin/md-to-paper.py`. Requires
`pip install markdown2`:

```python
#!/usr/bin/env python3
"""md-to-paper.py -- Markdown -> HTML -> PDF in one command.

Usage:
    md-to-paper.py <source.md> [<title>] [<author>]
Produces <source>.html and <source>.pdf in the same directory.
"""

import pathlib, sys, subprocess, shutil
import markdown2

TEMPLATE = r"""<!DOCTYPE html>
<html lang="en"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>__TITLE__</title>
<style>__CSS__</style>
</head><body>
<div class="toolbar">
  <div class="title">__TITLE__</div>
  <div class="controls">
    <span class="hint">theme:</span>
    <button class="theme-toggle" id="themeToggle">
      <svg id="themeIcon" viewBox="0 0 24 24"></svg>
      <span id="themeLabel">System</span>
    </button>
  </div>
</div>
<main>
<header class="paper-head">
  <h1>__TITLE__</h1>
  <div class="authors">__AUTHOR__</div>
</header>
<div class="body-columns">__BODY__</div>
</main>
<script>__JS__</script>
</body></html>"""

CSS = pathlib.Path(__file__).with_name("paper.css").read_text()
JS  = pathlib.Path(__file__).with_name("paper.js").read_text()

def main():
    if len(sys.argv) < 2:
        sys.exit("Usage: md-to-paper.py <source.md> [<title>] [<author>]")
    src = pathlib.Path(sys.argv[1])
    title  = sys.argv[2] if len(sys.argv) > 2 else src.stem
    author = sys.argv[3] if len(sys.argv) > 3 else ""

    body = markdown2.markdown(src.read_text(), extras=[
        "tables", "fenced-code-blocks", "header-ids",
        "code-friendly", "footnotes",
    ])
    html = (TEMPLATE
            .replace("__TITLE__",  title)
            .replace("__AUTHOR__", author)
            .replace("__CSS__",    CSS)
            .replace("__JS__",     JS)
            .replace("__BODY__",   body))

    out_html = src.with_suffix(".html")
    out_pdf  = src.with_suffix(".pdf")
    out_html.write_text(html)
    print(f"Wrote: {out_html}")

    chrome = next(
        (c for c in [
            "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome",
            "/Applications/Microsoft Edge.app/Contents/MacOS/Microsoft Edge",
        ] if pathlib.Path(c).is_file()),
        shutil.which("chromium"),
    )
    if not chrome:
        sys.exit("No Chromium-based browser found.")

    subprocess.run([
        chrome,
        "--headless=new",
        "--disable-gpu",
        "--no-pdf-header-footer",
        f"--print-to-pdf={out_pdf}",
        out_html.resolve().as_uri(),
    ], check=True)
    print(f"Wrote: {out_pdf}")

if __name__ == "__main__":
    main()
```

For this to work, place `paper.css` and `paper.js` (the CSS and JS
from sections above) next to the script.

## Quick reference card

1. Author content as plain text (`.txt`), Markdown (`.md`), or
   directly as HTML (`.html`). Pick whichever you prefer; the .pdf
   and .html are derived from the HTML source.
2. Compose HTML by wrapping the body in the template (skeleton
   from Phase 2). Inline the CSS and JS from the CSS patterns and
   JS theme toggle sections.
3. Render PDF via Chrome headless:

   ```sh
   "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome" \
     --headless=new \
     --disable-gpu \
     --no-pdf-header-footer \
     --print-to-pdf=output.pdf \
     "file://$PWD/source.html"
   ```

4. Verify with `file output.pdf` (should say "PDF document, ...
   N pages") and `open output.pdf` (visual check).
5. Common gotchas:
   - Use absolute `file://` URI, not relative.
   - Set `--no-pdf-header-footer`.
   - Inline all CSS/JS/fonts for true self-containment.
   - `@media print` and `@page` rules drive the PDF; iterate them
     by reloading in browser print-preview before rendering.
   - For column-broken code blocks, add `break-inside:
     avoid-column;` to `pre`.
   - For orphaned headings, add `break-after: avoid-column;` to
     `h2/h3/h4`.

## Appendix A -- Comparison with LaTeX

For a paper of comparable length (the sese paper, 8 PDF pages):

| Metric | LaTeX (pdflatex) | This skill (Chrome) |
|--------|------------------|---------------------|
| Tools installed | ~100 MB basictex (sudo) | none (Chrome already there) |
| Build time | ~3 s per run, 2-3 runs for refs | ~1 s, single pass |
| Typesetting quality | Excellent (Knuth/microtype) | Good (browser-level) |
| Math equations | Native, ideal | KaTeX or MathJax inline (extra setup) |
| BibTeX-style references | Native | Manual numbering |
| Cross-references | `\ref{}` + auto-numbering | Manual or JS |
| Author edits | Plain `.tex` | Plain `.html` |
| Output is also a web page | No (need `\usepackage[...]{hyperref}` + `pdf2htmlEX`) | Yes, the source HTML is the web page |
| Single self-contained file for sharing | PDF only | HTML + PDF |
| Theme toggle on web view | No | Yes |

For research papers with serious math or citation networks, use
LaTeX. For research papers with prose, code listings, tables, and
diagrams that should also live as a web page, this skill is the
faster path.

## Appendix B -- When the produced PDF looks wrong

Symptoms and fixes:

| Symptom | Cause | Fix |
|---------|-------|-----|
| All on one column | Body wrapper missing `column-count: 2;` | Wrap body in `<div class="body-columns">`. |
| Code blocks split across columns | `pre` missing break-inside rule | `pre { break-inside: avoid-column; }`. |
| Headings stranded at column bottom | No break-after on `h2/h3` | `h2,h3,h4 { break-after: avoid-column; }`. |
| Page header shows "1/8" and footer shows file path | `--no-pdf-header-footer` not set | Add the flag. |
| Colours print (you want monochrome) | `@media print` doesn't reset palette | Reset all CSS variables under `@media print`. |
| Theme toolbar appears in PDF | No print-time hide | `.toolbar { display: none !important; }` inside `@media print`. |
| Wrong paper size | No `@page { size: A4 }` or `@page { size: letter }` | Add `@page` rule with the size. |
| Empty PDF | Source URL was relative or Chrome failed silently | Use absolute `file://` URI; check Chrome's stderr. |
| Math symbols absent | The fonts aren't in the system | Stick to glyphs in standard system fonts, or inline a base64-encoded font as `data:` URL in `@font-face`. |
| Hyphenation looks wrong / not happening | `hyphens: auto` missing or browser doesn't support it | Set `hyphens: auto` on the body container; accept browser-level quality. |
