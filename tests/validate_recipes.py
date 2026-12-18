#!/usr/bin/env python3
"""Validate the literal F_RECIPES database in EngModelRecipes.h.

Supported format: constexpr FRecipe F_RECIPES[] = {
    { fMakeCombination({{A1, C2}, {A3, A4}}), "NAME", "LINE 2" },
};
Contact aliases are read from EngModelFieldTypes.h.
One to three ordinary UTF-8 string literals; optional trailing commas.
This is deliberately a strict parser for this format, not a C++ compiler.
"""
import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
RECIPE_FILE = "EngModel/EngModelRecipes.h"
FIELD_TYPES_FILE = "EngModel/EngModelFieldTypes.h"
DISPLAY_WIDTH = 160
# Marske20RusEdit22.h, Eres_Arduino_Lib blob
# 989bb1bbbf6da6d8ccf1c81624055a7a321e48db.
# Each value: glyph width, xAdvance, xOffset. Restrict names to uppercase
# Latin/Cyrillic (without Ё), digits and supported punctuation.
GLYPHS = {c: (12, 14, 0) for c in
          "ABCDEFGHIJKLMNOPQRSTUVWXYZАБВГДЕЖЗИЙКЛМНОПРСТУФХЦЧШЩЪЫЬЭЮЯ0123456789"}
GLYPHS.update({c: (18, 20, 0) for c in "MWЖМФШ"})
GLYPHS.update({c: (14, 16, 0) for c in "ДЦ"})
GLYPHS.update({c: (16, 18, 0) for c in "ЫЮ"})
GLYPHS.update({c: (7, 9, 0) for c in "I1"})
GLYPHS.update({"Щ": (20, 22, 0), "Ъ": (15, 17, 0), "Z": (11, 13, 0),
               " ": (0, 7, 0), "-": (5, 7, 1), ".": (2, 5, 1),
               ":": (2, 6, 2), "/": (6, 6, 0),
               "(": (5, 7, 1), ")": (5, 7, 1)})

TOKEN = re.compile(r'(?P<comment>//[^\n]*|/\*[\s\S]*?\*/)|'
                   r'(?P<space>\s+)|(?P<string>"(?:\\[^\n]|[^"\\\n])*")|'
                   r'(?P<id>[A-Za-z_][A-Za-z_0-9]*)|(?P<number>[0-9]+)|(?P<other>.)')

@dataclass(frozen=True)
class Token:
    value: str
    line: int

@dataclass
class Recipe:
    line: int
    pairs: list
    names: list

@dataclass
class Issue:
    line: int
    message: str

class ParseError(ValueError):
    def __init__(self, line, message):
        super().__init__(message)
        self.line = line

def tokens(source):
    line = 1
    out = []
    for m in TOKEN.finditer(source):
        value = m.group()
        if m.lastgroup not in ("comment", "space"):
            out.append(Token(value, line))
        line += value.count("\n")
    out.append(Token("<EOF>", line))
    return out

