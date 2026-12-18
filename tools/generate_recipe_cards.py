#!/usr/bin/env python3
"""Генерация печатных карточек из F_RECIPES (PNG и/или SVG)."""
from __future__ import annotations

import argparse
from dataclasses import dataclass
from functools import lru_cache
from html import escape
import math
import os
from pathlib import Path
import random
import re
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
# Используем уже имеющиеся парсер и проверку рецептов, а не второй парсер C++.
sys.path.insert(0, str(ROOT / "tests"))
from validate_recipes import Parser, field_size_from_settings, tokens, validate


# =============================================================================
# НАСТРОЙКИ
# =============================================================================

RECIPE_FILE = ROOT / "EngModel" / "EngModelRecipes.h"
SETTINGS_FILE = ROOT / "EngModel" / "EngModelSettings.h"
OUTPUT_DIR = ROOT / "recipe_cards"

IMAGE_WIDTH = 2400                   # Высота вычисляется из пропорции 4:3.
PRINT_DPI = 300                     # Метаданные PNG; не меняют число пикселей.
DEFAULT_FORMAT = "png"              # png, svg, both
DEFAULT_TEMPLATE = "classic"

# При необходимости укажите пути к двум TTF/OTF-шрифтам с кириллицей.
# None — автоматический выбор моноширинного шрифта в системе.
FONT_REGULAR = None
FONT_BOLD = None

# Строки A–F, столбцы 1–6. None — физически не подключённая клетка.
# На печатной схеме ВСЕ 36 клеток отображаются одинаково.
FIELD_MAP = [
    ["F01", None,  "F02", "F03", None,  "F04"],  # A
    [None,  "F05", "F06", "F07", "F08", None ],  # B
    ["F09", "F10", None,  "F11", None,  "F12"],  # C
    ["F13", None,  "F14", None,  "F15", None ],  # D
    [None,  "F16", "F17", None,  "F18", "F19"],  # E
    ["F20", None,  "F21", "F22", None,  "F23"],  # F
]

# Все надписи первого шаблона.
CLASSIC_TEXT = {
    "header": "TECHNISCHE DOKUMENTATION // SYNTHESE",
    "field_heading": "КОНФИГУРАЦИЯ КОНТУРОВ",
    "count": "СИНТЕЗ / {count:02d} {component}",
    "component_forms": ("КОМПОНЕНТ", "КОМПОНЕНТА", "КОМПОНЕНТОВ"),
    "row_number": "{number:02d}",
    "title_separator": " ",
    # Можно добавлять и удалять строки. "" — пустая строка.
    "instruction": [
        "СОЕДИНИТЬ КОМПОНЕНТЫ",
        "СОГЛАСНО СХЕМЕ.",
        "",
        "ДОЖДАТЬСЯ",
        "ЗАВЕРШЕНИЯ СИНТЕЗА.",
    ],
    "footer": "INGENIEURPROTOKOLL // REV.01",
}

# =============================================================================
# ПРОВЕРКА И ЧТЕНИЕ РЕЦЕПТОВ
# =============================================================================

ROW_LABELS = "ABCDEF"
COL_LABELS = "123456"
LOGICAL_WIDTH, LOGICAL_HEIGHT = 640, 480


def validate_field_map(field_map, field_size):
    """Вернуть {F01: A1, ...} или сообщить обо всех найденных ошибках."""
    errors = []
    expected = {f"F{i:02d}" for i in range(1, field_size + 1)}
    mapping = {}
    if not isinstance(field_map, (list, tuple)) or len(field_map) != 6:
        raise ValueError("FIELD_MAP: требуется ровно 6 строк (A–F).")
    for row_index, row in enumerate(field_map):
        label = ROW_LABELS[row_index]
        if not isinstance(row, (list, tuple)) or len(row) != 6:
            errors.append(f"строка {label}: требуется ровно 6 клеток")
            continue
        for col_index, contact in enumerate(row):
            coordinate = label + COL_LABELS[col_index]
            if contact is None:
                continue
            if not isinstance(contact, str) or contact not in expected:
                errors.append(f"клетка {coordinate}: недопустимый контакт "
                              f"{contact!r}; ожидается F01–F{field_size:02d} или None")
            elif contact in mapping:
                errors.append(f"контакт {contact} указан дважды: "
                              f"{mapping[contact]} и {coordinate}")
            else:
                mapping[contact] = coordinate
    missing = sorted(expected - mapping.keys())
    if missing:
        errors.append("отсутствуют контакты: " + ", ".join(missing))
    if errors:
        raise ValueError("Ошибки FIELD_MAP:\n  - " + "\n  - ".join(errors))
    return mapping


