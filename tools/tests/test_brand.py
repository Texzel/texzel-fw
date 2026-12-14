"""The brand source, the lint test and the swap test.

    python3 tools/tests/test_brand.py        (ctest runs it as `brand`)

Three things are checked.
  1. Sync: the files made from brand/brand.json (brand/Kconfig.brand, web/bench/brand.js, web/bench/index.html) are up to date.
  2. Lint: no user facing string writes the product name as a bare word. It must come from the brand source. The few strings that
     must write the name (stable identifiers) are in tools/tests/brand_allowlist.txt, each with a reason.
  3. Swap: with the test brand `Zorbix` (tests/brand/brand_zorbix.json), every surface of this repository shows Zorbix and does
     not show the brand name: the Kconfig menus and defaults (which include the advertised Bluetooth name and the
     benchmark's console banner), and the web bench page.
"""
import fnmatch
import importlib.util
import os
import re
import sys
import tempfile
import unittest
from html.parser import HTMLParser
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "tools"))

import gen_brand  # noqa: E402
import mfbrand  # noqa: E402

ZORBIX = ROOT / "tests" / "brand" / "brand_zorbix.json"
ALLOWLIST = HERE / "brand_allowlist.txt"
KCONFIGURATION_LIB = Path.home() / "ncs" / "mf-ws335" / "zephyr" / "scripts" / "kconfig" / "kconfiglib.py"

# The name as a bare word: not touching a letter, a digit or an underscore. Stricter than the brief asks (it also catches
# "texzel-bench" and "texzel/rules"), because those are shown to people too. The previous name is never written here: tools/tests/test_old_name_gate.py
# keeps it out of the repository.
NEW = "texzel"
OLD = bytes.fromhex("6d656d726969").decode()  # the previous name, as bytes
BARE = re.compile(r"(?<![A-Za-z0-9_])" + NEW + r"(?![A-Za-z0-9_])", re.IGNORECASE)

SKIP_DIRS = {".git", "build", "modules", ".west", "__pycache__", "mcuboot-view", "target"}


# ------------------------------------------------------------------------------------------------ which files and strings are user facing

def repo_files(*patterns):
    found = []
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        for name in filenames:
            rel = Path(dirpath, name).relative_to(ROOT).as_posix()
            if any(fnmatch.fnmatch(rel, p) for p in patterns):
                found.append(rel)
    return sorted(found)


# (kind, include patterns, exclude patterns). Developer shell scripts, patches, docs, devicetree bindings, test fixtures and the
# host tests are not user facing and are not scanned. The brand section of docs/building.md lists them.
SURFACES = [
    ("kconfig", ["Kconfig", "*/Kconfig", "*/Kconfig.*", "*/*/Kconfig", "*/*/Kconfig.*", "*/*/*/Kconfig", "*/*/*/Kconfig.*"],
     ["brand/Kconfig.brand", "tools/bootsim/*"]),
    ("conf", ["boards/*/*.conf", "bench/boards/*.conf", "app/overlays/*.conf"], []),
    ("c", ["app/*.c", "app/*.h", "app/*/*.c", "app/*/*.h", "ports/*/*.c", "ports/*/*.h", "bench/src/*.c", "bench/core/*.c",
           "bench/core/*.h", "core/*.c", "core/*.h", "drivers/*/*.c", "drivers/*/*.h", "hal/*.h", "boards/*/*.c"], []),
    ("js", ["web/bench/*.js"], ["web/bench/test_*.js", "web/bench/brand.js"]),
    # index.html is made from the template; the sync test keeps it so, and the swap test reads the made page
    ("html", ["web/bench/index.html.in"], []),
    ("py", ["tools/fielddiag/*.py", "tools/gen_brand.py", "tools/mfbrand.py"], []),
]


def surface_files():
    for kind, include, exclude in SURFACES:
        for rel in repo_files(*include):
            if not any(fnmatch.fnmatch(rel, p) for p in exclude):
                yield kind, rel


def c_like_strings(text, quotes):
    """The string literals of C or JavaScript source, comments removed: a list of (line number, content)."""
    out = []
    i, n, line = 0, len(text), 1
    while i < n:
        ch = text[i]
        if ch == "\n":
            line += 1
            i += 1
        elif text.startswith("//", i):
            while i < n and text[i] != "\n":
                i += 1
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            line += text.count("\n", i, end)
            i = end
        elif ch in quotes:
            start, start_line = i + 1, line
            i += 1
            while i < n and text[i] != ch and text[i] != "\n":
                i += 2 if text[i] == "\\" else 1
            out.append((start_line, text[start:i]))
            i += 1
        else:
            i += 1
    return out


