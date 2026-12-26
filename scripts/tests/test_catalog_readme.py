"""Presentation boundary and freshness checks for the compact README generator."""
import copy
import importlib.machinery
import importlib.util
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
loader = importlib.machinery.SourceFileLoader("catalog_readme", str(ROOT / "scripts/catalog-readme"))
spec = importlib.util.spec_from_loader(loader.name, loader)
catalog = importlib.util.module_from_spec(spec)
loader.exec_module(catalog)


class CatalogReadmeTest(unittest.TestCase):
    def setUp(self):
        self.data = catalog.load()

    def test_showcase_includes_apps_and_music_equalizer(self):
        text = catalog.render(self.data)
        apps = [a for a in self.data["apps"] if a["group"] == "apps"]
        self.assertEqual(text.count("<img "), len(apps) + 1)
        self.assertIn("img/band/music/04-equalizer-on.png", text)
        for app in apps:
            self.assertIn("**" + app["name"] + "**", text)
        for app in self.data["apps"]:
            if app["group"] != "apps":
                self.assertNotIn("**" + app["name"] + "**", text)
        self.assertNotIn("img/companion/", text)
        self.assertNotIn("### Test apps", text)
        self.assertLess(text.index("**Music**"), text.index("**Home controls**"))
        for app in apps:
            for feature in app["features"]:
                self.assertIn("<li>" + catalog.html.escape(feature).replace("|", "&#124;") + "</li>", text)

    def test_credits_link_the_original_projects(self):
        text = catalog.render(self.data)
        for project in ("fit3-reader", "fit3-ask-ai", "fit3-toolkit"):
            self.assertIn(f'/{project}">', text)

    def test_invalid_selection_or_group_is_rejected(self):
        app = next(a for a in self.data["apps"] if a["group"] == "apps")
        for field, value in [("showcase", "absent.png"), ("showcase", None), ("group", "unknown")]:
            with self.subTest(field=field, value=value):
                data = copy.deepcopy(self.data)
                next(a for a in data["apps"] if a["id"] == app["id"])[field] = value
                self.assertTrue(catalog.presentation_problems(data))

    def test_caption_cannot_break_html_attribute_or_markdown_table(self):
        data = copy.deepcopy(self.data)
        app = next(a for a in data["apps"] if a.get("showcase"))
        shot = next(s for s in app["band"] if s["file"] == app["showcase"])
        shot["caption"] = 'A "quoted" <screen> | example'
        text = catalog.render(data)
        self.assertIn('alt="A &quot;quoted&quot; &lt;screen&gt; &#124; example"', text)

    def test_catalog_images_and_presentation_are_valid(self):
        self.assertEqual(catalog.presentation_problems(self.data), [])
        self.assertEqual(catalog.images_problems(self.data), [])

    def test_checked_in_showcase_is_fresh(self):
        result = subprocess.run([sys.executable, str(ROOT / "scripts/catalog-readme"), "--check"], capture_output=True, text=True)
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
