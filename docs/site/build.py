"""Build the Nex library reference: docs/site/src/*.md into docs/site/*.html.

    python -I docs/site/build.py                    build every page
    python -I docs/site/build.py --check FILE...    only validate these source files

Source format: see docs/site/FORMAT.md. Every `nex check` and `nex fails=` block is run
through the compiler, so the build stops when the docs and `nex check` disagree.
"""
import html
import json
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SITE = Path(__file__).resolve().parent
ROOT = SITE.parent.parent
NEX = Path(os.environ.get("NEX", ROOT / "build/clang-cl-release/tools/nex/nex.exe"))

STATUS = {"checks": "Checks today", "partly": "Partly checks today", "decided": "Decided, not built",
          "proposed": "Proposed", "later": "Later"}
MODULES = ["Language", "Primitive types", "Core", "Views", "Collections", "Allocation", "Text",
           "Numbers and time", "Files and threads"]

KEYWORDS = set("as catch comptime const else enum false fn for from if impl import in interface let match pub return "
               "self static struct throw throws true type var edit take drop".split())
PRIMS = set("bool i8 i16 i32 i64 u8 u16 u32 u64 isize usize f32 f64 str void".split())
TOKEN = re.compile(r'(?P<com>//.*)|(?P<str>[fr]?"(?:\\.|[^"\\\n])*")|(?P<num>\b\d(?:\w|\.\d)*)|(?P<id>[A-Za-z_]\w*)')


def esc(s):
    return html.escape(s, quote=True)


def slug(s):
    return re.sub(r"[^a-z0-9_]+", "-", s.lower()).strip("-")


def highlight(src):
    out, last = [], 0
    for m in TOKEN.finditer(src):
        out.append(esc(src[last:m.start()]))
        last = m.end()
        kind, text = m.lastgroup, m.group()
        if kind == "id":
            if text in ("edit", "take"):
                kind = text
            elif text in KEYWORDS:
                kind = "kw"
            elif text in PRIMS or text[0].isupper():
                kind = "ty"
            elif re.match(r"(<[^()\n]*>)?\(", src[m.end():]):
                kind = "fun"
            else:
                out.append(esc(text))
                continue
        out.append('<span class="%s">%s</span>' % (kind, esc(text)))
    out.append(esc(src[last:]))
    return "".join(out)


class Problem(Exception):
    pass


def run_nex(source):
    with tempfile.TemporaryDirectory() as d:
        Path(d, "main.nex").write_text(source, encoding="utf-8", newline="\n")
        r = subprocess.run([str(NEX), "check", "main.nex"], cwd=d, capture_output=True, text=True)
    return r.returncode, (r.stdout + r.stderr).strip()


def code_block(info, body, where):
    """One fenced block. info is the text after the opening fence."""
    words = info.split()
    lang = words[0] if words else "text"
    if lang == "sig":
        return '<pre class="sig"><code>%s</code></pre>' % highlight(body)
    if lang != "nex":
        return '<pre><code>%s</code></pre>' % (highlight(body) if lang in ("rust", "cpp") else esc(body))
    lines = body.split("\n")
    hidden = [l for l in lines if l == "#" or l.startswith("# ")]
    shown = "\n".join(l for l in lines if l not in hidden).strip("\n")
    full = "\n".join(l[2:] if l in hidden else l for l in lines) + "\n"
    mode = words[1] if len(words) > 1 else ""
    label, after = "Not checked: <code>nex check</code> may reject this today", ""
    if mode == "check":
        rc, out = run_nex(full)
        if rc != 0 or out:
            raise Problem("%s: `nex check` block is rejected:\n%s\n--- program ---\n%s" % (where, out, full))
        label = "Accepted by <code>nex check</code>"
    elif mode.startswith("fails="):
        want = mode[6:]
        rc, out = run_nex(full)
        if hidden:
            raise Problem("%s: a fails= block cannot have hidden lines" % where)
        if rc != 1 or want not in out:
            raise Problem("%s: expected %s, got exit %d:\n%s" % (where, want, rc, out))
        label = "Rejected by <code>nex check</code>"
        shown_out = re.sub(r"^(error\[\w+\])", r'<b>\1</b>', esc(out), flags=re.M)
        after = '<pre class="diag"><code>%s</code></pre>' % shown_out
    elif mode:
        raise Problem("%s: unknown nex block mode %r" % (where, mode))
    return ('<figure class="ex %s"><figcaption><span>%s</span><button type="button" class="copy">Copy</button></figcaption>'
            '<pre><code>%s</code></pre>%s</figure>') % ("bad" if after else "ok" if mode else "unchecked", label,
                                                       highlight(shown), after)