@dataclass(frozen=True)
class Card:
    number: int
    line: int
    names: tuple[str, ...]
    pairs: tuple[tuple[str, str], ...]   # Только игровые координаты.


def read_cards():
    size = field_size_from_settings(SETTINGS_FILE.read_text(encoding="utf-8-sig"))
    mapping = validate_field_map(FIELD_MAP, size)
    source = RECIPE_FILE.read_text(encoding="utf-8-sig")
    _, issues = validate(source, size)
    if issues:
        raise ValueError("База рецептов не прошла проверку:\n" + "\n".join(
            f"  {RECIPE_FILE.name}:{issue.line}: {issue.message}" for issue in issues))
    recipes = Parser(tokens(source)).database()
    return [
        Card(index, recipe.line, tuple(t.value for t in recipe.names if t.value),
             tuple((mapping[a.value], mapping[b.value]) for a, b in recipe.pairs))
        for index, recipe in enumerate(recipes, 1)
    ]


def component_form(count, forms):
    if 11 <= count % 100 <= 14:
        return forms[2]
    return forms[0] if count % 10 == 1 else forms[1] if 2 <= count % 10 <= 4 else forms[2]


# =============================================================================
# ГЕОМЕТРИЯ ПОЛЯ И ТРАССИРОВКА ПЕРЕМЫЧЕК
# =============================================================================

# Координаты в логической системе 640x480 (утверждённый макет).
GRID_X, GRID_Y = 49, 141
CELL_W, CELL_H = 53, 48
CONTACT_RADIUS = 7
CONTACT_CLEARANCE = 12.5
WIRE_WIDTH = 3.5
WIRE_HALO = 10
WIRE_CLEARANCE = 7
MIN_CROSSING_DISTANCE = 12
Point = tuple[float, float]
Route = tuple[Point, ...]

POINTS = {r + c: (GRID_X + (j + .5) * CELL_W, GRID_Y + (i + .5) * CELL_H)
          for i, r in enumerate(ROW_LABELS) for j, c in enumerate(COL_LABELS)}


def sub(a, b):
    return a[0] - b[0], a[1] - b[1]


def cross(a, b):
    return a[0] * b[1] - a[1] * b[0]


def segments(path):
    return zip(path, path[1:])


def distance_to_segment(p, a, b):
    dx, dy = sub(b, a)
    length2 = dx * dx + dy * dy
    if not length2:
        return math.dist(p, a)
    t = max(0, min(1, ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / length2))
    return math.hypot(p[0] - a[0] - t * dx, p[1] - a[1] - t * dy)


def intersection(a, b, c, d):
    """Точка пересечения отрезков; параллельность проверяется отдельно."""
    ab, cd = sub(b, a), sub(d, c)
    det = cross(ab, cd)
    if abs(det) < 1e-8:
        return None
    t, u = cross(sub(c, a), cd) / det, cross(sub(c, a), ab) / det
    if 0 <= t <= 1 and 0 <= u <= 1:
        return a[0] + t * ab[0], a[1] + t * ab[1]
    return None


def segment_distance(a, b, c, d):
    if intersection(a, b, c, d) is not None:
        return 0
    return min(distance_to_segment(a, c, d), distance_to_segment(b, c, d),
               distance_to_segment(c, a, b), distance_to_segment(d, a, b))


def clear_of_contacts(path):
    """Не пересекать ни один из 34 посторонних контактов, даже отключённых."""
    obstacles = [p for p in POINTS.values() if p != path[0] and p != path[-1]]
    for a, b in segments(path):
        if any(distance_to_segment(p, a, b) < CONTACT_CLEARANCE for p in obstacles):
            return False
    return True


def inside_grid(p):
    margin = 7
    return (GRID_X + margin <= p[0] <= GRID_X + 6 * CELL_W - margin
            and GRID_Y + margin <= p[1] <= GRID_Y + 6 * CELL_H - margin)