def python_strings(text):
    import ast
    tree = ast.parse(text)
    docstrings = set()
    for node in ast.walk(tree):
        if isinstance(node, (ast.Module, ast.ClassDef, ast.FunctionDef, ast.AsyncFunctionDef)) and node.body:
            first = node.body[0]
            if isinstance(first, ast.Expr) and isinstance(first.value, ast.Constant) and isinstance(first.value.value, str):
                docstrings.add(id(first.value))
    return [(n.lineno, n.value) for n in ast.walk(tree)
            if isinstance(n, ast.Constant) and isinstance(n.value, str) and id(n) not in docstrings]


def user_text(kind, text):
    """The pieces of a file that people can see: a list of (line number, text)."""
    if kind == "c":
        return c_like_strings(text, '"')
    if kind == "js":
        return c_like_strings(text, "\"'")
    if kind == "py":
        return python_strings(text)
    if kind == "html":
        text = re.sub(r"<!--.*?-->", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.DOTALL)
    pieces = []
    for number, line in enumerate(text.splitlines(), 1):
        if kind in ("kconfig", "conf"):
            line = line.split("#", 1)[0]
        pieces.append((number, line))
    return pieces


def load_allowlist():
    entries = []
    for number, raw in enumerate(ALLOWLIST.read_text(encoding="utf-8").splitlines(), 1):
        raw = raw.strip()
        if not raw or raw.startswith("#"):
            continue
        parts = [p.strip() for p in raw.split("|")]
        if len(parts) != 3 or not all(parts):
            raise ValueError("%s line %d: write `path glob | text on the line | reason`" % (ALLOWLIST.name, number))
        entries.append({"path": parts[0], "needle": parts[1], "reason": parts[2], "used": False, "line": number})
    return entries


def violations(kind, rel, text, allow):
    """Bare names in the user facing text of one file that no allowlist entry covers."""
    source_lines = text.splitlines()
    found = []
    for number, piece in user_text(kind, text):
        if not BARE.search(piece):
            continue
        source = source_lines[number - 1] if 0 < number <= len(source_lines) else piece
        covered = False
        for entry in allow:
            if fnmatch.fnmatch(rel, entry["path"]) and entry["needle"] in source:
                entry["used"] = True
                covered = True
        if not covered:
            found.append((rel, number, source.strip()))
    return found


def explain(found):
    return "\n".join(
        "%s:%d writes the product name as a bare word: %s\n    Read it from the brand source instead (brand/brand.json). In Kconfig use "
        "$(MF_BRAND_NAME), in C use CONFIG_MF_BRAND_NAME, on the web page use MF_BRAND.name. If it is a stable identifier that must keep "
        "the old name, add a line with a reason to tools/tests/brand_allowlist.txt." % item for item in found)


# ------------------------------------------------------------------------------------------------ 1. sync

class Sync(unittest.TestCase):
    def test_generated_files_are_up_to_date(self):
        self.assertEqual(gen_brand.main(["--check"]), 0)

    def test_brand_source_has_what_the_tools_need(self):
        brand = mfbrand.load(str(mfbrand.DEFAULT))
        self.assertEqual(brand["domain"], "texzel.com")
        self.assertTrue(brand["mark"]["placeholder"])
        self.assertIn("10-shortlist.png", brand["mark"]["todo"])
        self.assertEqual(set(brand["colors"]), {"light", "dark"})

    def test_the_brand_is_texzel_and_the_stable_identifiers_stay(self):
        brand = mfbrand.load(str(mfbrand.DEFAULT))
        self.assertEqual((brand["name"], brand["slug"], brand["ble_name"]), ("Texzel", "texzel", "Texzel"))
        self.assertEqual(mfbrand.ble_prefixes(brand), ["Texzel"], "only the name of the brand is matched, no name of an older board")
        kv = (ROOT / "ports" / "zephyr" / "mf_kv.c").read_text(encoding="utf-8")
        self.assertIn('#define SUBTREE "texzel"', kv, "the rules are kept under texzel/rules")
        self.assertIn("0x6d, 0x65, 0x6d, 0x72, 0x69, 0x69", kv, "the old key is read once, as bytes")
        self.assertEqual(len(re.findall(r"7a1f", (ROOT / "core" / "mf_gatt.h").read_text(encoding="utf-8"))) > 0, True)

    def test_kconfig_macros_agree_with_the_brand_source(self):
        brand = mfbrand.load(str(mfbrand.DEFAULT))
        macros = dict(re.findall(r"^(MF_BRAND_\w+) = (.*)$", (ROOT / "brand" / "Kconfig.brand").read_text(encoding="utf-8"), re.M))
        self.assertEqual(macros, {"MF_BRAND_NAME": brand["name"], "MF_BRAND_SLUG": brand["slug"], "MF_BRAND_BLE_NAME": brand["ble_name"]})

    def test_no_board_sets_the_advertised_name(self):
        for rel in repo_files("boards/*/*.conf"):
            text = (ROOT / rel).read_text(encoding="utf-8")
            self.assertNotRegex(text, r"(?m)^CONFIG_BT_DEVICE_NAME", rel + " sets the name; it comes from the brand source")