class Parser:
    def __init__(self, ts):
        self.ts = ts
        self.i = 0

    def peek(self):
        return self.ts[self.i]

    def take(self, expected=None):
        t = self.peek()
        if t.value == "<EOF>" or (expected is not None and t.value != expected):
            raise ParseError(t.line, f"Ожидалось {expected or 'значение'}, получено {t.value}")
        self.i += 1
        return t

    def accept(self, value):
        if self.peek().value == value:
            self.i += 1
            return True
        return False

    def contact(self):
        t = self.take()
        if not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", t.value):
            raise ParseError(t.line, "Контакт должен быть указан идентификатором, например A1 или F01")
        return t

    def pair(self):
        self.take("{")
        a = self.contact()
        self.take(",")
        b = self.contact()
        self.accept(",")
        self.take("}")
        return a, b

    def recipe(self):
        start = self.take("{")
        self.take("fMakeCombination")
        self.take("(")
        self.take("{")
        pairs = []
        while self.peek().value != "}":
            pairs.append(self.pair())
            if not self.accept(","):
                break
        self.take("}")
        self.take(")")
        names = []
        while self.accept(","):
            if self.peek().value == "}":
                break
            t = self.take()
            if not t.value.startswith('"'):
                raise ParseError(t.line, "Название должно быть обычным строковым литералом")
            names.append(Token(t.value[1:-1], t.line))
        self.take("}")
        return Recipe(start.line, pairs, names)

    def database(self):
        # Find exactly one literal database declaration, ignoring comments.
        values = [t.value for t in self.ts]
        pattern = ["constexpr", "FRecipe", "F_RECIPES", "[", "]", "=", "{"]
        starts = [i for i in range(len(values))
                  if values[i:i+len(pattern)] == pattern]
        if len(starts) != 1:
            line = next((t.line for t in self.ts if t.value == "F_RECIPES"), 1)
            raise ParseError(line, "Нужна ровно одна база: constexpr FRecipe F_RECIPES[] = {...};")
        self.i = starts[0] + len(pattern)
        recipes = []
        while self.peek().value != "}":
            index = len(recipes) + 1
            try:
                recipes.append(self.recipe())
            except ParseError as e:
                raise ParseError(e.line, f"Рецепт #{index}: {e}") from e
            if not self.accept(","):
                break
        self.take("}")
        self.take(";")
        if not recipes:
            raise ParseError(self.ts[starts[0]].line, "База F_RECIPES пуста")
        return recipes

def parse_field_contacts(source, field_size):
    """Единственный источник карты: enum FContact; вернуть {F01: A1, ...}."""
    ts = tokens(source)
    values = [t.value for t in ts]
    pattern = ["enum", "FContact", ":", "uint8_t", "{"]
    starts = [i for i in range(len(values))
              if values[i:i+len(pattern)] == pattern]
    if len(starts) != 1:
        line = next((t.line for t in ts if t.value == "FContact"), 1)
        raise ParseError(line, "Нужно ровно одно объявление enum FContact : uint8_t {...};")
    parser = Parser(ts)
    parser.i = starts[0] + len(pattern)
    parser.take("NONE")
    parser.take("=")
    parser.take("0")
    parser.take(",")
    # Сначала должны идти физические индексы: они используются при сканировании.
    for index in range(1, field_size + 1):
        expected = f"F{index:02d}"
        t = parser.take()
        if t.value != expected:
            raise ParseError(t.line, f"Ожидался физический контакт {expected} "
                             f"с индексом {index}, получено {t.value}")
        if parser.accept("="):
            number = parser.take()
            if number.value != str(index):
                raise ParseError(number.line, f"{expected}: индекс должен быть {index}, "
                                 f"получено {number.value}")
        # Запятая после последнего индекса допустима и при отсутствии синонимов.
        if index < field_size or parser.peek().value != "}":
            parser.take(",")

    expected = {f"F{i:02d}" for i in range(1, field_size + 1)}
    mapping = {}
    coordinates = set()
    while parser.peek().value != "}":
        coord = parser.take()
        if not re.fullmatch(r"[A-F][1-6]", coord.value):
            raise ParseError(coord.line, f"Недопустимая игровая координата {coord.value}: "
                             "ожидается A1–F6")
        if coord.value in coordinates:
            raise ParseError(coord.line, f"Координата {coord.value} объявлена дважды")
        parser.take("=")
        contact = parser.take()
        if contact.value not in expected:
            raise ParseError(contact.line, f"{coord.value}: неизвестный физический контакт "
                             f"{contact.value}; ожидается F01–F{field_size:02d}")
        if contact.value in mapping:
            raise ParseError(contact.line, f"Контакт {contact.value} указан дважды: "
                             f"{mapping[contact.value]} и {coord.value}")
        coordinates.add(coord.value)
        mapping[contact.value] = coord.value
        if not parser.accept(","):
            break
    end = parser.take("}")
    parser.take(";")
    missing = sorted(expected - mapping.keys())
    if missing:
        raise ParseError(end.line, "Не объявлены игровые координаты для: " + ", ".join(missing))
    return mapping


