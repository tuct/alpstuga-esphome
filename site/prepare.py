"""Build the documentation site's content from the repo's markdown.

The pages stay where they are (README.md, docs/); this copies them into the
Starlight project, and the images they use into public/. Everything that is
particular to this repo is in config.json: the title, the menu, the pages that
stay on GitHub.

    python site/prepare.py         before `astro build`: pages, images, menu
    python site/prepare.py check   after it: every link within the site leads somewhere

Per page: README.md becomes the home page, paths are lowercased, the first
`# ` heading becomes the title, and links are rewritten to the site's URLs. A
link to a file that is not a page goes to GitHub. Run from anywhere; nothing
it writes is committed.
"""

import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import sys
from urllib.parse import unquote

SITE = Path(__file__).resolve().parent
ROOT = SITE.parent
DOCS = SITE / "src/content/docs"
PUBLIC = SITE / "public"
ASSETS = SITE / "src/assets"
DIST = SITE / "dist"
CONFIG = json.loads((SITE / "config.json").read_text(encoding="utf-8"))
REPO = CONFIG["repo"]
BASE = f"/{REPO}/"
GITHUB = f"https://github.com/tuct/{REPO}/"

# pages in docs/ that stay on GitHub: plans and designs (config.json)
OFFSITE = re.compile("|".join(CONFIG.get("offsite", [])) or r"(?!)")
IMG = re.compile(r"\.(png|jpe?g|svg|webp|gif)$", re.I)
LINK = re.compile(r'(\]\(|(?:src|href|srcset)=")([^)"#?\s]+)(\?[^)"#\s]*)?(#[^)"\s]*)?')


def pages():
    """the README and the pages in docs/"""
    found = ["README.md"]
    for root, dirs, files in os.walk(ROOT / "docs"):
        dirs[:] = [d for d in dirs if not d.startswith(".")]
        for name in files:
            rel = Path(root, name).relative_to(ROOT).as_posix()
            if name.endswith(".md") and not OFFSITE.search(rel):
                found.append(rel)
    return sorted(found)


def slug(rel):
    """a page's path under the base, as Starlight makes it; README.md is the home page"""
    if rel == "README.md":
        return ""
    p = PurePosixPath(rel)
    parts = list(p.parent.parts) + ([] if p.stem.lower() in ("readme", "index") else [p.stem])
    return "/".join(re.sub(r"[^a-z0-9_-]", "", x.lower()) for x in parts)


def url(rel):
    s = slug(rel)
    return f"{BASE}{s}/" if s else BASE


def yaml_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def summary(text):
    """the page's first paragraph, plain, for the search engines' snippet"""
    for block in re.split(r"\n\s*\n", text):
        b = block.strip()
        if not b or b[0] in "#<|![>`-*" or b.startswith("**Status"):
            continue
        b = re.sub(r"!\[[^\]]*\]\([^)]*\)", "", b)
        b = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", b)
        b = re.sub(r"[*_`]", "", re.sub(r"<[^>]+>", "", b))
        b = " ".join(b.split())
        if len(b) > 40:
            return b if len(b) <= 160 else b[:157].rsplit(" ", 1)[0] + "…"
    return None


def convert(rel, page_set, images):
    text = (ROOT / rel).read_text(encoding="utf-8")

    def fix(m):
        pre, target, query, frag = m.group(1), m.group(2), m.group(3) or "", m.group(4) or ""
        if re.match(r"^[a-z]+:|^/", target):
            return m.group(0)
        path = os.path.normpath(os.path.join(os.path.dirname(rel), target)).replace("\\", "/")
        if path.startswith(".."):
            return m.group(0)
        if IMG.search(path) and (ROOT / path).is_file():
            images.add(path)
            return f"{pre}{BASE}{path}{query}{frag}"
        if path == ".":
            return f"{pre}{BASE}{frag}"
        page = path if path.endswith(".md") else f"{path}/README.md"
        if page in page_set:
            return f"{pre}{url(page)}{frag.lower()}"
        kind = "tree" if (ROOT / path).is_dir() else "blob"
        return f"{pre}{GITHUB}{kind}/main/{path}{query}{frag}"

    text = LINK.sub(fix, text)
    text = re.sub(r"^<sub>\[↑ Back to top\]\(#readme-top\)</sub>\s*$", "", text, flags=re.M)
    m = re.search(r"^# (.+)$", text, re.M)
    title = m.group(1).strip() if m else PurePosixPath(rel).stem
    if m:
        text = text[: m.start()] + text[m.end() :]
    if rel == "README.md":
        title, description = CONFIG.get("homeTitle", CONFIG["title"]), CONFIG["description"]
    else:
        description = summary(text)
    front = [f"title: {yaml_str(title)}"]
    if description:
        front.append(f"description: {yaml_str(description)}")
    front.append(f"editUrl: {GITHUB}edit/main/{rel}")
    return "---\n" + "\n".join(front) + "\n---\n" + text


def sidebar(page_set):
    def item(label, target):
        if isinstance(target, list):
            return {"label": label, "items": [item(*x) for x in target]}
        if target.startswith("https://"):
            return {"label": label, "link": target, "attrs": {"target": "_blank"}}
        if target not in page_set:
            sys.exit(f"config.json: the menu's {target} is not a page")
        return {"label": label, "link": "/" + (slug(target) + "/" if slug(target) else "")}

    return [item("Home", "README.md")] + [item(*x) for x in CONFIG.get("sidebar", [])]


def build():
    for d in (DOCS, PUBLIC, ASSETS):
        shutil.rmtree(d, ignore_errors=True)
    all_pages = pages()
    page_set = set(all_pages)
    images = set()
    for rel in all_pages:
        dest = DOCS / ("index.md" if rel == "README.md" else slug(rel) + ".md")
        dest.parent.mkdir(parents=True, exist_ok=True)
        dest.write_text(convert(rel, page_set, images), encoding="utf-8")
    images.update({CONFIG["favicon"], CONFIG["ogImage"]})
    for img in sorted(images):
        dest = PUBLIC / img
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(ROOT / img, dest)
    ASSETS.mkdir(parents=True)
    shutil.copy2(ROOT / CONFIG["logo"], ASSETS / ("logo" + Path(CONFIG["logo"]).suffix))
    (SITE / "sidebar.json").write_text(json.dumps(sidebar(page_set), indent=1), encoding="utf-8")
    print(f"{len(all_pages)} pages, {len(images)} images")


def check():
    """every link within the built site leads to a page or a file"""
    broken = {}
    for html in DIST.rglob("*.html"):
        text = html.read_text(encoding="utf-8")
        for href in re.findall(r'(?:href|src)="(' + BASE + r'[^"#?]*)', text):
            path = DIST / unquote(href[len(BASE) :])
            if href != BASE and not path.is_file() and not (path / "index.html").is_file():
                broken.setdefault(href, html.relative_to(DIST).as_posix())
    for href, page in sorted(broken.items()):
        print(f"broken: {href} (on {page})")
    print(f"{len(broken)} broken links")
    return 1 if broken else 0


if __name__ == "__main__":
    command = sys.argv[1] if len(sys.argv) > 1 else "build"
    sys.exit({"build": build, "check": check}[command]() or 0)