# ------------------------------------------------------------------------------------------------ 2. lint

class Lint(unittest.TestCase):
    def test_the_matcher(self):
        for text in ("texzel", "Texzel app", 'say "texzel"', "texzel-bench", "texzel/rules", "the TEXZEL box", "(texzel)"):
            self.assertTrue(BARE.search(text), text)
        for text in ("texzel_server", "texzel_fw", "xtexzel", "texzel2", "DT_HAS_TEXZEL_ESP32_ENABLED", "nothing"):
            self.assertFalse(BARE.search(text), text)

    def test_a_bare_name_fails_with_file_line_and_a_fix(self):
        found = violations("c", "app/src/x.c", '/* texzel in a comment */\nconst char *s = "texzel benchmark";\n', [])
        self.assertEqual([f[:2] for f in found], [("app/src/x.c", 2)])
        message = explain(found)
        self.assertIn("app/src/x.c:2", message)
        self.assertIn("brand/brand.json", message)
        self.assertEqual(violations("c", "app/src/x.c", '/* texzel in a comment */\nconst char *s = CONFIG_MF_BRAND_NAME;\n', []), [])
        self.assertTrue(violations("kconfig", "app/Kconfig", 'mainmenu "texzel firmware"\n', []))
        self.assertEqual(violations("kconfig", "app/Kconfig", '# texzel\nmainmenu "$(MF_BRAND_NAME) firmware"\n', []), [])
        self.assertTrue(violations("html", "web/bench/index.html", "<h1>texzel diagnostics</h1>\n", []))
        self.assertEqual(violations("html", "web/bench/index.html", "<!-- texzel -->\n<h1>{{name}}</h1>\n", []), [])
        self.assertTrue(violations("js", "web/bench/page.js", "var a = 'texzel-raw';\n", []))
        self.assertTrue(violations("py", "tools/fielddiag/x.py", 'x = "texzel tools"\n', []))
        self.assertEqual(violations("py", "tools/fielddiag/x.py", '"""texzel docstring"""\nx = 1\n', []), [])

    def test_the_allowlist_covers_a_line_only_with_a_reason(self):
        entry = {"path": "ports/*/*.c", "needle": "SUBTREE", "reason": "r", "used": False, "line": 1}
        self.assertEqual(violations("c", "ports/zephyr/mf_kv.c", '#define SUBTREE "texzel"\n', [entry]), [])
        self.assertTrue(entry["used"])
        self.assertTrue(violations("c", "ports/zephyr/mf_kv.c", 'const char *s = "texzel";\n', [dict(entry, used=False)]))

    def test_every_user_facing_string_reads_the_brand_source(self):
        allow = load_allowlist()
        found = []
        scanned = 0
        for kind, rel in surface_files():
            scanned += 1
            found += violations(kind, rel, (ROOT / rel).read_text(encoding="utf-8"), allow)
        self.assertGreater(scanned, 30, "the scan found too few files")
        self.assertEqual(found, [], "\n" + explain(found))
        stale = ["%s line %d" % (ALLOWLIST.name, e["line"]) for e in allow if not e["used"]]
        self.assertEqual(stale, [], "allowlist entries that match nothing: delete them")


# ------------------------------------------------------------------------------------------------ 3. swap

class Visible(HTMLParser):
    """The text a person can see or hear on a page: text nodes plus title, aria-label, alt, placeholder and value attributes."""

    def __init__(self):
        super().__init__()
        self.pieces = []

    def handle_data(self, data):
        self.pieces.append(data)

    def handle_starttag(self, tag, attrs):
        for key, value in attrs:
            if key in ("title", "aria-label", "alt", "placeholder", "value") and value:
                self.pieces.append(value)


def load_kconfiglib():
    if not KCONFIGURATION_LIB.is_file():
        return None
    spec = importlib.util.spec_from_file_location("kconfiglib_for_brand_test", KCONFIGURATION_LIB)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


def old_or_new_name(text):
    return re.findall(r"(?i)%s|%s" % (OLD, NEW), text)


