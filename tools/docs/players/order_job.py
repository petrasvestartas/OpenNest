"""The job of the page "Nest in a given order": 26 different parts for a small pavilion, cut and put together in the order 1, 2, 3 ...

Large and small parts are mixed, as an order of assembly mixes them. Plain numbers only, so that tools/docs/derive_ghx.py can use it too.
"""

import math

SHEET = (1000, 570)  # mm
SHEETS, GAP = 5, 60  # sheets in stock, distance between them in Rhino
OFFSET = 2  # Offset of Geometry and of Sheets: 4 between parts, 4 to the edge
ITERATIONS, ROTATIONS, SEED = 10, 4, 30


def arc(cx, cy, r, a, b, n):
    return [
        (
            round(cx + r * math.cos(math.radians(a + (b - a) * i / n)), 3),
            round(cy + r * math.sin(math.radians(a + (b - a) * i / n)), 3),
        )
        for i in range(n + 1)
    ]


def box(w, h, x=0, y=0):
    return [(x, y), (x + w, y), (x + w, y + h), (x, y + h)]


PARTS = [  # outline, then holes
    [box(420, 170)],
    [[(0, 0), (330, 0), (330, 110), (120, 110), (120, 290), (0, 290)]],
    [[(0, 0), (300, 0), (150, 240)]],
    [[(0, 0), (360, 0), (290, 190), (70, 190)]],
    [box(340, 260), box(200, 130, 70, 65)],
    [arc(100, 100, 100, 0, 360, 48)[:-1]],
    [box(230, 160)],
    [[(0, 0), (380, 0), (380, 230), (270, 230), (270, 110), (110, 110), (110, 230), (0, 230)]],
    [[(80, 0), (240, 0), (320, 130), (240, 260), (80, 260), (0, 130)]],
    [[(0, 0), (300, 0), (380, 160), (80, 160)]],
    [[(0, 0), (260, 0), (0, 250)]],
    [[(0, 170), (0, 80), (130, 80), (130, 0), (230, 0), (230, 80), (360, 80), (360, 170)]],
    [box(210, 210)],
    [box(560, 130)],
    [arc(170, 0, 170, 0, 180, 40)],
    [[(0, 0), (220, 0), (220, 180), (110, 270), (0, 180)]],
    [arc(48, 48, 48, 0, 360, 36)[:-1]],
    [[(0, 60), (240, 60), (240, 0), (370, 110), (240, 220), (240, 160), (0, 160)]],
    [[(0, 0), (270, 0), (270, 210), (0, 90)]],
    [[(0, 0), (330, 0), (250, 150), (80, 150)]],
    [arc(0, 0, 260, 0, 90, 24) + arc(0, 0, 140, 90, 0, 18)],
    [box(380, 130)],
    [
        [
            (90, 0),
            (200, 0),
            (200, 90),
            (290, 90),
            (290, 200),
            (200, 200),
            (200, 290),
            (90, 290),
            (90, 200),
            (0, 200),
            (0, 90),
            (90, 90),
        ]
    ],
    [[(0, 0), (100, 0), (50, 95)]],
    [[(0, 0), (150, 0), (260, 110), (260, 260), (110, 260), (0, 150)]],
    [box(300, 200)],
]