@lru_cache(maxsize=512)
def route_candidates(start, end):
    """Сначала прямая, затем короткие ломаные в пределах поля."""
    a, b = POINTS[start], POINTS[end]
    dx, dy = sub(b, a)
    length = math.hypot(dx, dy)
    normal = -dy / length, dx / length

    def bend(fraction, offset):
        return (a[0] + fraction * dx + offset * normal[0],
                a[1] + fraction * dy + offset * normal[1])

    candidates = [(a, b)]
    # Одно или два колена. Перебираем обе стороны от прямой.
    for offset in range(8, 137, 8):
        for sign in (-1, 1):
            o = offset * sign
            for f in (.25, .375, .5, .625, .75):
                candidates.append((a, bend(f, o), b))
            for f1, f2 in ((.15, .85), (.25, .75), (.35, .65)):
                candidates.append((a, bend(f1, o), bend(f2, o), b))

    # Если прямые и короткие ломаные не подходят, используем свободные
    # промежутки между рядами/столбцами. Это помогает, например, при A1–F4.
    def corners(p, ox, oy):
        return [(p[0] + sx*CELL_W/2 + ox, p[1] + sy*CELL_H/2 + oy)
                for sx in (-1, 1) for sy in (-1, 1)]

    for ox in (0, -8, 8):
        for oy in (0, -8, 8):
            for c in corners(a, ox, oy):
                for d in corners(b, ox, oy):
                    candidates.extend(((a, c, d, b),
                                       (a, c, (c[0], d[1]), d, b),
                                       (a, c, (d[0], c[1]), d, b)))

    def simplify(path):
        result = []
        for p in path:
            if result and p == result[-1]:
                continue
            if len(result) > 1 and distance_to_segment(result[-1], result[-2], p) < 1e-8:
                result.pop()
            result.append(p)
        return tuple(result)

    def simple(path):
        # Не допускаем самопересечений и возврата по своему же отрезку.
        parts = list(segments(path))
        if any(math.dist(a, b) < 1 for a, b in parts):
            return False
        for i, (a, b) in enumerate(parts):
            for j, (c, d) in enumerate(parts[i+1:], i+1):
                if j == i+1:
                    if distance_to_segment(a, c, d) < 1e-8 or distance_to_segment(d, a, b) < 1e-8:
                        return False
                elif segment_distance(a, b, c, d) < WIRE_CLEARANCE:
                    return False
        return True

    valid = [path for path in dict.fromkeys(map(simplify, candidates))
             if all(inside_grid(p) for p in path) and clear_of_contacts(path) and simple(path)]
    return tuple(sorted(valid, key=lambda p: sum(math.dist(x, y) for x, y in segments(p))
                        + 8 * (len(p) - 2)))


def compatible_crossings(path, routed, crossings):
    """Разрешаем различимые пересечения, но не наложения и почти касания."""
    new_crossings = []
    for existing in routed:
        for a, b in segments(path):
            for c, d in segments(existing):
                point = intersection(a, b, c, d)
                if point is None:
                    if segment_distance(a, b, c, d) < WIRE_CLEARANCE:
                        return None
                    continue
                # Пересечение двух проводов должно оставаться видимым.
                if any(math.dist(point, p) < 16 for p in POINTS.values()):
                    return None
                sine = abs(cross(sub(b, a), sub(d, c))) / (math.dist(a, b) * math.dist(c, d))
                # Остроугольные пересечения дают слишком длинный разрыв.
                if sine < .32 or min(math.dist(point, p) for p in (a, b, c, d)) < 7:
                    return None
                if any(math.dist(point, p) < MIN_CROSSING_DISTANCE
                       for p in (*crossings, *new_crossings)):
                    return None
                new_crossings.append(point)
    return new_crossings