def link(target):
    """Source files link to each other as .md, and to the documents from their own folder, src/."""
    path, mark, anchor = target.partition("#")
    if "/" not in path and path.endswith(".md") and (SITE / "src" / path).exists():
        path = path[:-3] + ".html"
    elif path.startswith("../../"):
        path = path[3:]
    return path + mark + anchor


def inline(s):
    codes = []

    def keep(m):
        codes.append("<code>%s</code>" % esc(m.group(1)))
        return "\0%d\0" % (len(codes) - 1)

    s = re.sub(r"`([^`]+)`", keep, s)
    s = esc(s)
    s = re.sub(r"\[([^\]]+)\]\(([^)\s]+)\)", lambda m: '<a href="%s">%s</a>' % (link(m.group(2)), m.group(1)), s)
    s = re.sub(r"\*\*(.+?)\*\*", r"<strong>\1</strong>", s)
    return re.sub("\0(\\d+)\0", lambda m: codes[int(m.group(1))], s)


def cells(line):
    return [c.strip().replace("\\|", "|") for c in re.split(r"(?<!\\)\|", line.strip().strip("|"))]


def markdown(text, where, prefix=""):
    lines, out, i = text.split("\n"), [], 0
    while i < len(lines):
        line = lines[i]
        if not line.strip():
            i += 1
        elif line.startswith("```"):
            j = i + 1
            while j < len(lines) and lines[j] != "```":
                j += 1
            if j == len(lines):
                raise Problem("%s: unclosed fence" % where)
            out.append(code_block(line[3:], "\n".join(lines[i + 1:j]), where))
            i = j + 1
        elif re.match(r"#{3,4} ", line):
            level, title = line.split(" ", 1)
            out.append("<h%d>%s</h%d>" % (len(level) + 1, inline(title), len(level) + 1))
            i += 1
        elif line.startswith("|"):
            rows = []
            while i < len(lines) and lines[i].startswith("|"):
                rows.append(cells(lines[i]))
                i += 1
            head, body = rows[0], rows[2:]
            out.append('<div class="scroll"><table><thead><tr>%s</tr></thead><tbody>%s</tbody></table></div>' % (
                "".join("<th>%s</th>" % inline(c) for c in head),
                "".join("<tr>%s</tr>" % "".join("<td>%s</td>" % inline(c) for c in r) for r in body)))
        elif re.match(r"(- |\d+\. )", line):
            tag = "ul" if line.startswith("- ") else "ol"
            items = []
            while i < len(lines) and (re.match(r"(- |\d+\. )", lines[i]) or lines[i].startswith("  ") and lines[i].strip()):
                if lines[i].startswith("  "):
                    items[-1] += " " + lines[i].strip()
                else:
                    items.append(re.sub(r"^(- |\d+\. )", "", lines[i]))
                i += 1
            out.append("<%s>%s</%s>" % (tag, "".join("<li>%s</li>" % inline(x) for x in items), tag))
        else:
            para = []
            while i < len(lines) and lines[i].strip() and not re.match(r"```|#{3,4} |\||- |\d+\. ", lines[i]):
                para.append(lines[i].strip())
                i += 1
            out.append("<p>%s</p>" % inline(" ".join(para)))
    return "".join(out)


def split_sections(body):
    """Split on `## ` headings that are not inside a fence."""
    parts, title, buf, fenced = [], None, [], False
    for line in body.split("\n"):
        if line.startswith("```"):
            fenced = not fenced
        if not fenced and line.startswith("## "):
            parts.append((title, "\n".join(buf)))
            title, buf = line[3:].strip(), []
        else:
            buf.append(line)
    parts.append((title, "\n".join(buf)))
    return parts


def mode_of(signature):
    first = signature.strip().split("\n")[0]
    for word, label in (("static fn", "static"), ("edit fn", "edits"), ("take fn", "takes")):
        if first.startswith(word):
            return label
    return "reads" if first.startswith("fn ") else ""


