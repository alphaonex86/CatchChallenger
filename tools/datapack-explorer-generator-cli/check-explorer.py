#!/usr/bin/env python3
"""check-explorer.py <output dir> — check a generated datapack explorer.

- no JavaScript in any page: it is read over TOR/I2P, whose browsers have none
- the page of every city shows the city by day and by night
- the menu links every page it should, and no missing one
"""
import os
import re
import sys

from PIL import Image, ImageStat

JAVASCRIPT = re.compile(r"<script|javascript:|<[^>]*\son[a-z]+\s*=", re.IGNORECASE)
SCREENSHOT = re.compile(r'class="value mapscreenshot.*?<img src="([^"]+)"', re.DOTALL)
MENU = re.compile(r'id="back_menu">(.*?)</div>', re.DOTALL)
LINK = re.compile(r'href="([^"]+)"')


def check_menu(root, page, html):
    links = set()
    for menu in MENU.findall(html):
        for link in LINK.findall(menu):
            target = os.path.normpath(os.path.join(os.path.dirname(page), link))
            if target.startswith(root + os.sep):
                links.add(target)
    for target in sorted(links):
        if not os.path.isfile(target):
            return f"the menu links a missing page {target}"
    industries = os.path.join(root, "industries.html")
    if links and os.path.isfile(industries) and industries not in links:
        return "the menu has no link to the industries"
    return None


def brightness(path):
    with Image.open(path) as image:
        return image.size, sum(ImageStat.Stat(image.convert("RGB")).mean)


def check_city(page, html):
    images = [os.path.normpath(os.path.join(os.path.dirname(page), src)) for src in SCREENSHOT.findall(html)]
    if len(images) != 2:
        return f"{len(images)} view(s) of the city, a day and a night one expected"
    missing = [image for image in images if not os.path.isfile(image)]
    if missing:
        return f"missing image {missing[0]}"
    (day_size, day), (night_size, night) = brightness(images[0]), brightness(images[1])
    if day_size != night_size:
        return f"day {day_size} and night {night_size} are not the same view"
    if night >= day:
        return "the night is not darker than the day"
    return None


def check(root):
    root = os.path.abspath(root)
    problems, pages, cities = [], 0, 0
    for folder, _, files in os.walk(root):
        for name in sorted(files):
            if not name.endswith(".html"):
                continue
            page = os.path.join(folder, name)
            with open(page, encoding="utf-8", errors="replace") as f:
                html = f.read()
            pages += 1
            if JAVASCRIPT.search(html):
                problems.append(f"{page}: JavaScript")
            problem = check_menu(root, page, html)
            if problem:
                problems.append(f"{page}: {problem}")
            is_map_page = os.path.relpath(page, root).startswith("map" + os.sep)
            if is_map_page and 'class="map map_type_city"' in html:
                cities += 1
                problem = check_city(page, html)
                if problem:
                    problems.append(f"{page}: {problem}")
    if cities == 0:
        problems.append(f"{root}: no page of a city")
    return problems, pages, cities


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    problems, pages, cities = check(sys.argv[1])
    for problem in problems:
        print("ERROR " + problem)
    print(f"{pages} pages, {cities} cities, {len(problems)} problems")
    sys.exit(1 if problems else 0)


if __name__ == "__main__":
    main()