def route_wires(pairs, warn=None):
    """Трассировка; при неудаче используем прямые линии с предупреждением."""
    if warn is None:
        warn = lambda message: print(f"Предупреждение: {message}", file=sys.stderr)
    # Пустые кружки перекрывают прямую с белым зазором. Обходим только
    # занятые концы других перемычек. Запасные ломаные обходят все кружки.
    used = {POINTS[c] for pair in pairs for c in pair}
    candidates = []
    for a, b in pairs:
        direct = (POINTS[a], POINTS[b])
        options = route_candidates(a, b)
        if direct not in options and all(
                distance_to_segment(p, *direct) >= CONTACT_CLEARANCE
                for p in used.difference(direct)):
            options = (direct, *options)
        candidates.append(options)
    indices = list(range(len(pairs)))
    shortest = sorted(indices, key=lambda i: math.dist(*(POINTS[p] for p in pairs[i])))
    fewest = sorted(indices, key=lambda i: len(candidates[i]))
    orders = [indices, shortest[::-1], shortest, fewest, indices[::-1]]
    rng = random.Random(42)
    for _ in range(24):
        order = indices.copy()
        rng.shuffle(order)
        orders.append(order)

    seen = set()
    best_indices = []
    best_routes = []
    for order in orders:
        if tuple(order) in seen:
            continue
        seen.add(tuple(order))
        routed = []
        routed_indices = []
        crossings = []
        for i in order:
            for path in candidates[i]:
                new_crossings = compatible_crossings(path, routed, crossings)
                if new_crossings is not None:
                    routed.append(path)
                    routed_indices.append(i)
                    crossings.extend(new_crossings)
                    break
            # Если эта перемычка не разрешилась, всё равно пробуем остальные.
        if len(routed) == len(pairs):
            return tuple(routed)  # Порядок наложения линий при рисовании.
        if len(routed) > len(best_routes):
            best_routes = routed
            best_indices = routed_indices

    # Сохраняем наибольшее число успешно проложенных перемычек.
    # Для оставшихся обязательно рисуем прямую, даже если она пересекает
    # сторонние контакты или другие линии. Предупреждение не останавливает
    # генерацию, но сообщает, какую именно карточку надо проверить.
    for i, (a, b) in enumerate(pairs):
        if i not in best_indices:
            warn(f"перемычка {a}–{b}: не удалось подобрать однозначную "
                 "траекторию; используется прямая линия, возможно прохождение "
                 "через посторонние контакты или наложение на другие перемычки.")
            best_routes.append((POINTS[a], POINTS[b]))
    return tuple(best_routes)


# =============================================================================
# ПРИМИТИВЫ РИСОВАНИЯ: ОДНА ГЕОМЕТРИЯ ДЛЯ PNG И SVG
# =============================================================================

def find_fonts():
    if FONT_REGULAR is not None or FONT_BOLD is not None:
        if not FONT_REGULAR or not FONT_BOLD:
            raise ValueError("Укажите FONT_REGULAR и FONT_BOLD вместе.")
        pairs = [(FONT_REGULAR, FONT_BOLD)]
    else:
        windows = Path(os.environ.get("WINDIR", "C:/Windows")) / "Fonts"
        pairs = [
            ("DejaVuSansMono.ttf", "DejaVuSansMono-Bold.ttf"),
            (str(windows / "consola.ttf"), str(windows / "consolab.ttf")),
            (str(windows / "cour.ttf"), str(windows / "courbd.ttf")),
            ("LiberationMono-Regular.ttf", "LiberationMono-Bold.ttf"),
            ("/System/Library/Fonts/Supplemental/Courier New.ttf",
             "/System/Library/Fonts/Supplemental/Courier New Bold.ttf"),
        ]
    for regular, bold in pairs:
        try:
            ImageFont.truetype(regular, 20)
            ImageFont.truetype(bold, 20)
            return regular, bold
        except OSError:
            pass
    raise ValueError("Не найден моноширинный шрифт. Укажите FONT_REGULAR и "
                     "FONT_BOLD (TTF/OTF с кириллицей).")


def points_attribute(points):
    return " ".join(f"{x:.3f},{y:.3f}" for x, y in points)