def load(path):
    text = path.read_text(encoding="utf-8").replace("\r\n", "\n")
    m = re.match(r"---\n(.*?)\n---\n", text, re.S)
    if not m:
        raise Problem("%s: no front matter" % path.name)
    meta = dict(l.split(": ", 1) for l in m.group(1).split("\n") if l.strip())
    for key in ("title", "module", "status", "summary", "order"):
        if key not in meta:
            raise Problem("%s: front matter has no %s" % (path.name, key))
    if meta["module"] not in MODULES:
        raise Problem("%s: module must be one of %s" % (path.name, MODULES))
    if meta["status"] not in STATUS:
        raise Problem("%s: status must be one of %s" % (path.name, list(STATUS)))
    meta["slug"] = path.stem
    meta["order"] = int(meta["order"])
    parts = split_sections(text[m.end():])
    intro, sections, members = parts[0][1], [], []
    for title, body in parts[1:]:
        attrs = re.match(r"(.*?)\s*\{(.*)\}$", title)
        if not attrs:
            sections.append((title, body))
            continue
        name = attrs.group(1).strip("`")
        kv = dict(a.split("=", 1) for a in re.findall(r'\w+="[^"]*"|\w+=\S+', attrs.group(2)))
        kv = {k: v.strip('"') for k, v in kv.items()}
        where = "%s ## %s" % (path.name, name)
        if kv.get("status") not in STATUS:
            raise Problem("%s: member needs status=%s" % (where, "|".join(STATUS)))
        sig = re.search(r"^```sig\n(.*?)^```\n?", body, re.S | re.M)
        if not sig:
            raise Problem("%s: no ```sig block" % where)
        rest = body[:sig.start()] + body[sig.end():]
        first = next((p for p in rest.strip().split("\n\n")), "")
        if not first or first.startswith(("#", "`" * 3, "|", "-")):
            raise Problem("%s: start with a one-sentence description after the signature" % where)
        if "### Example" not in rest:
            raise Problem("%s: no ### Example" % where)
        if kv["status"] == "checks" and not re.search(r"^```nex (check|fails=)", rest, re.M):
            raise Problem("%s: status=checks needs a `nex check` or `nex fails=` example" % where)
        members.append(dict(name=name, id=slug(name) or "op-%d" % len(members), status=kv["status"],
                            group=kv.get("group", "Methods"), sig=sig.group(1).rstrip(), body=rest,
                            brief=re.split(r"(?<=[.])\s", first.replace("\n", " "))[0]))
    ids = [x["id"] for x in members]
    for i, x in enumerate(members):
        if ids.index(x["id"]) != i:
            x["id"] += "-%d" % i
    return dict(meta=meta, intro=intro, sections=sections, members=members)


def status(s):
    return '<span class="st %s">%s</span>' % (s, STATUS[s])


def shell(title, pages, current, main, toc):
    tree = []
    for module in MODULES:
        links = "".join('<li><a href="%s.html"%s>%s</a></li>' % (
            p["meta"]["slug"], ' aria-current="page"' if p is current else "", esc(p["meta"]["title"]))
            for p in pages if p["meta"]["module"] == module)
        if links:
            open_ = " open" if current is None or current["meta"]["module"] == module else ""
            tree.append("<details%s><summary>%s</summary><ul>%s</ul></details>" % (open_, module, links))
    return """<!doctype html>
<html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="dark"><title>%s</title><link rel="stylesheet" href="style.css"></head>
<body>
<a class="skip" href="#main">Skip to content</a>
<header class="top">
<a class="brand" href="index.html">Nex <span>library reference</span></a>
<div class="search"><input id="q" type="search" placeholder="Search types and methods" aria-label="Search types and methods" autocomplete="off"><kbd>/</kbd>
<ul id="hits" hidden></ul></div>
<button type="button" id="menu" aria-expanded="false" aria-controls="side">Menu</button>
</header>
<div class="layout">
<nav id="side" class="side" aria-label="Library">%s</nav>
<main id="main" tabindex="-1">%s
<footer>Nex is a draft language. <code>nex check</code> checks programs, and <code>nex build</code> compiles a subset of the language for Windows x86-64, without <code>Buffer</code>, <code>String</code>, floating point, generics or test built-ins. Examples marked accepted or rejected were run through <code>nex check</code> when this page was built.</footer></main>
<nav class="toc" aria-label="On this page">%s</nav>
</div>
<script src="search.js"></script><script src="site.js"></script>
</body></html>
""" % (esc(title), "".join(tree), main, toc)


