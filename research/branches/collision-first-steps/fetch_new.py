"""The public outlines behind new_jobs.py, each from a fixed commit. Runs in the folder cloud/work."""
import os
import urllib.request

SOURCES = [
    ("fontanf/packingsolver", "837b4018f3f90af3064007b506d7ffc0ef23a907", "pub/ps", [
        "data/irregular/users/2024-07-01.json",
        "data/irregular/users/2024-07-15.json",
        "data/irregular/users/2024-08-25_1.json",
        "data/irregular/users/2024-08-25_4.json",
        "data/irregular/users/2024-09-11.json",
        "data/irregular/users/2025-01-12.json",
        "data/irregular/users/2026-02-05_2.json",
        "data/irregular/users/2026-04-08_sub_3.json",
        "data/irregular/users/2026-10-23.json",
        "data/irregular/opencutlist/knight_body.json",
    ]),
    ("JeroenGar/sparrow", "07f8bf53dc4d517f2b7c18a07047365e80a2c0d9", "pub/sp",
     [f"data/input/{n}.json" for n in ("blaz1", "fu", "jakobs1", "jakobs2")]),
    ("ESICUP/datasets", "154a8f006a8e72f65d734f2d1e36777f678f31f8", "pub/es",
     [f"2d_irregular/terashima2/{n}.txt" for n in ("TC013C12", "TF014C10", "TM016C10", "TS018C8")]),
]
for repository, commit, folder, files in SOURCES:
    os.makedirs(folder, exist_ok=True)
    for path in files:
        target = f"{folder}/{path.split('/')[-1]}"
        if not os.path.exists(target):
            data = urllib.request.urlopen(f"https://raw.githubusercontent.com/{repository}/{commit}/{path}", timeout=60).read()
            with open(target, "wb") as file:
                file.write(data)
