"""Verify the game assembler with an offline synthetic AGI entry."""
from pathlib import Path
import struct
import sys
import tempfile
from unittest.mock import patch

repo = Path(__file__).resolve().parents[2]
os_stage, games_repo = (Path(arg).resolve() for arg in sys.argv[1:])
sys.path[:0] = [str(games_repo), str(repo / 'tools/image/common')]
from distribution import stage
from q9build.module_format import ARM32_MODULE_SYNC, FORMAT_REVISION, seal
from verify_distribution import read_stage
import game_package
import wildbits
import zero


def program(name):
    image = bytearray(128)
    struct.pack_into('<HH4x4xI2xH', image, 0, ARM32_MODULE_SYNC, FORMAT_REVISION, 88, 0x101)
    image[88:88 + len(name)] = name.encode()
    return bytes(seal(image))


with tempfile.TemporaryDirectory() as folder:
    root = Path(folder)
    media = root / 'input/DD/GAMES'
    media.mkdir(parents=True)
    (media.parents[1] / 'stories.json').write_text('{}')
    (media.parents[1] / 'agi.json').write_text('["fixture"]')
    content = b'Q9AGI2\r\n' + bytes(88)
    (media / 'fixture.agi').write_bytes(content)
    games = {'CMDS/' + name: program(name) for name in game_package.GAME_COMMANDS}
    entries = dict(read_stage(os_stage))
    with patch.object(game_package, 'GAMES', media), patch.object(wildbits, 'source', return_value=b'display 1b 31\n'):
        for prefix in ('', 'ZERO/'):
            source = root / ('shared' if prefix else 'standard') / 'DD'
            stage(source, {prefix + p if p != 'q9zero.img' else p: data for p, data in entries.items()})
            result = root / ('shared-result' if prefix else 'standard-result') / 'DD'
            zero.assemble(source, games, result)
            disk = dict(read_stage(result))
            assert disk[prefix + 'GAMES/fixture.agi'] == content
            assert disk[prefix + 'CMDS/agi'] == games['CMDS/agi']
            assert b'fixture' in disk[prefix + 'SCRIPTS/games']
            assert disk[prefix + 'SCRIPTS/booberry'] == b'display 1b 31\r'
            assert disk[prefix + 'q9boot'] == entries['q9boot']
            assert disk['q9zero.img'] == entries['q9zero.img']
print('PASS Pi Zero OS and games assembly at the volume root and in ZERO/')
