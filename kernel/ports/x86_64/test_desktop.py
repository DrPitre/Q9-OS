"""Exercise the PC USB image through the QEMU xHCI and VBE devices."""
from pathlib import Path
import re
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import time

tools = Path(__file__).resolve().parents[3]/"tools/image"
sys.path.insert(0, str(tools/"x86"))
from test_usb import exchange
from q9_qmp import qmp, mouse_controls
from wallpaper import clear_stream, image_stream


def exercise(vm, folder, expected_size):
    assert b"Q9-OS/x86-64 0.2" in exchange(vm)
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(folder/"qmp"))
        with sock.makefile("rwb") as file:
            execute = qmp(file)

            def frame():
                path = folder/"screen.ppm"
                execute("screendump", filename=str(path))
                magic, size, limit, pixels = path.read_bytes().split(b"\n", 3)
                assert (magic, size, limit) == (b"P6", b"%d %d" % expected_size, b"255"), size
                return pixels

            def window(args, expected):
                data = exchange(vm, "window "+args)
                assert expected in data, data

            width, height = expected_size
            info = exchange(vm, "window /w1 display")
            assert b"Framebuffer %d x %d pixels" % (width, height) in info, info
            assert b"Text cell %d x %d pixels" % (width // 80, height // 24) in info, info
            mouse_x, mouse_y = (width // 80) * 40, (height // 24) * 12
            time.sleep(1)
            before = frame()
            assert any(before[:width*128*3])
            for key in ("e", "c", "h", "o", "spc", "u", "s", "b", "ret"):
                execute("send-key", keys=[dict(type="qcode", data=key)], **{"hold-time":60})
                time.sleep(.12)
            response = exchange(vm)
            assert b"echo usb" in response and b"\nusb\n" in response, response
            assert before[:width*200*3] != frame()[:width*200*3]
            window("/w1 mouse", b"Mouse %d,%d" % (mouse_x, mouse_y))
            move, button = mouse_controls(execute, window)
            before = frame()
            move(40, 20, b"Mouse %d,%d" % (mouse_x + 40, mouse_y + 20))
            assert before[(mouse_y-20)*width*3:(mouse_y+60)*width*3] != frame()[(mouse_y-20)*width*3:(mouse_y+60)*width*3]
            button(True)
            button(False)
            assert b"+" in exchange(vm, "q9sh <>>>/w2 &")
            def focus_shell(unit=1):
                execute("send-key", keys=[dict(type="qcode", data=key) for key in ("alt", f"f{unit}")],
                        **{"hold-time": 60})
                time.sleep(.15)

            window("/w2 88 12 32 14", b"q9$ ")
            focus_shell()
            window("/w2 title Editor", b"q9$ ")
            cw, ch = width // 128, height // 48
            off_y = (height - ch * 48) // 2
            title_row = off_y + 12 * ch + ch // 2
            header_pixel = (title_row * width + 119 * cw + cw//2) * 3
            focus_shell(2)
            active_frame = frame()
            assert active_frame[header_pixel:header_pixel+3] == bytes.fromhex("15584f")
            focus_shell()
            inactive_frame = frame()
            assert inactive_frame[header_pixel:header_pixel+3] == bytes.fromhex("2d3948")
            # The title uses the loaded console face with top and bottom breathing room.
            text_x = 95 * cw
            title_top = off_y + 12 * ch
            top_slice = (title_top + 1) * width * 3 + 3 * text_x
            assert active_frame[top_slice:top_slice+3*cw] == bytes.fromhex("15584f") * cw
            assert any(active_frame[(r*width+text_x)*3:(r*width+text_x+6*cw)*3] !=
                       bytes.fromhex("15584f") * (6*cw)
                       for r in range(title_top+ch//4, title_top+3*ch//4))
            focus_shell()
            window("/w2 size", b"30 x 12")
            right, bottom = 120 * cw, 26 * ch
            x, y = right - 4, bottom - 4
            # HID relative reports are signed bytes. Split larger movements.
            mx, my = mouse_x + 40, mouse_y + 20
            while (mx, my) != (x, y):
                dx, dy = max(-100, min(100, x - mx)), max(-100, min(100, y - my))
                mx += dx
                my += dy
                move(dx, dy, b"Mouse %d,%d" % (mx, my))
            before = frame()
            # COM1 input follows focus, while only the primary pane mirrors output.
            for event in (dict(type="btn", data=dict(button="left", down=True)),
                          dict(type="rel", data=dict(axis="x", value=3)),
                          dict(type="rel", data=dict(axis="y", value=5)),
                          dict(type="btn", data=dict(button="left", down=False))):
                execute("input-send-event", events=[event])
                time.sleep(.15)
            focus_shell()
            window("/w1 mouse", b"Mouse %d,%d buttons 0" % (x + 3, y + 5))
            window("/w2 size", b"30 x 12")
            after = frame()
            stripe = (off_y + bottom - 2*ch) * width * 3
            old_edge, new_edge = stripe + (right - 1) * 3, stripe + (right + 2) * 3
            assert before[old_edge:old_edge+3] != before[new_edge:new_edge+3]
            assert after[new_edge:new_edge+3] == before[old_edge:old_edge+3]
            assert after[old_edge:old_edge+3] != before[old_edge:old_edge+3]
            mx, my = x + 3, y + 5

            def point(px, py):
                nonlocal mx, my
                while (mx, my) != (px, py):
                    dx = max(-100, min(100, px - mx))
                    dy = max(-100, min(100, py - my))
                    execute("human-monitor-command", **{"command-line": f"mouse_move {dx} {dy}"})
                    time.sleep(.06)
                    mx, my = mx + dx, my + dy

            def left(pressed):
                execute("input-send-event", events=[
                    dict(type="btn", data=dict(button="left", down=pressed))])
                time.sleep(.07)

            def click(px, py):
                point(px, py)
                left(True)
                left(False)

            # The title controls stay aligned after a fractional-cell resize.
            title_y = 12 * ch + ch // 2
            frame_right = right + 3
            max_x = frame_right - 5 * cw + cw // 2
            point(max_x, title_y)
            left(True)
            point(frame_right - 6 * cw + cw // 2, title_y)
            left(False)
            focus_shell()
            window("/w2 size", b"30 x 12")

            click(max_x, title_y)
            focus_shell()
            window("/w2 size", b"126 x 46")
            focus_shell(2)
            click(123 * cw + cw // 2, ch // 2)
            focus_shell()
            window("/w2 size", b"30 x 12")
            restored = frame()
            assert restored[new_edge:new_edge+3] == after[new_edge:new_edge+3]

            # A small amount of jitter between two clicks is still a double-click.
            point(96*cw, title_y)
            left(True)
            left(False)
            click(96*cw+2, title_y+1)
            focus_shell()
            window("/w2 size", b"126 x 46")
            focus_shell(2)
            click(123*cw+cw//2, ch//2)
            focus_shell()

            click(frame_right-7*cw+cw//2, title_y)
            point(max_x, title_y)
            assert b"/w2" not in exchange(vm, "window /w1 mouse").split(b"buttons")[-1]
            click(17*cw, task_y)
            focus_shell()
            window("/w2 size", b"30 x 12")
            point(max_x, title_y)
            window("/w1 mouse", b"/w2")

            point(frame_right-3*cw+cw//2, title_y)
            sample = ((off_y + title_y) * width + mx - cw//2) * 3
            left(True)
            assert frame()[sample:sample+3] == bytes.fromhex("112d2a")
            left(False)
            focus_shell()
            exchange(vm, "wait", timeout=8)
            reply = exchange(vm, "window /w1 mouse")
            assert b"/w2" not in reply.split(b"buttons")[-1], reply
            print(f"PASS {width}×{height}: USB input, pixel resize, maximize and restore, "
                  "canceled click, double-click, minimize and close")


def desktop_disk(out, work, workflow, fileops, desktop_startup=False):
    sys.path[:0] = [str(tools.parent), str(tools.parent.parent / "packaging")]
    from release import fat
    from test_q9_volume import START, prepare

    root = out / "rootfs/Q9X64"
    files = {path.relative_to(root.parent).as_posix(): path.read_bytes()
             for path in root.rglob("*") if path.is_file()}
    left, right = bytes.fromhex("487daa"), bytes.fromhex("c98d62")
    files["Q9X64/FILES/wallpaper.gp"] = image_stream(4, 2, (left*2 + right*2)*2)
    files["Q9X64/FILES/clear.gp"] = clear_stream()
    if workflow:
        # A known first app stays open so the test can observe it in the process table.
        files["Q9X64/CMDS/00-shell"] = files["Q9X64/CMDS/q9sh"]
    if fileops:
        files["Q9X64/FILES/TXN/A.TXT"] = b"files-test bytes\r" * 640
        files["Q9X64/FILES/TXN/TARGET/KEEP.TXT"] = b"keep me\r"
    if desktop_startup or not (workflow or fileops):
        from io import BytesIO
        from PIL import Image
    if not (workflow or fileops):
        png = BytesIO()
        photo = Image.new("RGB", (4, 2), tuple(left))
        photo.paste(tuple(right), (2, 0, 4, 2))
        photo.save(png, "PNG")
        files["Q9X64/FILES/panels.png"] = png.getvalue()
        jpeg = BytesIO()
        Image.new("RGB", (2200, 100), (128, 128, 128)).save(jpeg, "JPEG")
        files["Q9X64/FILES/gray.jpg"] = jpeg.getvalue()
        files["Q9X64/FILES/broken.png"] = b"invalid wallpaper input"
    if desktop_startup:
        from procedures import procedure
        script = tools / "common/windows/wdesktop"
        files["Q9X64/SCRIPTS/wdesktop"] = procedure(script)
        files["Q9X64/startup"] += b"/dd/SCRIPTS/wdesktop\r"
        photo = BytesIO()
        Image.new("RGB", (8, 8), (128, 128, 128)).save(photo, "JPEG")
        files["Q9X64/IMAGES/bayou-night.jpg"] = photo.getvalue()
    image = fat(files, work)
    disk = work / "sata.img"
    prepare(disk)
    with image.open("rb") as src, disk.open("r+b") as dst:
        src.seek(int.from_bytes(src.read(512)[454:458], "little") * 512)
        dst.seek(START * 512)
        shutil.copyfileobj(src, dst)
    return disk, left, right


def exercise_wallpaper(vm, work, expected_size, left, right):
    assert b"Q9-OS/x86-64" in exchange(vm, timeout=40)
    width, height = expected_size
    cw, ch = width // 128, height // 48
    offset = (height - ch * 48) // 2
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(work / "qmp"))
        with sock.makefile("rwb") as file:
            execute = qmp(file)
            path = work / "wallpaper.ppm"

            def pixels():
                execute("screendump", filename=str(path))
                magic, size, limit, data = path.read_bytes().split(b"\n", 3)
                assert (magic, size, limit) == (b"P6", b"%d %d" % expected_size, b"255")
                def sample(x, y):
                    index = ((offset + y*ch + ch//2)*width + x*cw + cw//2)*3
                    return data[index:index+3]
                return sample

            def command(line):
                reply = exchange(vm, line, timeout=90)
                assert b"Error #" not in reply, reply

            command("window /w1 6 5 36 16")
            before = pixels()
            assert before(2, 2) == before(120, 2) == bytes.fromhex("101a24")
            command("merge /dd/FILES/wallpaper.gp >/term")
            applied = pixels()
            assert applied(2, 2) == left and applied(120, 2) == right
            assert applied(7, 5) == before(7, 5)  # live window stays above the image
            command("window /w1 70 8 28 13")
            moved = pixels()
            assert moved(7, 5) == left and moved(120, 2) == right
            assert moved(72, 8) != right
            command("merge /dd/FILES/clear.gp >/term")
            cleared = pixels()
            assert cleared(7, 5) == cleared(120, 2) == bytes.fromhex("101a24")
            print(f"PASS {width}×{height}: RGB wallpaper load, exposed pixels, and clear")
            command("wallpaper /dd/FILES/panels.png")
            applied = pixels()
            assert applied(2, 2) == left and applied(120, 2) == right
            result = exchange(vm, "wallpaper /dd/FILES/broken.png")
            assert b"expected a PNG or JPEG" in result, result
            retained = pixels()
            assert retained(2, 2) == left and retained(120, 2) == right
            command("wallpaper /dd/FILES/gray.jpg")
            gray = pixels()
            assert gray(2, 2) == gray(120, 2) == bytes([128] * 3)
            command("wallpaper --clear")
            cleared = pixels()
            assert cleared(2, 2) == cleared(120, 2) == bytes.fromhex("101a24")
            print(f"PASS {width}×{height}: native PNG and oversized JPEG wallpaper, invalid input, and clear")
            command("wallpaper --window /w1 /dd/FILES/gray.jpg")
            pane = pixels()
            assert pane(95, 17) == bytes([43] * 3)
            assert pane(2, 2) == bytes.fromhex("101a24")
            command("window /w1 6 5 28 13")
            moved = pixels()
            assert moved(29, 14) == bytes([43] * 3)
            assert moved(95, 17) == bytes.fromhex("101a24")
            command("wallpaper --window /w1 --clear")
            cleared = pixels()
            assert cleared(29, 14) != bytes([43] * 3)
            print(f"PASS {width}×{height}: per-window backdrop, moved pane, and clear")


def check_1680_font(vm, work, execute, columns, rows, slot, font_width):
    width, height = 1680, 1050
    cw, ch = width // columns, height // rows
    assert b"q9$ " in exchange(vm, f"window /w1 {columns}")
    info = exchange(vm, "window /w1 display")
    assert b"Framebuffer 1680 x 1050 pixels" in info and b"Text cell %d x %d pixels" % (cw, ch) in info, info
    assert b"WMWM" in exchange(vm, "echo WMWM")
    path = work / "native-font.ppm"
    execute("screendump", filename=str(path))
    magic, size, limit, pixels = path.read_bytes().split(b"\n", 3)
    assert (magic, size, limit) == (b"P6", b"1680 1050", b"255"), size

    asset = tools.parent.parent / "driver/video/winman/fonts/console.fnt"
    data = asset.read_bytes()
    stride = (font_width + 3) // 4
    size = 256 * stride * ch
    extended = size > 65535
    header = struct.pack(">5B2HI" if extended else ">5B3H",
                         27, 0x6e if extended else 0x2b, 200, slot, 0x85, font_width, ch, size)
    start = data.index(header) + len(header)
    coverage = []
    assert cw % font_width == 0
    copies = cw // font_width
    for y in range(ch):
        for code in b"WMWM":
            offset = start + (code * ch + y) * stride
            row = int.from_bytes(data[offset:offset + stride], "little")
            for x in range(font_width):
                coverage.extend([(row >> (2 * x)) & 3] * copies)
    assert set(coverage) == set(range(4))
    left = (width - columns * cw) // 2
    for cell in range(rows):
        top = (height - rows * ch) // 2 + cell * ch
        colors = [set() for _ in range(4)]
        for y in range(ch):
            for x in range(cw * 4):
                offset = ((top + y) * width + left + x) * 3
                colors[coverage[y * cw * 4 + x]].add(pixels[offset:offset + 3])
        if all(len(group) == 1 for group in colors) and len(set.union(*colors)) == 4:
            print(f"PASS 1680×1050: {columns} columns match the {font_width}×{ch} glyph pixels")
            return
    raise AssertionError(f"Native WMWM glyphs not found in the {columns}-column framebuffer")


def exercise_workflow(vm, work, expected_size):
    assert b"Q9-OS/x86-64" in exchange(vm, timeout=40)
    width, height = expected_size
    cw, ch = width // 128, height // 48
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(work / "qmp"))
        with sock.makefile("rwb") as stream:
            execute = qmp(stream)

            if expected_size == (1680, 1050):
                check_1680_font(vm, work, execute, 40, 24, 7, 21)
                check_1680_font(vm, work, execute, 128, 48, 8, 13)
                check_1680_font(vm, work, execute, 80, 24, 7, 21)

            def key(*codes):
                execute("send-key", keys=[dict(type="qcode", data=code) for code in codes],
                        **{"hold-time": 55})
                time.sleep(.17)

            def click(px, py):
                nonlocal mx, my
                while (mx, my) != (px, py):
                    dx = max(-95, min(95, px - mx))
                    dy = max(-95, min(95, py - my))
                    execute("human-monitor-command", **{"command-line": f"mouse_move {dx} {dy}"})
                    time.sleep(.08)
                    mx, my = mx + dx, my + dy
                for down in (True, False):
                    execute("input-send-event", events=[
                        dict(type="btn", data=dict(button="left", down=down))])
                    time.sleep(.08)

            def foreground(reap=False):
                click(3*cw, task_y)
                if reap:
                    exchange(vm, "wait", timeout=8)
                data = exchange(vm, "procs")
                while b"Module" not in data:
                    data += exchange(vm)
                return data

            task_y = 47 * ch + ch // 2
            time.sleep(.5)
            baseline = exchange(vm, "procs")
            assert b"Module" in baseline, baseline
            baseline_shells = baseline.count(b" q9sh")
            assert b"q9$ " in exchange(vm, "window /w1 6 5 70 22")
            coordinates = exchange(vm, "window /w1 mouse")
            match = re.search(rb"Mouse (\d+),(\d+)", coordinates)
            assert match, coordinates
            mx, my = map(int, match.groups())
            # Launch the browser by shortcut, then switch using the first two tabs.
            key("alt", "b")
            time.sleep(.65)
            result = foreground()
            assert result.count(b" fbrowse") == 1, result
            click(17*cw, task_y)
            key("q")
            result = foreground(reap=True)
            assert b" fbrowse" not in result, result

            vm.stdin.write(b"echo draft-kept")
            vm.stdin.flush()
            time.sleep(.2)
            key("alt", "b")
            time.sleep(.65)
            key("alt", "f1")
            vm.stdin.write(b"\r")
            vm.stdin.flush()
            assert b"\ndraft-kept\n" in exchange(vm)
            click(17*cw, task_y)
            key("q")
            result = foreground(reap=True)
            assert b" fbrowse" not in result, result

            key("alt", "a")
            time.sleep(.6)
            # In Apps, the first entry is the shell fixture. Enter runs it.
            key("ret")
            time.sleep(.6)
            result = foreground()
            assert b" fbrowse" in result and result.count(b" q9sh") == baseline_shells + 1, result
            click(17*cw, task_y)
            for letter in "exit":
                key(letter)
            key("ret")
            time.sleep(.3)
            key("ret")
            key("q")
            result = foreground(reap=True)
            assert b" fbrowse" not in result and result.count(b" q9sh") == baseline_shells, result
            print(f"PASS {width}×{height}: taskbar starts with window tabs, browser shortcuts, preserved shell draft, and app execution")


def exercise_desktop_startup(vm, work, dimensions):
    assert b"Q9-OS/x86-64" in exchange(vm, timeout=90)
    processes = exchange(vm, "procs")
    assert processes.count(b" q9sh") == 2, processes
    for name in ("/w1", "/w2"):
        info = exchange(vm, f"window {name} size")
        assert b"56 x 29" in info, info
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(work / "qmp"))
        with sock.makefile("rwb") as stream:
            image = work / "startup.ppm"
            qmp(stream)("screendump", filename=str(image))
            magic, size, limit, pixels = image.read_bytes().split(b"\n", 3)
    width, height = dimensions
    cw, ch = width // 128, height // 48
    assert (magic, size, limit) == (b"P6", b"%d %d" % dimensions, b"255"), size
    x, y = (width-128*cw)//2 + 2*cw, (height-48*ch)//2 + 2*ch
    offset = (y*width + x)*3
    assert pixels[offset:offset+3] == bytes([128] * 3)
    print(f"PASS {width}×{height}: startup opened two terminal panes and applied wallpaper")


def exercise_fileops(vm, work, expected_size):
    assert b"Q9-OS/x86-64" in exchange(vm, timeout=40)
    root = "/dd/FILES/TXN"
    with socket.socket(socket.AF_UNIX) as sock:
        sock.settimeout(5)
        sock.connect(str(work / "qmp"))
        with sock.makefile("rwb") as stream:
            execute = qmp(stream)

            def key(*codes):
                execute("send-key", keys=[dict(type="qcode", data=code) for code in codes],
                        **{"hold-time": 50})
                time.sleep(.14)

            def enter_name(name):
                key("ctrl", "u")
                for ch in name:
                    if ch == ".":
                        key("dot")
                    elif ch.isupper():
                        key("shift", ch.lower())
                    else:
                        key(ch)
                key("ret")
                time.sleep(.3)

            def shell(line, expected):
                key("alt", "f1")
                reply = exchange(vm, line)
                assert expected in reply and b"process fault at" not in reply, (line, reply)
                key("alt", "f2")
                return reply

            a, b, moved, renamed = (root + suffix for suffix in
                                     ("/A.TXT", "/B.TXT", "/TARGET/B.TXT", "/TARGET/C.TXT"))
            denied = exchange(vm, "fbrowse " + root)
            assert b"open a separate pane" in denied, denied
            start = exchange(vm, f"fbrowse {root} <>>>/w2 &")
            assert b"+" in start and b"process fault at" not in start, start
            time.sleep(.6)

            paths = shell("paths", b"/w2")
            match = re.search(rb"(?m)^\s*(\d+)\s+/w2\s", paths)
            assert match, paths
            shell("pd " + match[1].decode(), b"fbrowse")
            key("c")
            key("p")
            key("ret")  # A.TXT already exists.
            shell(f"cmp {a} {a}", b"files match")
            key("p")
            enter_name("B.TXT")
            shell(f"cmp {a} {b}", b"files match")

            key("down")
            key("m")
            key("down")
            key("ret")  # Enter TARGET.
            key("p")
            key("ret")
            time.sleep(.45)
            shell(f"cmp {a} {moved}", b"files match")
            listing = shell(f"dir {root}", b"A.TXT")
            assert b"B.TXT" not in listing, listing

            key("e")
            enter_name("C.TXT")
            shell(f"cmp {a} {renamed}", b"files match")
            listing = shell(f"dir {root}/TARGET", b"KEEP.TXT")
            assert b"B.TXT" not in listing, listing

            key("n")
            enter_name("NEW")
            shell(f"dir {root}/TARGET/NEW", b"Directory of")

            key("x")
            key("esc")
            shell(f"cmp {a} {renamed}", b"files match")
            key("x")
            key("y")
            listing = shell(f"dir {root}/TARGET", b"KEEP.TXT")
            assert b"C.TXT" not in listing and b"NEW" in listing, listing

            key("down")
            key("x")
            key("y")
            listing = shell(f"dir {root}/TARGET", b"KEEP.TXT")
            assert b"NEW" not in listing, listing
            key("backspace")  # Back to TXN; TARGET is still nonempty.
            key("down")
            key("x")
            key("y")
            shell(f"dir {root}/TARGET", b"KEEP.TXT")
            key("q")
            key("alt", "f1")
            done = exchange(vm, "wait", timeout=10)
            assert b"process fault at" not in done, done
            assert b" fbrowse" not in exchange(vm, "procs")
            print(f"PASS {expected_size[0]}×{expected_size[1]}: /w2 Files, exclusive copy, move, "
                  "rename, create folder, canceled delete, and file/empty-folder delete")


with tempfile.TemporaryDirectory() as directory:
    work = Path(directory)
    out = Path(sys.argv[1]).resolve()
    image = out/"q9-usb.img"
    disk_wallpaper = "--wallpaper" in sys.argv[2:]
    workflow = "--workflow" in sys.argv[2:]
    fileops = "--fileops" in sys.argv[2:]
    desktop_startup = "--desktop-startup" in sys.argv[2:]
    fallback = "--fallback" in sys.argv[2:]
    wsxga = "--1680" in sys.argv[2:]
    dimensions = (1680, 1050) if wsxga else (1024, 768) if fallback else (1920, 1080)
    if wsxga:
        from pack_usb import bootstrap
        code = bootstrap(work, high_ram=True, video_size=dimensions)
        image = work / "1680.img"
        image.write_bytes(code.ljust(16384, b"\0") + (out / "q9-usb.img").read_bytes()[16384:])
    adapter = "VGA,vgamem_mb=4" if fallback else "VGA"
    args = ["qemu-system-x86_64", "-cpu", "max", "-m", "8192", "-nodefaults",
            "-device", adapter, "-usb", "-drive", f"file={image},if=none,id=u,format=raw,snapshot=on",
            "-device", "usb-storage,drive=u,bootindex=1", "-device", "qemu-xhci,id=xhci",
            "-device", "usb-kbd,bus=xhci.0", "-device", "usb-mouse,bus=xhci.0",
            "-qmp", f"unix:{work}/qmp,server,nowait", "-display", "none",
            "-serial", "stdio", "-nic", "none", "-no-reboot"]
    if disk_wallpaper or workflow or fileops or desktop_startup:
        disk, left, right = desktop_disk(out, work, workflow, fileops, desktop_startup)
        args += ["-device", "ich9-ahci,id=sata",
                 "-drive", f"if=none,id=sata-root,format=raw,file={disk}",
                 "-device", "ide-hd,drive=sata-root,bus=sata.0"]
    with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            if desktop_startup:
                exercise_desktop_startup(proc, work, dimensions)
            elif fileops:
                exercise_fileops(proc, work, dimensions)
            elif workflow:
                exercise_workflow(proc, work, dimensions)
            elif disk_wallpaper:
                exercise_wallpaper(proc, work, dimensions, left, right)
            else:
                exercise(proc, work, dimensions)
        finally:
            proc.kill()