class Canvas:
    """Общие примитивы; размеры заданы в координатах макета 640x480."""

    def __init__(self, width, font_paths, output_format):
        self.width = width
        self.height = width * 3 // 4
        self.scale = width / LOGICAL_WIDTH
        self.font_paths = font_paths
        self.font_family = ImageFont.truetype(font_paths[0], 20).getname()[0]
        self.font_cache = {}
        self.image = Image.new("L", (width, self.height), 255) if output_format in ("png", "both") else None
        self.draw = ImageDraw.Draw(self.image) if self.image is not None else None
        self.svg = [] if output_format in ("svg", "both") else None
        if self.svg is not None:
            self.svg.append(f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" '
                            f'height="{self.height}" viewBox="0 0 640 480">')
            self.svg.append('<rect width="640" height="480" fill="#ffffff"/>')

    def font(self, size, bold=False):
        key = (size, bold)
        if key not in self.font_cache:
            self.font_cache[key] = ImageFont.truetype(self.font_paths[bool(bold)], max(1, round(size * self.scale)))
        return self.font_cache[key]

    def px(self, p):
        return tuple(v * self.scale for v in p)

    @staticmethod
    def color(value):
        return "#ffffff" if value == "white" else "#000000"

    def line(self, points, width=1, color="black", dash=None):
        points = tuple(points)
        if self.draw is not None:
            if dash is None:
                self.draw.line([self.px(p) for p in points], fill=255 if color == "white" else 0,
                               width=max(1, round(width * self.scale)), joint="curve")
            else:
                for a, b in segments(points):
                    length = math.dist(a, b)
                    if not length:
                        continue
                    position = 0.0
                    while position < length:
                        t1, t2 = position / length, min(length, position + dash[0]) / length
                        p = (a[0] + (b[0] - a[0]) * t1, a[1] + (b[1] - a[1]) * t1)
                        q = (a[0] + (b[0] - a[0]) * t2, a[1] + (b[1] - a[1]) * t2)
                        self.draw.line([self.px(p), self.px(q)], fill=255 if color == "white" else 0,
                                       width=max(1, round(width * self.scale)))
                        position += sum(dash)
        if self.svg is not None:
            dashes = f' stroke-dasharray="{dash[0]} {dash[1]}"' if dash else ""
            self.svg.append(f'<polyline points="{points_attribute(points)}" fill="none" '
                            f'stroke="{self.color(color)}" stroke-width="{width}" stroke-linejoin="round"{dashes}/>')

    def polygon(self, points, fill=None, stroke=None, width=1):
        points = tuple(points)
        if self.draw is not None:
            if fill is not None:
                self.draw.polygon([self.px(p) for p in points], fill=255 if fill == "white" else 0)
            if stroke is not None:
                self.draw.line([self.px(p) for p in (*points, points[0])],
                               fill=255 if stroke == "white" else 0, width=max(1, round(width * self.scale)), joint="curve")
        if self.svg is not None:
            f = "none" if fill is None else self.color(fill)
            s = "none" if stroke is None else self.color(stroke)
            self.svg.append(f'<polygon points="{points_attribute(points)}" fill="{f}" stroke="{s}" stroke-width="{width}"/>')

    def rect(self, x, y, w, h, fill=None, stroke="black", width=1):
        self.polygon(((x, y), (x+w, y), (x+w, y+h), (x, y+h)), fill, stroke, width)

    def white_disc(self, x, y, r):
        if self.draw is not None:
            self.draw.ellipse((*self.px((x-r, y-r)), *self.px((x+r, y+r))), fill=255)
        if self.svg is not None:
            self.svg.append(f'<ellipse cx="{x}" cy="{y}" rx="{r}" ry="{r}" fill="white"/>')

    def circle(self, x, y, r, filled=False):
        if self.draw is not None:
            self.draw.ellipse((*self.px((x-r, y-r)), *self.px((x+r, y+r))),
                              fill=0 if filled else 255, outline=0, width=max(1, round(1.5 * self.scale)))
        if self.svg is not None:
            self.svg.append(f'<circle cx="{x}" cy="{y}" r="{r}" fill="{self.color("black" if filled else "white")}" '
                            'stroke="#000000" stroke-width="1.5"/>')

    def measure(self, value, size, bold=False, spacing=0):
        font = self.font(size, bold)
        if spacing:
            return sum(font.getlength(c) for c in value) / self.scale + max(0, len(value)-1)*spacing
        return font.getlength(value) / self.scale

    def fit(self, value, width, preferred, bold=False, spacing=0, minimum=7):
        for size in range(preferred, minimum-1, -1):
            if self.measure(value, size, bold, spacing) <= width:
                return size
        raise ValueError(f"надпись не помещается: {value!r}. Сократите её или измените макет.")

    def text(self, x, y, value, size, bold=False, color="black", align="left", spacing=0):
        # y — базовая линия текста. В SVG и PNG используются одинаковые координаты.
        if not value:
            return
        if "\n" in value or "\r" in value:
            raise ValueError(f"перенос строки в однострочной надписи: {value!r}")
        width = self.measure(value, size, bold, spacing)
        x -= width / 2 if align == "center" else width if align == "right" else 0
        font = self.font(size, bold)
        if self.draw is not None:
            fill = 255 if color == "white" else 0
            if spacing:
                xx = x
                for c in value:
                    self.draw.text(self.px((xx, y)), c, font=font, fill=fill, anchor="ls")
                    xx += font.getlength(c) / self.scale + spacing
            else:
                self.draw.text(self.px((x, y)), value, font=font, fill=fill, anchor="ls")
        if self.svg is not None:
            weight = "bold" if bold else "normal"
            self.svg.append(f'<text x="{x:.3f}" y="{y:.3f}" font-family="{escape(self.font_family, quote=True)}, monospace" '
                            f'font-size="{size}" font-weight="{weight}" letter-spacing="{spacing}" '
                            f'fill="{self.color(color)}" xml:space="preserve">{escape(value)}</text>')

    def save(self, stem):
        paths = []
        if self.image is not None:
            path = stem.with_suffix(".png")
            # Строго 1-битное чёрно-белое изображение, без серого и dithering.
            self.image.point(lambda v: 255 if v >= 128 else 0, mode="1").save(path, dpi=(PRINT_DPI, PRINT_DPI))
            paths.append(path)
        if self.svg is not None:
            path = stem.with_suffix(".svg")
            path.write_text("\n".join((*self.svg, "</svg>")) + "\n", encoding="utf-8")
            paths.append(path)
        return paths