class Swap(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        base = Path.home() / ".cache"
        base.mkdir(exist_ok=True)
        cls.tmp = tempfile.TemporaryDirectory(dir=str(base))
        cls.out = Path(cls.tmp.name)
        assert gen_brand.main(["--brand", str(ZORBIX), "--out", str(cls.out)]) == 0

    @classmethod
    def tearDownClass(cls):
        cls.tmp.cleanup()

    def test_the_test_brand_has_no_trace_of_either_name(self):
        text = ZORBIX.read_text(encoding="utf-8")
        self.assertEqual(mfbrand.load(str(ZORBIX))["name"], "Zorbix")
        self.assertEqual(old_or_new_name(text), [])

    def test_the_bench_page_shows_the_test_brand_only(self):
        page = (self.out / "web" / "bench" / "index.html").read_text(encoding="utf-8")
        parser = Visible()
        parser.feed(page)
        shown = "\n".join(parser.pieces)
        self.assertIn("Zorbix field diagnostics", shown)
        self.assertEqual(shown.count("Zorbix"), 2, "the title and the heading")
        self.assertEqual(old_or_new_name(page), [], "the whole page, markup and styles included")

    def test_the_bench_page_scripts_take_every_name_from_brand_js(self):
        brand_js = (self.out / "web" / "bench" / "brand.js").read_text(encoding="utf-8")
        self.assertIn('"name": "Zorbix"', brand_js)
        self.assertIn('"blePrefixes": [\n    "Zorbix"\n  ]', brand_js)
        self.assertEqual(old_or_new_name(brand_js), [])
        for rel in repo_files("web/bench/*.js"):
            if rel.endswith("test_mfdiag.js") or rel.endswith("brand.js"):
                continue
            self.assertEqual(old_or_new_name((ROOT / rel).read_text(encoding="utf-8")), [], rel)
        page_js = (ROOT / "web" / "bench" / "page.js").read_text(encoding="utf-8")
        self.assertIn("MF_BRAND.slug", page_js)
        self.assertIn("MF_BRAND.blePrefixes", page_js)

    def kconfig_tree(self, kconfiglib):
        """The real Kconfig roots, with the test brand and a stand in for Zephyr's own Kconfig.zephyr."""
        tree = self.out / "tree"
        for rel in repo_files("app/Kconfig", "bench/Kconfig", "ports/zephyr/Kconfig", "tests/zephyr/*/Kconfig"):
            (tree / rel).parent.mkdir(parents=True, exist_ok=True)
            (tree / rel).write_text((ROOT / rel).read_text(encoding="utf-8"), encoding="utf-8")
        (tree / "brand").mkdir(parents=True, exist_ok=True)
        (tree / "brand" / "Kconfig.brand").write_text((self.out / "brand" / "Kconfig.brand").read_text(encoding="utf-8"), encoding="utf-8")
        # Zephyr's own default for the name is read after ours and must lose.
        (tree / "Kconfig.zephyr").write_text('config BT_DEVICE_NAME\n\tstring "Device name"\n\tdefault "Test device"\n', encoding="utf-8")
        return tree

    def test_every_kconfig_menu_and_the_advertised_name_show_the_test_brand_only(self):
        kconfiglib = load_kconfiglib()
        if kconfiglib is None:
            self.skipTest("Zephyr's kconfiglib is not installed at " + str(KCONFIGURATION_LIB))
        tree = self.kconfig_tree(kconfiglib)
        roots = sorted(tree.glob("**/Kconfig"))
        roots = [r for r in roots if r.parent.name != "zephyr" or r.parent.parent.name != "ports"]
        self.assertGreaterEqual(len(roots), 9, roots)
        os.environ["srctree"] = str(tree)
        for root in roots:
            kconf = kconfiglib.Kconfig(str(root), warn=False)
            shown = [kconf.mainmenu_text]
            for node in kconf.node_iter():
                if node.prompt:
                    shown.append(node.prompt[0])
                if getattr(node, "help", None):   # this version of kconfiglib may not keep help texts; the lint reads them from the files
                    shown.append(node.help)
            for name in ("BT_DEVICE_NAME", "MF_BRAND_NAME", "MFB_FW_VERSION"):
                if name in kconf.syms and kconf.syms[name].str_value:
                    shown.append(kconf.syms[name].str_value)
            where = root.relative_to(tree).as_posix()
            text = "\n".join(shown)
            self.assertEqual(old_or_new_name(text), [], where)
            self.assertIn("Zorbix", kconf.mainmenu_text, where)
            self.assertEqual(kconf.syms["BT_DEVICE_NAME"].str_value, "Zorbix", where)
            self.assertEqual(kconf.syms["MF_BRAND_NAME"].str_value, "Zorbix", where)
            if where == "bench/Kconfig":
                self.assertEqual(kconf.syms["MFB_FW_VERSION"].str_value, "zorbix-bench-0.1.0")

    def test_the_console_banner_has_no_literal_name(self):
        text = (ROOT / "bench" / "src" / "mfb.c").read_text(encoding="utf-8")
        banners = [s for _, s in c_like_strings(text, '"') if "benchmark" in s]
        self.assertTrue(banners)
        for s in banners:
            self.assertEqual(BARE.findall(s), [], s)
        self.assertIn("CONFIG_MF_BRAND_NAME", text)


if __name__ == "__main__":
    unittest.main()
