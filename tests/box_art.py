"""box_art.py: checks tools/box_art.py against a made-up collection, offline.

Usage: python3 tests/box_art.py
"""
import contextlib
import io
import os
import sys
import tempfile
import urllib.error
import urllib.parse

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'tools'))
import box_art  # noqa: E402

PNG = b'\x89PNG\r\n\x1a\n' + bytes(20) + b'IEND\xaeB`\x82'
THERE = {'Hero _ Co (USA)': PNG, 'the Cat (USA)': PNG, 'Mine (USA)': PNG,
         'Twin (Japan)': PNG, 'Far (Japan)': PNG, 'Cut Off (USA)': PNG[:30],
         'Near (USA)': PNG, 'Near (USA) (Rev A)': PNG}
asked = []


def pretend(url, _limit):
    """Answers for the collection's site."""
    name = urllib.parse.unquote(url.rsplit('/', 1)[1])
    if not name:
        return ''.join(f'<a href="{urllib.parse.quote(n)}.png">x</a>  1-Jan-2026 10:00  {len(d)}\n'
                       for n, d in THERE.items()).encode()
    # One the site's cache wrongly says isn't there.
    if name == 'the Cat (USA).png':
        raise urllib.error.HTTPError(url, 404, 'Not Found', {}, None)
    name = name.replace('?fresh=1', '')
    asked.append(name[:-4])
    return THERE[name[:-4]]


def run(*arguments):
    sys.argv = ['box_art.py', *arguments]
    said = io.StringIO()
    problem = ''
    with contextlib.redirect_stdout(said):
        try:
            box_art.main()
        except SystemExit as end:
            problem = str(end)
    return said.getvalue(), problem


box_art.get = pretend
with tempfile.TemporaryDirectory() as top:
    art = os.path.join(top, 'nes', 'boxart')
    os.makedirs(art)
    for game in ('Hero & Co (USA)', 'The Cat (USA)', 'Mine (USA)', 'Twin (Japan) (En)',
                 'Far (Europe)', 'Cut Off (USA)', 'Near (USA) (Rev A) (Unl)'):
        open(os.path.join(top, 'nes', game + '.nes'), 'w').close()
    with open(os.path.join(art, 'Mine (USA).jpg'), 'w') as own:
        own.write('my own')

    text, _ = run(top)
    assert not asked and os.listdir(art) == ['Mine (USA).jpg'], 'only looking changed something'
    assert 'Exact matches to download: 3,' in text, text
    assert 'nes  Far (Europe)' in text.split('No picture:')[1], text

    _, problem = run(top, '--download')
    assert sorted(asked) == ['Cut Off (USA)', 'Hero _ Co (USA)', 'the Cat (USA)'], asked
    assert sorted(os.listdir(art)) == ['Hero & Co (USA).png', 'Mine (USA).jpg',
                                       'The Cat (USA).png'], os.listdir(art)
    assert problem.startswith('1 failed') and 'Cut Off' in problem, problem

    run(top, '--near')
    assert sorted(os.listdir(os.path.join(art, box_art.CHECK))) == [
        'Near (USA) (Rev A) (Unl).png', 'Twin (Japan) (En).png']
    assert asked[-2:] == ['Near (USA) (Rev A)', 'Twin (Japan)'] or \
        asked[-2:] == ['Twin (Japan)', 'Near (USA) (Rev A)'], asked

    # What was put aside stays aside.
    os.makedirs(os.path.join(art, '_wrong_'))
    cat = 'The Cat (USA).png'
    os.rename(os.path.join(art, cat), os.path.join(art, '_wrong_', cat))
    asked.clear()
    run(top, '--download', '--near')
    assert asked == ['Cut Off (USA)'], asked
print('box art tool: PASS')