# =============================================================================
# ШАБЛОНЫ КАРТОЧЕК
# =============================================================================

def draw_field(canvas, card):
    for j, label in enumerate(COL_LABELS):
        canvas.text(GRID_X + (j+.5)*CELL_W, 135, label, 16, True, align="center")
    for i, label in enumerate(ROW_LABELS):
        canvas.text(40, GRID_Y + (i+.5)*CELL_H + 5, label, 16, True, align="center")
    canvas.rect(GRID_X, GRID_Y, CELL_W*6, CELL_H*6, width=1.4)
    for i in range(1, 6):
        x, y = GRID_X + CELL_W*i, GRID_Y + CELL_H*i
        canvas.line(((x, GRID_Y), (x, GRID_Y+CELL_H*6)), .55, dash=(2, 4))
        canvas.line(((GRID_X, y), (GRID_X+CELL_W*6, y)), .55, dash=(2, 4))

    def warn_route(message):
        print(f"Предупреждение: рецепт #{card.number} ({' '.join(card.names)}, "
              f"строка {card.line}): {message}", file=sys.stderr)

    for path in route_wires(card.pairs, warn=warn_route):
        canvas.line(path, WIRE_HALO, "white")
        canvas.line(path, WIRE_WIDTH)
    used = {coordinate for pair in card.pairs for coordinate in pair}
    # Важно: рисуем все позиции из POINTS, а не только контакты из FIELD_MAP.
    for coordinate, (x, y) in POINTS.items():
        if coordinate not in used:
            canvas.white_disc(x, y, CONTACT_RADIUS + 2.5)
        canvas.circle(x, y, CONTACT_RADIUS, coordinate in used)


def draw_component_list(canvas, card, text):
    count = len(card.pairs)
    canvas.line(((385, 122), (385, 429)))
    label = text["count"].format(count=count, component=component_form(count, text["component_forms"]))
    canvas.text(402, 140, label, canvas.fit(label, 202, 12, True), True)
    canvas.line(((402, 150), (604, 150)), 3)

    instructions = text["instruction"]
    if not isinstance(instructions, (list, tuple)) or not all(isinstance(s, str) for s in instructions):
        raise ValueError("instruction: требуется список строк (пустая строка — пустая строка в макете).")
    instruction_size = min((canvas.fit(s, 202, 10) for s in instructions), default=10)
    # Автоматически делим высоту панели между таблицей и инструкцией.
    top = 162
    for instr_size in range(instruction_size, 6, -1):
        instr_step = 1.4 * instr_size
        instr_height = (len(instructions)-1)*instr_step + instr_size if instructions else 0
        max_divider = 429 - (instr_height + 24 if instructions else 0)
        divider = min(max_divider, max(313, top + (count-1)*49 + 28 + 25))
        available = divider - top - 12
        if (count-1)*49 + 28 <= available:
            step, box_h = 49, 28
        else:
            step = available / (count - .2)
            box_h = min(28, .8*step)
        if box_h >= 10:
            break
    else:
        raise ValueError("таблица и инструкция не помещаются; сократите инструкцию.")
    number_size = min(11, max(7, int(box_h*.65)))
    coord_size = min(17, max(7, int(box_h*.70)))
    for i, (a, b) in enumerate(card.pairs):
        y = top + i*step
        center = y + box_h/2
        number = text["row_number"].format(number=i+1)
        canvas.text(402, center+number_size*.35, number,
                    canvas.fit(number, 28, number_size), False)
        canvas.rect(433, y, 50, box_h)
        canvas.text(458, center+coord_size*.35, a, coord_size, True, align="center")
        canvas.line(((483, center), (507, center)), 2)
        canvas.rect(507, y, 50, box_h)
        canvas.text(532, center+coord_size*.35, b, coord_size, True, align="center")
    if instructions:
        canvas.line(((402, divider), (604, divider)))
        baseline = divider + 11 + instr_size
        for i, line in enumerate(instructions):
            canvas.text(402, baseline + i*instr_step, line, instr_size)