def contact_names(mapping):
    """Оба написания одного контакта приводятся к его физическому имени."""
    return {name: contact for contact, coordinate in mapping.items()
            for name in (contact, coordinate)}


def name_width(value):
    x = 0
    left = None
    right = 0
    for c in value:
        w, advance, offset = GLYPHS[c]
        if w:
            left = x + offset if left is None else min(left, x + offset)
            right = max(right, x + offset + w)
        x += advance
    return 0 if left is None else right - left

def validate(source, field_size, mapping):
    try:
        recipes = Parser(tokens(source)).database()
    except ParseError as e:
        return [], [Issue(e.line, str(e))]
    issues = []
    summaries = []
    seen = {}
    valid_contacts = contact_names(mapping)
    for index, recipe in enumerate(recipes, 1):
        label = " ".join(n.value for n in recipe.names if n.value.strip()) or "<без названия>"
        prefix = f"Рецепт #{index} ({label})"
        before = len(issues)
        def error(line, message):
            issues.append(Issue(line, f"{prefix}: {message}"))

        if not recipe.pairs:
            error(recipe.line, "нет перемычек")
        if len(recipe.pairs) > field_size // 2:
            error(recipe.line, f"слишком много перемычек: {len(recipe.pairs)}, максимум {field_size // 2}")
        used = {}
        normalized = []
        pairs_valid = bool(recipe.pairs)
        for number, (a, b) in enumerate(recipe.pairs, 1):
            for t in (a, b):
                physical = valid_contacts.get(t.value)
                if physical is None:
                    error(t.line, f"перемычка #{number}: недопустимый контакт {t.value}")
                    pairs_valid = False
                    continue
                if physical in used:
                    previous, previous_name = used[physical]
                    error(t.line, f"контакт {t.value} ({physical}) повторно использован "
                          f"в перемычке #{number} (ранее #{previous}: {previous_name})")
                    pairs_valid = False
                else:
                    used[physical] = (number, t.value)
            physical_a = valid_contacts.get(a.value)
            physical_b = valid_contacts.get(b.value)
            if physical_a is not None and physical_a == physical_b:
                error(a.line, f"перемычка #{number}: {a.value} и {b.value} — "
                      "один контакт, соединён с самим собой")
                pairs_valid = False
            if physical_a is not None and physical_b is not None:
                normalized.append(tuple(sorted((physical_a, physical_b))))
        if pairs_valid:
            key = tuple(sorted(normalized))
            if key in seen:
                other, other_label, other_line = seen[key]
                error(recipe.line, f"дубликат комбинации рецепта #{other} ({other_label}, строка {other_line})")
            else:
                seen[key] = (index, label, recipe.line)

        if not recipe.names or not recipe.names[0].value.strip():
            error(recipe.names[0].line if recipe.names else recipe.line, "первая строка названия пуста")
        if len(recipe.names) > 3:
            error(recipe.names[3].line, f"слишком много строк названия: {len(recipe.names)}, максимум 3")
        if len(recipe.names) >= 3 and not recipe.names[1].value.strip() and recipe.names[2].value.strip():
            error(recipe.names[2].line, "третья строка заполнена при пустой второй")
        widths = []
        for n, t in enumerate(recipe.names, 1):
            s = t.value
            if s != s.strip():
                error(t.line, f"строка названия #{n}: лишние пробельные символы по краям")
            unsupported = sorted(set(s) - GLYPHS.keys())
            if unsupported:
                chars = ", ".join(f"{c!r} (U+{ord(c):04X})" for c in unsupported)
                error(t.line, f"строка названия #{n}: неподдерживаемые символы {chars}")
                continue
            if s and not any(c.isalnum() for c in s):
                error(t.line, f"строка названия #{n}: нет букв или цифр")
            width = name_width(s)
            widths.append(width)
            if width > DISPLAY_WIDTH:
                error(t.line, f"строка названия #{n}: ширина {width} px, максимум {DISPLAY_WIDTH} px")
        if len(issues) == before:
            summaries.append(f"{prefix}: OK, перемычек {len(recipe.pairs)}, ширина строк {widths} px")
    return summaries, issues