def render_page(page, pages):
    meta, members = page["meta"], page["members"]
    where = meta["slug"] + ".md"
    main = ['<h1><code>%s</code></h1><p class="facts">%s<span>%s</span></p>' % (esc(meta["title"]), status(meta["status"]), meta["module"])]
    main.append('<div class="summary">%s</div>' % markdown(meta["summary"], where))
    main.append(markdown(page["intro"], where))
    toc = []
    for title, body in page["sections"]:
        ident = "s-" + slug(title)
        main.append('<section><h2 id="%s">%s</h2>%s</section>' % (ident, inline(title), markdown(body, where)))
        toc.append('<li><a href="#%s">%s</a></li>' % (ident, inline(title)))
    groups = list(dict.fromkeys(m["group"] for m in members))
    if members:
        rows = []
        for g in groups:
            rows.append('<tr class="group"><th colspan="3">%s</th></tr>' % esc(g))
            for m in members:
                if m["group"] == g:
                    mode = mode_of(m["sig"])
                    rows.append('<tr><td><a href="#%s"><code>%s</code></a></td><td class="mode %s">%s</td><td>%s%s</td></tr>' % (
                        m["id"], esc(m["name"]), mode, mode, inline(m["brief"]),
                        " " + status(m["status"]) if m["status"] != meta["status"] else ""))
        main.append('<section><h2 id="members">All members</h2><div class="scroll"><table class="members">'
                    '<thead><tr><th>Name</th><th>Receiver</th><th>What it does</th></tr></thead><tbody>%s</tbody></table></div></section>' % "".join(rows))
        toc.append('<li><a href="#members">All members</a></li>')
    for g in groups:
        main.append('<h2 id="g-%s">%s</h2>' % (slug(g), esc(g)))
        links = []
        for m in members:
            if m["group"] != g:
                continue
            main.append('<section class="member"><div class="name"><h3 id="%s"><a href="#%s"><code>%s</code></a></h3>%s</div>'
                        '<pre class="sig"><code>%s</code></pre>%s</section>' % (
                            m["id"], m["id"], esc(m["name"]), status(m["status"]), highlight(m["sig"]),
                            markdown(m["body"], "%s ## %s" % (where, m["name"]))))
            links.append('<li><a href="#%s"><code>%s</code></a></li>' % (m["id"], esc(m["name"])))
        toc.append('<li><a href="#g-%s">%s</a><ul>%s</ul></li>' % (slug(g), esc(g), "".join(links)))
    return shell("%s · Nex" % meta["title"], pages, page, "".join(main),
                 "<p>On this page</p><ul>%s</ul>" % "".join(toc) if toc else "")


def render_index(pages):
    intro = (SITE / "index.md").read_text(encoding="utf-8").replace("\r\n", "\n")
    main = [markdown(re.sub(r"^# .*\n", "", intro), "index.md")]
    total = sum(len(p["members"]) for p in pages)
    main.insert(0, "<h1>Nex library reference</h1><p class=\"facts\"><span>%d pages, %d members</span></p>" % (len(pages), total))
    toc = []
    for module in MODULES:
        group = [p for p in pages if p["meta"]["module"] == module]
        if not group:
            continue
        rows = "".join('<tr><td><a href="%s.html"><code>%s</code></a></td><td>%s</td><td>%s</td></tr>' % (
            p["meta"]["slug"], esc(p["meta"]["title"]), inline(p["meta"]["summary"]), status(p["meta"]["status"])) for p in group)
        main.append('<h2 id="%s">%s</h2><div class="scroll"><table class="index"><tbody>%s</tbody></table></div>' % (slug(module), module, rows))
        toc.append('<li><a href="#%s">%s</a></li>' % (slug(module), module))
    return shell("Nex library reference", pages, None, "".join(main), "<p>On this page</p><ul>%s</ul>" % "".join(toc))


def main():
    if not NEX.exists():
        sys.exit("nex is not built: %s (set NEX to its path)" % NEX)
    try:
        if "--check" in sys.argv:
            for name in sys.argv[sys.argv.index("--check") + 1:]:
                page = load(Path(name))
                render_page(page, [page])
                print("ok %s: %d members" % (name, len(page["members"])))
            return
        pages = [load(p) for p in sorted((SITE / "src").glob("*.md"))]
        pages.sort(key=lambda p: (MODULES.index(p["meta"]["module"]), p["meta"]["order"]))
        with ThreadPoolExecutor(max_workers=6) as pool:
            rendered = list(pool.map(lambda p: render_page(p, pages), pages))
    except Problem as e:
        sys.exit(str(e))
    for page, text in zip(pages, rendered):
        (SITE / (page["meta"]["slug"] + ".html")).write_text(text, encoding="utf-8", newline="\n")
    (SITE / "index.html").write_text(render_index(pages), encoding="utf-8", newline="\n")
    hits = []
    for p in pages:
        url = p["meta"]["slug"] + ".html"
        hits.append([p["meta"]["title"], p["meta"]["module"], url])
        hits += [[m["name"], p["meta"]["title"], url + "#" + m["id"]] for m in p["members"]]
    (SITE / "search.js").write_text("const INDEX = %s;\n" % json.dumps(hits), encoding="utf-8", newline="\n")
    print("%d pages, %d members" % (len(pages), sum(len(p["members"]) for p in pages)))


if __name__ == "__main__":
    main()
