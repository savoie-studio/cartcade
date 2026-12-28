#!/usr/bin/env python3
"""Finds box art for a folder of games and, when asked, downloads it.

    python3 tools/box_art.py <games folder>              what there is, and its size
    python3 tools/box_art.py <games folder> --download   the exact matches
    python3 tools/box_art.py <games folder> --near       the near ones, to look at

The pictures come from the libretro project's public collection. A picture goes
in a folder called boxart beside its game, under the game's name, where the
player finds it. A file that is already there is never replaced. Only a picture
with exactly the game's name, region and all, counts as a match. Near ones go in
boxart/_to_check_, which the player doesn't look in: move a right one up. To be
rid of a wrong picture for good, move it to a folder such as boxart/_wrong_: one
that is in a folder inside boxart isn't fetched again.

Without --download or --near, only the collection's lists are read. With them,
the site sees which pictures are asked for.
"""
import argparse
import html
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
from collections import defaultdict
from concurrent.futures import ThreadPoolExecutor

SITE = 'https://thumbnails.libretro.com'
SYSTEMS = {
    'nes': 'Nintendo - Nintendo Entertainment System',
    'fds': 'Nintendo - Family Computer Disk System',
    'gb': 'Nintendo - Game Boy',
    'gbc': 'Nintendo - Game Boy Color',
    'gba': 'Nintendo - Game Boy Advance',
    'sfc': 'Nintendo - Super Nintendo Entertainment System',
    'z64': 'Nintendo - Nintendo 64',
    'vb': 'Nintendo - Virtual Boy',
    'min': 'Nintendo - Pokemon Mini',
}
SAME_AS = {'cgb': 'gbc', 'smc': 'sfc', 'n64': 'z64', 'v64': 'z64', 'vboy': 'vb'}
ART = 'boxart'
CHECK = '_to_check_'
PICTURES = ('.png', '.jpg', '.jpeg', '.webp')
# The characters the collection writes as _ in its names.
AS_LINE = str.maketrans(dict.fromkeys('&*/:`<>?\\|"', '_'))
LARGEST = 8_000_000
REGIONS = {'USA', 'Europe', 'Japan', 'World', 'Asia', 'Australia'}


def get(url, limit):
    """The bytes at an address of the collection."""
    request = urllib.request.Request(url, headers={'User-Agent': 'box-art/1.0'})
    with urllib.request.urlopen(request, timeout=60) as answer:
        data = answer.read(limit + 1)
    if len(data) > limit:
        raise ValueError('larger than expected')
    return data


def folder_url(system):
    return f'{SITE}/{urllib.parse.quote(SYSTEMS[system])}/Named_Boxarts/'


def read_list(system):
    """The pictures there are for a system: name -> size in bytes."""
    page = get(folder_url(system), 50_000_000).decode('utf-8', 'replace')
    found = {}
    for link, size in re.findall(r'<a href="([^"]+\.png)">.*?</a>\s+\S+ \S+\s+(\d+)', page):
        found[urllib.parse.unquote(html.unescape(link))[:-4]] = int(size)
    if not found:
        raise ValueError('the list was empty')
    return found


def games_in(top):
    """The games under a folder: (folder, name without extension, system)."""
    for folder, below, files in os.walk(top):
        below[:] = sorted(d for d in below if not d.startswith(('.', '_')) and d.lower() != ART)
        for file in sorted(files):
            name, ext = os.path.splitext(file)
            system = SAME_AS.get(ext[1:].lower(), ext[1:].lower())
            if system in SYSTEMS and not file.startswith('.'):
                yield folder, name, system


def pictures_had(art):
    """The names of the pictures in a boxart folder and the folders inside it."""
    return {os.path.splitext(file)[0] for _, _, files in os.walk(art) for file in files
            if file.lower().endswith(PICTURES)}


def tags(name):
    """What is in a name's brackets, as a set of its parts."""
    inside = ','.join(re.findall(r'\(([^)]*)\)', name))
    return {tag.strip() for tag in re.split(r'[,+]', inside)}


def title(name):
    return re.sub(r'[^a-z0-9]', '', re.sub(r'\s*[(\[].*', '', name).lower())


def region(name):
    return tags(name) & REGIONS


