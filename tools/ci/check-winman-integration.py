"""Check desktop and pane backdrops across an indexed-canvas mode change."""
from pathlib import Path
import sys
import tempfile

from PIL import Image

repo = Path(__file__).resolve().parents[2]
build = Path(sys.argv[1]).resolve()
sys.path[:0] = [str(repo / path) for path in ('kernel/ports/arm32', 'packaging')]
from release import fat
from test_hid import boot, expect

root = build / 'rootfs/DD'
files = {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob('*') if p.is_file()}
with tempfile.TemporaryDirectory(prefix='q9-backdrops-', dir='/tmp') as folder:
    work = Path(folder)
    fat(files, work).rename(work / 'sd.img')
    with (work / 'sd.img').open('r+b') as card:
        card.truncate(4 << 30)
    (work / 'kernel.elf').symlink_to(build / 'kernel.elf')

    def check(process, qmp):
        started = expect(process, b'q9$ ', timeout=60)
        assert b'Q9-OS/Pi Zero 0.2' in started, started

        def send(line):
            process.stdin.write(line.encode() + b'\r')
            process.stdin.flush()
            result = expect(process, b'q9$ ', timeout=30)
            assert b'Error #' not in result and b'wallpaper:' not in result, result
            return result

        def pixels(label):
            path = work / (label + '.ppm')
            qmp('screendump', filename=str(path))
            with Image.open(path) as image:
                assert image.size == (1920, 1080), image.size
                return tuple(image.getpixel(point) for point in
                             ((480, 400), (1400, 400), (950, 400), (40, 600)))

        assert b'/w2 ' in send('devs')
        assert b'CE  01' in send('gplist').upper()
        desktop = pixels('desktop')
        assert desktop[:2] == ((0, 0, 0), (0, 0, 0)), desktop
        assert all(sum(pixel) > 40 for pixel in desktop[2:]), desktop
        send('wallpaper --window /w2 /dd/IMAGES/bayou-night.jpg')
        pane = pixels('pane')
        assert pane[0] == desktop[0] and pane[1] != desktop[1] and pane[2:] == desktop[2:], pane
        send('display 1b 71 03 >/w2')
        send('display 1b 71 00 >/w2')
        assert pixels('after-canvas') == pane
        send('wallpaper --window /w2 --clear')
        assert pixels('pane-cleared') == desktop
        send('wallpaper --clear')
        clear = pixels('desktop-cleared')
        assert clear[:2] == desktop[:2] and clear[2:] != desktop[2:], clear

    boot(work, check)
print('PASS QEMU Pi Zero desktop and pane backdrops across the indexed-canvas mode change')
