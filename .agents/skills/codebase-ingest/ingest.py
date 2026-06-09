#!/usr/bin/env python3
"""Ingest a local git repo into ./tmp/ingest.txt.

Discovery via `git ls-files` (respects .gitignore). Honors .agentignore.
Skips Xcode-generated files, asset catalogs, lockfiles, binaries.
Truncates LICENSE/COPYING/NOTICE blobs to first 5 lines.

Usage:
    python3 ingest.py [--scope PATH] [--force] [--clear] [--status]

Output:
    tmp/ingest.txt        the digest
    tmp/.code-ingested    sentinel manifest (timestamp, HEAD, file count, LOC)
"""
import os, sys, subprocess, fnmatch, datetime, argparse
from pathlib import Path

SKIP_PATTERNS = [
    "*.xcodeproj/*", "*.xcworkspace/*", "*.xcassets/*",
    "package-lock.json", "yarn.lock", "pnpm-lock.yaml", "Cargo.lock",
    ".idea/*", ".vscode/*",
]
BINARY_EXTS = {
    ".png",".jpg",".jpeg",".gif",".webp",".bmp",".tiff",".ico",".icns",
    ".svg",".pdf",".zip",".tar",".tgz",".gz",".bz2",".xz",".7z",
    ".gguf",".bin",".so",".dylib",".a",".o",".obj",".class",".jar",".wasm",
    ".heic",".mov",".mp4",".m4a",".wav",".mp3",".aac",".flac",
    ".ttf",".otf",".woff",".woff2",
    ".db",".sqlite",".sqlite3",".dat",".pkl",".npy",".npz",".pt",".onnx",
}
LICENSE_NAMES = {"LICENSE","LICENSE.md","LICENSE.txt","COPYING","COPYING.md","NOTICE","NOTICE.md"}
MAX_BYTES = 200 * 1024
SEP = "=" * 64

def sh(*cmd):
    return subprocess.check_output(list(cmd), text=True).strip()

def matches(path, pats):
    """Match `path` against a list of gitignore-ish patterns. Returns the
    matching pattern or None. Trailing '/' means directory (path starts
    with the prefix). Bare names (no '/') match any basename. Other
    patterns are fnmatched against the full path."""
    base = os.path.basename(path)
    for p in pats:
        if p.endswith("/"):
            if path.startswith(p) or path == p[:-1]:
                return p
            continue
        if fnmatch.fnmatch(path, p):
            return p
        if "/" not in p and fnmatch.fnmatch(base, p):
            return p
    return None

def is_binary(path):
    try:
        with open(path, "rb") as f:
            return b"\x00" in f.read(8192)
    except OSError:
        return True

def classify(rel, agentignore, scope, only_exts):
    if scope and not rel.startswith(scope):
        return "skip", f"out of scope ({scope})"
    if not os.path.isfile(rel):
        return "skip", "not a regular file (symlink/submodule)"
    ext = os.path.splitext(rel)[1].lower()
    if only_exts is not None and ext not in only_exts:
        return "skip", f"ext not in whitelist ({ext or 'none'})"
    if ext in BINARY_EXTS:
        return "skip", f"binary ({ext})"
    m = matches(rel, SKIP_PATTERNS)
    if m:
        return "skip", f"generated/noise ({m})"
    m = matches(rel, agentignore)
    if m:
        return "skip", f".agentignore ({m})"
    try:
        size = os.path.getsize(rel)
    except OSError:
        return "skip", "stat failed"
    name = os.path.basename(rel)
    if name in LICENSE_NAMES and size > 1024:
        return "trunc", f"license blob ({size}B)"
    if size > MAX_BYTES:
        return "skip", f"oversize ({size}B > {MAX_BYTES})"
    if is_binary(rel):
        return "skip", "binary content"
    return "include", None

def tree_lines(paths):
    root = {}
    for p in sorted(paths):
        node = root
        parts = p.split("/")
        for d in parts[:-1]:
            node = node.setdefault(d + "/", {})
        node[parts[-1]] = None
    out = []
    def walk(node, prefix=""):
        items = sorted(node.items(), key=lambda kv: (not kv[0].endswith("/"), kv[0]))
        for i, (name, sub) in enumerate(items):
            last = i == len(items) - 1
            out.append(prefix + ("└── " if last else "├── ") + name)
            if sub is not None:
                walk(sub, prefix + ("    " if last else "│   "))
    walk(root)
    return out

def read_lines(path, max_lines=None):
    try:
        text = Path(path).read_text(errors="replace")
    except OSError as e:
        return [f"<<read error: {e}>>"]
    lines = text.splitlines()
    return lines[:max_lines] if max_lines is not None else lines

def write_sentinel(root, sha, dirty, n_files, loc, scope, ext):
    Path(root, "tmp").mkdir(parents=True, exist_ok=True)
    Path(root, "tmp", ".code-ingested").write_text(
        f"timestamp: {datetime.datetime.now(datetime.timezone.utc).isoformat()}\n"
        f"git_head: {sha}\n"
        f"git_dirty: {str(dirty).lower()}\n"
        f"scope: {scope or 'full'}\n"
        f"ext: {ext or 'all'}\n"
        f"files: {n_files}\n"
        f"loc: {loc}\n"
        f"ingest_txt: tmp/ingest.txt\n"
    )

def cmd_clear(root):
    for f in ("tmp/ingest.txt", "tmp/.code-ingested"):
        p = Path(root, f)
        if p.exists():
            p.unlink()
            print(f"removed {f}")