def field_size_from_settings(source):
    matches = re.findall(r"\bconstexpr\s+\w+\s+F_SIZE\s*=\s*(\d+)\s*;", source)
    if len(matches) != 1 or not 1 <= int(matches[0]) <= 255:
        raise ValueError("Не удалось определить F_SIZE из EngModelSettings.h")
    return int(matches[0])

def annotation(message, line, file=RECIPE_FILE):
    # Escape workflow commands; names are user-supplied source text.
    escaped = message.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")
    print(f"::error file={file},line={line}::{escaped}")

class ValidatorTests(unittest.TestCase):
    # Независимый пример поля; тесты не зависят от будущей разводки устройства.
    enum_source = ("enum FContact : uint8_t { NONE = 0, " +
                   ", ".join(f"F{i:02d}" for i in range(1, 24)) + ", " +
                   ", ".join(f"{chr(65+(i-1)//6)}{(i-1)%6+1} = F{i:02d}"
                             for i in range(1, 24)) + ", };")
    mapping = parse_field_contacts(enum_source, 23)

    def check_db(self, body):
        return validate("constexpr FRecipe F_RECIPES[] = {\n" + body + "\n};", 23,
                        self.mapping)

    def test_aliases(self):
        self.assertFalse(self.check_db(
            '{ fMakeCombination({{A1,F10},{A2,A3}}), "ТЕСТ" }')[1])
        _, issues = self.check_db(
            '{ fMakeCombination({{A1,F01},{A2,F02},{A1,B1},{F1,A4}}), "ТЕСТ" }')
        for fragment in ("самим собой", "повторно", "недопустимый контакт F1"):
            self.assertTrue(any(fragment in issue.message for issue in issues), fragment)

    def test_alias_duplicate(self):
        _, issues = self.check_db(
            '{ fMakeCombination({{F01,F10},{F02,F03}}), "А" },'
            '{ fMakeCombination({{A3,A2},{B4,A1}}), "Б" }')
        self.assertTrue(any("дубликат" in issue.message for issue in issues))

    def test_field_map(self):
        self.assertEqual(self.mapping["F01"], "A1")
        self.assertEqual(self.mapping["F23"], "D5")
        self.assertEqual(parse_field_contacts(
            "namespace FContacts { enum FContact : uint8_t { NONE=0, F01=1, F02=2, "
            "/* comment */ A6=F01, B5=F02 }; }", 2), {"F01": "A6", "F02": "B5"})

    def test_bad_field_map(self):
        cases = [
            ("A2 = F02", "A1 = F02", "Координата A1 объявлена дважды"),
            ("A2 = F02", "A2 = F01", "F01 указан дважды"),
            ("A2 = F02", "A2 = F24", "неизвестный физический контакт F24"),
            ("A2 = F02", "G2 = F02", "Недопустимая игровая координата G2"),
            ("A2 = F02, ", "", "Не объявлены игровые координаты для: F02"),
            ("F01, F02,", "F02, F01,", "Ожидался физический контакт F01"),
            ("F01, F02,", "F01 = 2, F02,", "F01: индекс должен быть 1"),
        ]
        for old, new, fragment in cases:
            with self.subTest(fragment=fragment), self.assertRaisesRegex(ParseError, fragment):
                parse_field_contacts(self.enum_source.replace(old, new), 23)


    def test_valid(self):
        good = ('{ fMakeCombination({{F01,F10},{F02,F03}}), "ОПТИЧЕСКИЙ","ИМПЛАНТ" },\n'
                '{ fMakeCombination({{F04,F05},{F11,F18},{F07,F23},}), "НЕЙРОННЫЙ","МОДУЛЬ","УСКОРЕНИЯ", },')
        summaries, issues = self.check_db(good)
        self.assertEqual(issues, [])
        self.assertEqual(len(summaries), 2)

    def test_contacts(self):
        _, issues = self.check_db('{ fMakeCombination({{F01,F01},{F01,F24},{NONE,F02}}), "ТЕСТ" }')
        for s in ("самим собой", "повторно", "F24", "NONE"):
            self.assertTrue(any(s in x.message for x in issues), s)

    def test_duplicate(self):
        _, issues = self.check_db('{ fMakeCombination({{F01,F10},{F02,F03}}), "А" },'
                                  '{ fMakeCombination({{F03,F02},{F10,F01}}), "Б" }')
        self.assertTrue(any("дубликат" in x.message and "#1" in x.message for x in issues))

    def test_name(self):
        _, issues = self.check_db('{ fMakeCombination({{F01,F02}}), "", "", "ЩЩЩЩЩЩЩЩ" },'
                                  '{ fMakeCombination({{F03,F04}}), " ё ", "А" }')
        for s in ("первая строка", "пустой второй", "ширина 174", "по краям", "неподдерживаемые"):
            self.assertTrue(any(s in x.message for x in issues), s)

    def test_empty(self):
        _, issues = self.check_db('{ fMakeCombination({}), "ТЕСТ" }')
        self.assertTrue(any("нет перемычек" in x.message for x in issues))
        self.assertTrue(self.check_db("")[1])
        self.assertTrue(validate("// no database", 23, self.mapping)[1])

    def test_syntax_and_comments(self):
        self.assertFalse(self.check_db('// comment\n{ fMakeCombination({/* comment */{F01,F02}}), "ТЕСТ" }')[1])
        self.assertTrue(self.check_db('{ fMakeCombination({{F01,F02}}), "ТЕСТ" } unexpected')[1])
        self.assertTrue(self.check_db('{ fMakeCombination({{F01,F02}}), SOME_MACRO }')[1])

    def test_glyphs(self):
        self.assertEqual(name_width("НЕСТАБИЛЬНЫ"), 156)
        self.assertEqual(name_width("НЕВОЗМОЖЕН"), 150)
        self.assertEqual(name_width("СБОЙ ОТЧЕТА"), 145)
        self.assertEqual(name_width("НАПРЯЖЕНИЯ"), 144)
        self.assertEqual(name_width(""), 0)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true", help="run validator unit tests")
    args = parser.parse_args()
    if args.self_test:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(ValidatorTests)
        return 0 if unittest.TextTestRunner(verbosity=2).run(suite).wasSuccessful() else 1
    try:
        size = field_size_from_settings((ROOT / "EngModel/EngModelSettings.h").read_text(encoding="utf-8-sig"))
        field_source = (ROOT / FIELD_TYPES_FILE).read_text(encoding="utf-8-sig")
        source = (ROOT / RECIPE_FILE).read_text(encoding="utf-8-sig")
    except (OSError, UnicodeError, ValueError) as e:
        print(f"Ошибка чтения конфигурации: {e}", file=sys.stderr)
        return 1
    try:
        mapping = parse_field_contacts(field_source, size)
    except ParseError as e:
        print(f"{FIELD_TYPES_FILE}:{e.line}: {e}")
        if __import__("os").environ.get("GITHUB_ACTIONS") == "true":
            annotation(str(e), e.line, FIELD_TYPES_FILE)
        return 1
    summaries, issues = validate(source, size, mapping)
    for s in summaries:
        print(s)
    for issue in issues:
        print(f"{RECIPE_FILE}:{issue.line}: {issue.message}")
        if __import__("os").environ.get("GITHUB_ACTIONS") == "true":
            annotation(issue.message, issue.line)
    print(f"Итог: корректных рецептов {len(summaries)}, ошибок {len(issues)}")
    return 1 if issues else 0

if __name__ == "__main__":
    sys.exit(main())