def nearest(name, same_title):
    """The picture of the same title and region most like a name, or None."""
    fit = [n for n in same_title if region(n) & region(name) and '[' not in n]
    return max(fit, key=lambda n: (len(tags(n) & tags(name)), -len(tags(n) ^ tags(name))),
               default=None)


def get_picture(url):
    """A picture that is in the list. The site's cache can go on answering that
    it doesn't exist, from before it was added; another address goes past it."""
    try:
        return get(url, LARGEST)
    except urllib.error.HTTPError as error:
        if error.code != 404:
            raise
        return get(url + '?fresh=1', LARGEST)


def fetch(job):
    """Downloads one picture. Returns None, or what went wrong."""
    system, picture, target = job
    try:
        data = get_picture(folder_url(system) + urllib.parse.quote(picture + '.png'))
        if not data.startswith(b'\x89PNG\r\n\x1a\n') or b'IEND' not in data[-16:]:
            raise ValueError('not a whole PNG picture')
        part = target + '.part'
        with open(part, 'wb') as file:
            file.write(data)
        os.rename(part, target)
        return None
    except (OSError, ValueError) as error:
        return f'{os.path.basename(target)}: {error}'


def main():
    ask = argparse.ArgumentParser(description=__doc__,
                                  formatter_class=argparse.RawDescriptionHelpFormatter)
    ask.add_argument('folder')
    ask.add_argument('--download', action='store_true', help='download the exact matches')
    ask.add_argument('--near', action='store_true', help='download near matches, to look at')
    ask.add_argument('--only', help='one system, by its extension, such as sfc')
    options = ask.parse_args()
    games = [g for g in games_in(options.folder) if options.only in (None, g[2])]
    if not games:
        sys.exit('No games found there.')

    systems = sorted({system for _, _, system in games})
    with ThreadPoolExecutor(4) as pool:
        lists = dict(zip(systems, pool.map(read_list, systems)))

    exact, near = [], []
    print(f'{"":6}{"games":>7}{"have":>7}{"exact":>7}{"near":>7}{"none":>7}{"MB":>9}')
    total, missing = 0, []
    for system in systems:
        pictures, by_title = lists[system], defaultdict(list)
        had = {}
        spelled = {picture.lower(): picture for picture in pictures}
        for picture in pictures:
            by_title[title(picture)].append(picture)
        count, size = defaultdict(int), 0
        for folder, name, own in games:
            if own != system:
                continue
            count['games'] += 1
            wanted, art = name.translate(AS_LINE), os.path.join(folder, ART)
            if art not in had:
                had[art] = pictures_had(art)
            if name in had[art]:
                count['have'] += 1
            elif match := wanted if wanted in pictures else spelled.get(wanted.lower()):
                count['exact'] += 1
                size += pictures[match]
                exact.append((system, match, os.path.join(art, name + '.png')))
            elif like := nearest(wanted, by_title[title(name)]):
                count['near'] += 1
                near.append((system, like, os.path.join(art, CHECK, name + '.png')))
            else:
                count['none'] += 1
                missing.append(f'  {system}  {name}')
        total += size
        print(f'{system:6}' + ''.join(f'{count[c]:7}' for c in
                                      ('games', 'have', 'exact', 'near', 'none')) +
              f'{size / 1e6:9.1f}')
    print(f'Exact matches to download: {len(exact)}, {total / 1e6:.0f} MB')
    if near:
        print('\nNear matches (the game, then the picture):')
        for system, picture, target in near:
            print(f'  {system}  {os.path.basename(target)[:-4]}\n       {picture}')
    if missing:
        print('\nNo picture:\n' + '\n'.join(missing))

    jobs = (exact if options.download else []) + (near if options.near else [])
    jobs = [job for job in jobs if not os.path.exists(job[2])]
    if not jobs:
        return
    for place in {os.path.dirname(target) for _, _, target in jobs}:
        os.makedirs(place, exist_ok=True)
    print(f'\nDownloading {len(jobs)} pictures.')
    failed = []
    with ThreadPoolExecutor(4) as pool:
        for i, problem in enumerate(pool.map(fetch, jobs), 1):
            if problem:
                failed.append(problem)
            if i % 100 == 0 or i == len(jobs):
                print(f'  {i} of {len(jobs)}', flush=True)
    if failed:
        sys.exit(f'{len(failed)} failed (run it again to try those):\n' + '\n'.join(failed))


if __name__ == '__main__':
    main()