def cmd_status(root):
    p = Path(root, "tmp", ".code-ingested")
    if p.exists():
        print(p.read_text(), end="")
    else:
        print("not ingested")

def sentinel_fresh(root, sha, dirty, ext):
    p = Path(root, "tmp", ".code-ingested")
    if not p.exists() or not Path(root, "tmp", "ingest.txt").exists():
        return False
    meta = dict(line.split(": ", 1) for line in p.read_text().splitlines() if ": " in line)
    return (meta.get("git_head") == sha
            and meta.get("git_dirty") == str(dirty).lower()
            and meta.get("ext", "all") == (ext or "all"))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scope", help="restrict to subtree (e.g. src/)")
    ap.add_argument("--ext", help="comma-separated extension whitelist (e.g. .swift,.c); only these are included")
    ap.add_argument("--force", action="store_true", help="re-ingest even if sentinel fresh")
    ap.add_argument("--clear", action="store_true", help="remove ingest.txt and sentinel, then exit")
    ap.add_argument("--status", action="store_true", help="print sentinel and exit")
    args = ap.parse_args()

    root = sh("git", "rev-parse", "--show-toplevel")
    os.chdir(root)

    if args.clear:
        cmd_clear(root); return
    if args.status:
        cmd_status(root); return

    sha = sh("git", "rev-parse", "--short=12", "HEAD")
    dirty = bool(sh("git", "status", "--porcelain"))

    only_exts = None
    if args.ext:
        only_exts = {("" if e.startswith(".") else ".") + e.strip().lower()
                     for e in args.ext.split(",") if e.strip()}

    if not args.force and sentinel_fresh(root, sha, dirty, args.ext):
        print(f"already ingested at HEAD {sha} ({'dirty' if dirty else 'clean'})")
        print("pass --force to re-ingest, --clear to reset")
        return

    files = sh("git", "ls-files").splitlines()
    agentignore = []
    ai = Path(".agentignore")
    if ai.exists():
        agentignore = [l.strip() for l in ai.read_text().splitlines()
                       if l.strip() and not l.startswith("#")]

    included, skipped, truncated = [], [], []
    for rel in files:
        kind, reason = classify(rel, agentignore, args.scope, only_exts)
        if kind == "include":
            included.append(rel)
        elif kind == "trunc":
            truncated.append((rel, reason))
        else:
            skipped.append((rel, reason))

    # Render per-file chunks first so we know body lengths.
    chunks = []  # (rel, n_body_lines, [chunk lines including header])
    for rel in sorted(included):
        body = read_lines(rel)
        chunk = [SEP, f"FILE: {rel}  ({len(body)} lines)", SEP] + body + [""]
        chunks.append((rel, len(body), chunk))
    for rel, reason in sorted(truncated):
        body = read_lines(rel, max_lines=5)
        chunk = [SEP, f"FILE: {rel}  (truncated - {reason})", SEP] + body + ["... (license body elided)", ""]
        chunks.append((rel, len(body), chunk))

    # Header section (fixed length, computed first).
    head = [
        f"Repository: {os.path.basename(root)}",
        f"HEAD: {sha} ({'dirty' if dirty else 'clean'})",
        f"Files: {len(included)+len(truncated)}   Skipped: {len(skipped)}   Truncated: {len(truncated)}",
        f"Generated: {datetime.datetime.now(datetime.timezone.utc).isoformat()}",
        f"Scope: {args.scope or 'full repo'}",
        "",
        "Directory structure (included files only):",
    ]
    head += tree_lines(included + [r for r, _ in truncated])
    head.append("")
    if skipped:
        head.append(f"Skipped ({len(skipped)}):")
        head += [f"  {p}  -  {r}" for p, r in skipped]
        head.append("")

    # Manifest section: title + N entries + blank line.
    manifest_title = "Manifest (path | lines | start_line_in_blob):"
    content_header = [SEP, "FILE CONTENTS", SEP, ""]
    # Body 0's HEADER line (first SEP of its chunk) sits at:
    #   len(head) + 1 (manifest title) + len(chunks) (entries) + 1 (blank) + len(content_header)
    # ...counting from line 1, so add 1.
    prefix_lines = len(head) + 1 + len(chunks) + 1 + len(content_header)
    offset = prefix_lines + 1  # 1-based line number of body 0's first SEP
    manifest = [manifest_title]
    for rel, n_body, chunk in chunks:
        body_first_line = offset + 3  # chunk[0]=SEP, chunk[1]=FILE:, chunk[2]=SEP, chunk[3]=body line 1
        manifest.append(f"  {rel}  |  {n_body}  |  {body_first_line}")
        offset += len(chunk)
    manifest.append("")

    out_lines = head + manifest + content_header
    for _, _, chunk in chunks:
        out_lines += chunk

    out_path = Path(root, "tmp", "ingest.txt")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text("\n".join(out_lines) + "\n")
    total_loc = sum(n for _, n, _ in chunks)
    write_sentinel(root, sha, dirty, len(included)+len(truncated), total_loc, args.scope, args.ext)

    print(f"ingested {len(included)+len(truncated)} files, {total_loc} LOC")
    print(f"  skipped:   {len(skipped)}")
    print(f"  truncated: {len(truncated)}")
    print(f"  output:    tmp/ingest.txt")

if __name__ == "__main__":
    main()
