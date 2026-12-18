"""Локальная проверка генератора карточек (требуется Pillow)."""
import itertools
import contextlib
import io
from pathlib import Path
import random
import sys
import tempfile
import unittest
from unittest.mock import patch
from xml.etree import ElementTree

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import generate_recipe_cards as cards


class RecipeCardTests(unittest.TestCase):
    def setUp(self):
        size = cards.field_size_from_settings(cards.SETTINGS_FILE.read_text(encoding="utf-8-sig"))
        self.mapping = cards.parse_field_contacts(
            cards.FIELD_TYPES_FILE.read_text(encoding="utf-8-sig"), size)

    def test_map(self):
        self.assertEqual(len(set(self.mapping.values())), len(self.mapping))
        self.assertTrue(set(self.mapping.values()) <= set(cards.POINTS))

    def test_read_cards_aliases(self):
        # Смена способа записи не должна менять ни пары, ни названия карточек.
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "recipes.h"
            def read(pair):
                path.write_text('constexpr FRecipe F_RECIPES[] = { '
                                '{ fMakeCombination({{' + pair + '}}), "ТЕСТ" } };',
                                encoding="utf-8")
                with patch.object(cards, "RECIPE_FILE", path):
                    return cards.read_cards()
            a, b = list(self.mapping)[:2]
            expected = read(f"{a}, {b}")
            self.assertEqual(read(f"{self.mapping[a]}, {self.mapping[b]}"), expected)
            self.assertEqual(read(f"{a}, {self.mapping[b]}"), expected)
            self.assertEqual(expected[0].pairs, ((self.mapping[a], self.mapping[b]),))

    def test_invalid_map_in_generator(self):
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "field.h"
            path.write_text("enum FContact : uint8_t { NONE=0, F01, F01 };",
                            encoding="utf-8")
            with patch.object(cards, "FIELD_TYPES_FILE", path):
                with self.assertRaisesRegex(ValueError, r"field.h:1:.*F02"):
                    cards.read_cards()

    def test_component_forms(self):
        forms = cards.CLASSIC_TEXT["component_forms"]
        for n, form in ((1, forms[0]), (2, forms[1]), (4, forms[1]),
                        (5, forms[2]), (11, forms[2]), (21, forms[0])):
            self.assertEqual(cards.component_form(n, forms), form)

    def check_routes(self, pairs):
        routes = cards.route_wires(pairs)
        self.assertEqual(len(routes), len(pairs))
        # Ориентация и порядок наложения могут различаться, но концы совпадают.
        self.assertEqual({frozenset((p[0], p[-1])) for p in routes},
                         {frozenset(cards.POINTS[c] for c in pair) for pair in pairs})
        previous = []
        crossings = []
        for route in routes:
            for pair in pairs:
                for coord in pair:
                    point = cards.POINTS[coord]
                    if point not in (route[0], route[-1]):
                        for a, b in cards.segments(route):
                            self.assertGreaterEqual(cards.distance_to_segment(point, a, b),
                                                    cards.CONTACT_CLEARANCE)
            self.assertTrue(all(cards.inside_grid(point) for point in route))
            new_crossings = cards.compatible_crossings(route, previous, crossings)
            self.assertIsNotNone(new_crossings)
            previous.append(route)
            crossings.extend(new_crossings)

    def test_all_single_jumpers(self):
        for pair in itertools.combinations(self.mapping.values(), 2):
            with self.subTest(pair=pair):
                self.check_routes((pair,))
                direct = tuple(cards.POINTS[p] for p in pair)
                self.assertEqual(cards.route_wires((pair,)), (direct,))

    def test_reported_cards(self):
        for pairs in [(("A1", "F4"),),
                      (("A1", "C2"), ("A3", "A4"), ("D5", "F1")),
                      (("A6", "B2"), ("C4", "E5"), ("B4", "F6"))]:
            self.check_routes(pairs)
            self.assertTrue(all(len(path) == 2 for path in cards.route_wires(pairs)))
        self.check_routes((("D5", "F1"), ("E3", "E5")))

    def test_random_combinations(self):
        rng = random.Random(857)
        for n in (2, 3, 4, 6, 8, 11):
            for _ in range(25):
                points = rng.sample(list(self.mapping.values()), 2*n)
                pairs = tuple(zip(points[::2], points[1::2]))
                with self.subTest(pairs=pairs):
                    self.check_routes(pairs)

    def test_fallback_keeps_other_routes_and_warns(self):
        pairs = (("A4", "E6"), ("B5", "E3"), ("B2", "C1"))
        original = cards.compatible_crossings

        def without_one_candidate(path, routed, crossings):
            return None if path[0] == cards.POINTS["A4"] else original(path, routed, crossings)

        warnings = []
        with patch.object(cards, "compatible_crossings", side_effect=without_one_candidate):
            routes = cards.route_wires(pairs, warn=warnings.append)
            # Другие перемычки по-прежнему присутствуют, проблемная — прямая.
            self.assertEqual(len(routes), 3)
            self.assertEqual(routes[-1], tuple(cards.POINTS[p] for p in pairs[0]))
            self.assertEqual(len(warnings), 1)
            self.assertIn("A4–E6", warnings[0])
            self.assertIn("прямая линия", warnings[0])
            card = cards.Card(1, 42, ("ТЕСТОВЫЙ", "ИМПЛАНТ"), pairs)
            console = io.StringIO()
            canvas = cards.Canvas(1600, cards.find_fonts(), "both")
            with contextlib.redirect_stderr(console), tempfile.TemporaryDirectory() as temp:
                cards.render_classic(canvas, card)
                paths = canvas.save(Path(temp) / "card")
                self.assertEqual(len(paths), 2)
                self.assertTrue(all(path.is_file() for path in paths))
            for fragment in ("Предупреждение", "рецепт #1", "ТЕСТОВЫЙ ИМПЛАНТ",
                             "строка 42", "A4–E6"):
                self.assertIn(fragment, console.getvalue())

    def test_render(self):
        # 36 одинаковых позиций, ровно два заполненных конца на компонент.
        card = cards.Card(1, 1, ("ТЕСТОВЫЙ", "ИМПЛАНТ"),
                          (("A4", "E6"), ("B5", "E3"), ("B2", "C1")))
        canvas = cards.Canvas(2400, cards.find_fonts(), "both")
        cards.render_classic(canvas, card)
        with tempfile.TemporaryDirectory() as temp:
            paths = canvas.save(Path(temp) / "card")
            with Image.open(paths[0]) as image:
                self.assertEqual(image.size, (2400, 1800))
                self.assertEqual(image.mode, "1")
            root = ElementTree.parse(paths[1]).getroot()
            circles = root.findall("{http://www.w3.org/2000/svg}circle")
            self.assertEqual(len(circles), 36)
            self.assertEqual(sum(c.get("fill") == "#000000" for c in circles), 6)
            self.assertEqual(sum(c.get("fill") == "#ffffff" for c in circles), 30)
            labels = " ".join(node.text or "" for node in root.findall(".//{http://www.w3.org/2000/svg}text"))
            self.assertNotIn("F01", labels)
            self.assertIn("КОНФИГУРАЦИЯ КОНТУРОВ", labels)

    def test_wire_over_unused_contact(self):
        # D5–F1 проходит через незадействованный контакт E3.
        card = cards.Card(1, 1, ("ТЕСТ",), (("D5", "F1"),))
        canvas = cards.Canvas(2560, cards.find_fonts(), "both")
        cards.render_classic(canvas, card)
        center = cards.POINTS["E3"]
        self.assertEqual(canvas.image.getpixel(tuple(map(round, canvas.px(center)))), 0)
        # PNG и SVG должны иметь один порядок слоёв.
        root = ElementTree.fromstring("\n".join((*canvas.svg, "</svg>")))
        ns = "{http://www.w3.org/2000/svg}"
        elements = list(root)
        empty = next(i for i, e in enumerate(elements)
                     if e.tag == ns + "circle" and float(e.get("cx")) == center[0]
                     and float(e.get("cy")) == center[1])
        wire = next(i for i, e in enumerate(elements)
                    if e.tag == ns + "polyline" and e.get("stroke-width") == str(cards.WIRE_WIDTH))
        self.assertLess(empty, wire)
        for i, e in enumerate(elements):
            if e.tag == ns + "circle" and e.get("fill") == "#000000":
                self.assertGreater(i, wire)

    def test_crossing_over_unused_contact(self):
        pairs = (("D5", "F1"), ("C1", "F4"))
        routes = cards.route_wires(pairs)
        self.check_routes(pairs)
        self.assertTrue(all(len(route) == 2 for route in routes))

    def test_large_table_and_configurable_instruction(self):
        coords = list(self.mapping.values())[:22]
        card = cards.Card(1, 1, ("ТЕСТ",), tuple(zip(coords[::2], coords[1::2])))
        original = cards.CLASSIC_TEXT["instruction"]
        try:
            fonts = cards.find_fonts()
            for instruction in ([], ["СТРОКА"]*9, ["СОЕДИНИТЬ КОМПОНЕНТЫ", "", "ЗАТЕМ НАЧАТЬ СИНТЕЗ"]):
                cards.CLASSIC_TEXT["instruction"] = instruction
                canvas = cards.Canvas(1600, fonts, "svg")
                cards.render_classic(canvas, card)
                root = ElementTree.fromstring("\n".join((*canvas.svg, "</svg>")))
                for node in root.findall(".//{http://www.w3.org/2000/svg}text"):
                    self.assertLess(float(node.get("y")), 468)
        finally:
            cards.CLASSIC_TEXT["instruction"] = original


if __name__ == "__main__":
    unittest.main(verbosity=2)