def render_classic(canvas, card):
    text = CLASSIC_TEXT
    canvas.polygon(((12, 12), (612, 12), (628, 28), (628, 452),
                    (612, 468), (28, 468), (12, 452)), stroke="black", width=2)
    canvas.polygon(((20, 20), (604, 20), (620, 36), (620, 79), (20, 79)), fill="black")
    header = text["header"]
    canvas.text(34, 40, header, canvas.fit(header, 560, 11, spacing=2), color="white", spacing=2)
    title = text["title_separator"].join(card.names)
    canvas.text(34, 65, title, canvas.fit(title, 570, 21, True, minimum=10), True, color="white")
    heading = text["field_heading"]
    canvas.text(35, 100, heading, canvas.fit(heading, 570, 10, spacing=1.2), spacing=1.2)
    canvas.line(((35, 108), (605, 108)))
    draw_field(canvas, card)
    draw_component_list(canvas, card, text)
    canvas.line(((35, 439), (605, 439)))
    footer = text["footer"]
    canvas.text(35, 456, footer, canvas.fit(footer, 493, 9, spacing=1), spacing=1)
    for i in range(9):
        x = 539 + i*7
        canvas.line(((x, 453), (x+6, 444)), 3)


# Чтобы добавить новый шаблон, создайте render_<имя>(canvas, card)
# со своими текстами и геометрией и зарегистрируйте его здесь.
TEMPLATES = {
    "classic": render_classic,
}


# =============================================================================
# ЗАПУСК
# =============================================================================

def filename(card, template):
    title = "_".join(card.names)
    # Безопасное имя на Windows/Linux, без перезаписи одноимённых рецептов.
    title = re.sub(r"[^\w-]+", "_", title, flags=re.UNICODE).strip("_")[:80] or "recipe"
    return f"{card.number:03d}_{title}_{template}"


def generate(args):
    if args.width < LOGICAL_WIDTH or args.width % 4:
        raise ValueError("Ширина изображения должна быть не меньше 640 и кратна 4 (пропорция 4:3).")
    cards = read_cards()
    fonts = find_fonts()
    # Сначала целиком генерируем во временную папку. Если рецепт или шаблон
    # не удалось нарисовать, существующие карточки не будут перезаписаны.
    with tempfile.TemporaryDirectory(prefix=".recipe_cards_", dir=ROOT) as temp:
        output = []
        for card in cards:
            try:
                canvas = Canvas(args.width, fonts, args.format)
                TEMPLATES[args.template](canvas, card)
                output.extend(canvas.save(Path(temp) / filename(card, args.template)))
            except (ValueError, KeyError, TypeError, IndexError, OSError) as exc:
                raise ValueError(f"Рецепт #{card.number} ({' '.join(card.names)}, "
                                 f"строка {card.line}): {exc}") from exc
        OUTPUT_DIR.mkdir(parents=True, exist_ok=True)
        for file in output:
            target = OUTPUT_DIR / file.name
            file.replace(target)
            print(f"Создано: {target.relative_to(ROOT)}")
    print(f"Готово: {len(cards)} карточек, {args.width}×{args.width*3//4}, шаблон {args.template}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--template", choices=TEMPLATES, default=DEFAULT_TEMPLATE,
                        help="шаблон оформления")
    parser.add_argument("--format", choices=("png", "svg", "both"), default=DEFAULT_FORMAT,
                        help="формат файлов (по умолчанию: png)")
    parser.add_argument("--width", type=int, default=IMAGE_WIDTH,
                        help="ширина изображения; высота рассчитывается автоматически")
    args = parser.parse_args()
    try:
        generate(args)
    except (OSError, ValueError, UnicodeError) as exc:
        print(f"Ошибка: {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

