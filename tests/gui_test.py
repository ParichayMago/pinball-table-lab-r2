#!/usr/bin/env python3
"""End-to-end check of the window: place the ball, drag a bumper, aim, launch,
compare a shot with the one before it, save a shot to keep its path beside
later ones, replay the saved shot on a changed table, and put back the bumper
that changed it.

Starts the built app on a private Xvfb display, works it with real pointer and
key events through xdotool, and reads what happened from the app's --trace
output. What is on screen is read straight from Xvfb's framebuffer file, so no
screenshot tool is needed. Screenshots of each stage are left in build/ for a
look afterwards.
"""

import math
import os
import queue
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP = os.path.join(ROOT, "build", "pinball-lab")
FIXTURE = os.path.join(ROOT, "fixtures", "table.json")
SHOTS = os.path.join(ROOT, "build")

RUN_LIMIT = 120  # seconds for the whole run, enforced with SIGALRM
PIXEL = 1.5  # mm: a pointer position is only good to about a pixel

# Mirrors the handle geometry in src/main.c.
BALL_RADIUS = 8.0
BUMPER_RADIUS = 22.0
MARK_RADIUS = 9.0  # px
SAVED_MARK_RADIUS = 11.5  # px
PARTING_SIZE = 18.0  # px
PARTING_RING_GAP = 4.5  # mm
AIM_GAP = 8.0
AIM_SCALE = 0.05


class Failure(Exception):
    pass


class Lab:
    def __init__(self):
        self.procs = []
        self.lines = queue.Queue()
        self.log = []
        self.env = dict(os.environ)
        self.scale = self.x0 = self.y0 = None
        self.buttons = {}
        self.fbdir = None

    def start(self):
        # -fbdir keeps the screen's pixels in a file this test can read.
        self.fbdir = tempfile.mkdtemp(prefix="pinball-lab-fb-")
        xvfb = subprocess.Popen(
            ["Xvfb", "-displayfd", "1", "-screen", "0", "1280x900x24", "-nolisten", "tcp",
             "-fbdir", self.fbdir],
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            text=True,
        )
        self.procs.append(xvfb)
        number = xvfb.stdout.readline().strip()
        if not number:
            raise Failure("Xvfb did not start")
        self.env["DISPLAY"] = ":" + number
        # Software rendering and no accessibility bus keep the run self-contained.
        self.env.update(GDK_BACKEND="x11", NO_AT_BRIDGE="1", GTK_CSD="0")

        app = subprocess.Popen(
            [APP, "--trace", FIXTURE],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            env=self.env,
            cwd=ROOT,
        )
        self.procs.append(app)
        self.app = app
        threading.Thread(target=self._pump, args=(app.stdout,), daemon=True).start()

        view = self.expect(r"view scale=(\S+) x=(\S+) y=(\S+)", 20)
        self.scale, self.x0, self.y0 = (float(g) for g in view.groups())
        for name in ("save", "replay", "forget", "restore"):
            at = self.expect(r"button %s x=(\d+) y=(\d+)" % name)
            self.buttons[name] = (int(at.group(1)), int(at.group(2)))

    def _pump(self, stream):
        for line in stream:
            self.lines.put(line.rstrip("\n"))

    def stop(self):
        for proc in reversed(self.procs):
            proc.terminate()
        for proc in self.procs:
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
        if self.fbdir:
            shutil.rmtree(self.fbdir, ignore_errors=True)

    def expect(self, pattern, timeout=5.0):
        """Next trace line matching pattern; other lines are skipped."""
        deadline = time.monotonic() + timeout
        while True:
            remaining = deadline - time.monotonic()
            try:
                line = self.lines.get(timeout=max(remaining, 0.01))
            except queue.Empty:
                line = None
            if line is not None:
                self.log.append(line)
                match = re.fullmatch(pattern, line)
                if match:
                    return match
            if self.app.poll() is not None and self.lines.empty():
                raise Failure("the app exited: " + self.app.stderr.read().strip())
            if time.monotonic() >= deadline:
                raise Failure("no trace line matching %r within %.0f s" % (pattern, timeout))

    def xdo(self, *args):
        subprocess.run(["xdotool", *map(str, args)], env=self.env, check=True, timeout=10)

    def move(self, x, y):
        """Pointer to a table position in mm."""
        self.xdo("mousemove", round(self.x0 + x * self.scale), round(self.y0 + y * self.scale))
        time.sleep(0.02)

    def drag(self, start, end, steps=10):
        self.move(*start)
        self.xdo("mousedown", 1)
        for i in range(1, steps + 1):
            k = i / steps
            self.move(start[0] + (end[0] - start[0]) * k, start[1] + (end[1] - start[1]) * k)
        self.xdo("mouseup", 1)

    def drain(self):
        """Moves every trace line printed so far into the log."""
        time.sleep(0.2)
        while True:
            try:
                self.log.append(self.lines.get_nowait())
            except queue.Empty:
                return

    def click(self, name):
        """Presses one of the panel's buttons with the mouse."""
        if name == "putback":
            # This one comes and goes, and moves with the text above it.
            self.drain()
            traced = [re.fullmatch(r"button putback x=(\d+) y=(\d+)", line) for line in self.log]
            traced = [at for at in traced if at]
            if not traced:
                raise Failure("the button that puts the ringed bumper back never appeared")
            self.buttons[name] = (int(traced[-1].group(1)), int(traced[-1].group(2)))
        self.xdo("mousemove", *self.buttons[name])
        time.sleep(0.05)
        self.xdo("click", 1)

    def to_screen(self, x, y):
        return round(self.x0 + x * self.scale), round(self.y0 + y * self.scale)

    def screen(self):
        """The display as it is now, once pending redraws have landed."""
        time.sleep(0.15)
        return Screen(os.path.join(self.fbdir, "Xvfb_screen0"))

    def screenshot(self, name):
        self.screen().save_png(os.path.join(SHOTS, "gui-test-%s.png" % name))

    def pixels_around(self, x, y, reach):
        """Screen colours near a table position: {(dx, dy) px: (r, g, b)}."""
        screen = self.screen()
        left = round(self.x0 + x * self.scale)
        top = round(self.y0 + y * self.scale)
        return {
            (dx, dy): screen.rgb(left + dx, top + dy)
            for dy in range(-reach, reach + 1)
            for dx in range(-reach, reach + 1)
        }


class Screen:
    """A snapshot of Xvfb's framebuffer file, which is an XWD image."""

    def __init__(self, path):
        with open(path, "rb") as f:
            data = f.read()
        # 25 header words; version 7 tells which byte order they are in.
        for order in (">", "<"):
            header = struct.unpack(order + "25I", data[:100])
            if header[1] == 7:
                break
        else:
            raise Failure("%s is not an XWD framebuffer" % path)
        self.width, self.height = header[4], header[5]
        lsb_first, bits, self.stride = header[7] == 0, header[11], header[12]
        masks = header[14:17]
        self.start = len(data) - self.stride * self.height
        if bits != 32 or masks != (0xFF0000, 0xFF00, 0xFF) or self.start < header[0]:
            raise Failure("%s: unsupported framebuffer layout" % path)
        self.data = data
        # Byte offsets of red, green and blue within a pixel.
        self.channels = (2, 1, 0) if lsb_first else (1, 2, 3)

    def rgb(self, x, y):
        if not (0 <= x < self.width and 0 <= y < self.height):
            raise Failure("pixel (%d, %d) is off the screen" % (x, y))
        at = self.start + y * self.stride + x * 4
        return tuple(self.data[at + c] for c in self.channels)

    def save_png(self, path):
        rows = []
        for y in range(self.height):
            line = self.data[self.start + y * self.stride :][: self.width * 4]
            rgb = bytearray(self.width * 3)
            for i, c in enumerate(self.channels):
                rgb[i::3] = line[c::4]
            rows.append(b"\x00" + bytes(rgb))

        def chunk(kind, body):
            return (struct.pack(">I", len(body)) + kind + body
                    + struct.pack(">I", zlib.crc32(kind + body)))

        with open(path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n")
            f.write(chunk(b"IHDR", struct.pack(">IIBBBBB", self.width, self.height, 8, 2, 0, 0, 0)))
            f.write(chunk(b"IDAT", zlib.compress(b"".join(rows), 6)))
            f.write(chunk(b"IEND", b""))


def near(match, expected, tolerance=PIXEL):
    """Checks the match's leading groups, as numbers, against expected."""
    got = [float(g) for g, _ in zip(match.groups(), expected)]
    if any(abs(g - e) > tolerance for g, e in zip(got, expected)):
        raise Failure("%r: expected about %s" % (match.group(0), expected))


def handle(ball, angle_deg, speed):
    reach = BALL_RADIUS + AIM_GAP + speed * AIM_SCALE
    a = math.radians(angle_deg)
    return ball[0] + math.sin(a) * reach, ball[1] - math.cos(a) * reach


def move_ball_keeping_shot(lab, start, end, shot, grip=(0, 0)):
    """Drags the ball from start to end, holding it grip mm off its centre.

    Fails if the drag changed the aim instead of, or as well as, the position.
    Returns where the ball ended up."""
    lab.drag((start[0] + grip[0], start[1] + grip[1]), (end[0] + grip[0], end[1] + grip[1]))
    moved = lab.expect(r"(ball|aim) .*")
    if moved.group(1) != "ball":
        raise Failure("dragging the ball changed the shot from %s: %s" % (shot, moved.group(0)))
    near(re.fullmatch(r"ball x=(\S+) y=(\S+)", moved.group(0)), end)
    return end


def is_handle_orange(rgb):
    return rgb[0] > 200 and 130 < rgb[1] < 220 and rgb[2] < 110


def is_preview_yellow(rgb):
    """The preview marks' outline and number, including softened edge pixels."""
    return rgb[0] > 150 and rgb[1] > 120 and rgb[2] < 150 and rgb[0] - rgb[2] > 70


def is_latest_blue(rgb):
    return rgb[0] < 130 and rgb[1] > 160 and rgb[2] > 200


def is_before_violet(rgb):
    return rgb[0] > 170 and 110 < rgb[1] < 175 and rgb[2] > 220


def is_saved_green(rgb):
    return rgb[0] < 170 and rgb[1] > 190 and rgb[2] < 160


def is_saved_ball(rgb):
    """The saved shot's see-through ball over the felt."""
    return (50 < rgb[0] < 85 and 110 < rgb[1] < 155 and 70 < rgb[2] < 120
            and rgb[1] > rgb[0] + 40 and rgb[1] > rgb[2] + 15)


def mark_colour(screen, lab, at, radius, colour):
    """Share of a hit mark's face, at table position `at`, that is `colour`."""
    cx, cy = lab.to_screen(*at)
    reach = int(radius) - 3
    face = [
        screen.rgb(cx + dx, cy + dy)
        for dy in range(-reach, reach + 1)
        for dx in range(-reach, reach + 1)
        if math.hypot(dx, dy) <= reach
    ]
    return sum(colour(rgb) for rgb in face) / len(face)


def read_tags(lab):
    """The name tags on the shot lines once the ball is back: {name: (x, y, w, h)}
    in screen pixels. Fails unless each is drawn whole, in its line's colour,
    and clear of the others."""
    listed = lab.expect(r"tags (.*)").group(1)
    tags = {}
    if listed != "none":
        for item in listed.split():
            name, box = item.split("=")
            tags[name] = tuple(int(n) for n in box.split(","))
    lab.move(20, 300)
    screen = lab.screen()
    colours = {"Saved": is_saved_green, "Latest": is_latest_blue, "Replay": is_latest_blue,
               "Before": is_before_violet}
    for name, (x, y, w, h) in tags.items():
        colour = colours[name]
        inside = [screen.rgb(px, py) for py in range(y + 2, y + h - 2)
                  for px in range(x + 2, x + w - 2)]
        if sum(colour(rgb) for rgb in inside) < 0.4 * len(inside):
            raise Failure("the %s tag is not drawn in its line's colour" % name)
        for px in (x + 3, x + w - 4):
            if not colour(screen.rgb(px, y + h // 2)):
                raise Failure("the %s tag is cut off" % name)
    boxes = list(tags.items())
    for i, (name, (x, y, w, h)) in enumerate(boxes):
        for other, (ox, oy, ow, oh) in boxes[i + 1:]:
            if x < ox + ow and ox < x + w and y < oy + oh and oy < y + h:
                raise Failure("the %s and %s tags overlap" % (name, other))
    return tags


def old_bumper_ring(lab, centre, away_from):
    """Share of the far side of a bumper-sized circle at `centre`, the side
    facing away from `away_from`, that is drawn in the saved shot's green."""
    screen = lab.screen()
    facing = math.atan2(centre[1] - away_from[1], centre[0] - away_from[0])
    found = total = 0
    for degrees in range(-45, 46, 2):
        angle = facing + math.radians(degrees)
        px, py = lab.to_screen(centre[0] + (BUMPER_RADIUS - 0.6) * math.cos(angle),
                               centre[1] + (BUMPER_RADIUS - 0.6) * math.sin(angle))
        near_by = [screen.rgb(px + dx, py + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]
        found += any(rgb[1] > 150 and rgb[1] > rgb[0] + 50 and rgb[1] > rgb[2] + 40
                     for rgb in near_by)
        total += 1
    return found / total


def white_share(screen, spots):
    """Share of the screen positions that have a white pixel on or beside them."""
    found = 0
    for x, y in spots:
        near_by = [screen.rgb(round(x) + dx, round(y) + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)]
        found += any(min(rgb) > 215 for rgb in near_by)
    return found / len(spots)


def diamond_share(screen, lab, at):
    """How much of the parting diamond's outline is drawn around a table spot."""
    cx, cy = lab.to_screen(*at)
    corners = [(0, -1), (1, 0), (0, 1), (-1, 0), (0, -1)]
    spots = [
        (cx + PARTING_SIZE * (a[0] + (b[0] - a[0]) * k / 10), cy + PARTING_SIZE * (a[1] + (b[1] - a[1]) * k / 10))
        for a, b in zip(corners, corners[1:])
        for k in range(1, 10)
    ]
    return white_share(screen, spots)


def ring_share(screen, lab, bumper):
    """How much of the parting ring is drawn around a bumper's centre."""
    cx, cy = lab.to_screen(*bumper)
    reach = (BUMPER_RADIUS + PARTING_RING_GAP) * lab.scale
    spots = [(cx + reach * math.cos(math.radians(d)), cy + reach * math.sin(math.radians(d)))
             for d in range(0, 360, 10)]
    return white_share(screen, spots)


def traced_parting(lab, since):
    """What the replay launched at log position `since` traced about leaving
    the saved line: None if it stayed on it, else (x, y, bumper, struck)."""
    for line in lab.log[since:]:
        if line == "parting none":
            return None
        found = re.fullmatch(r"parting t=\S+ x=(\S+) y=(\S+) bumper=(-?\d+) struck=(\S+)", line)
        if found:
            return (float(found.group(1)), float(found.group(2)), int(found.group(3)),
                    found.group(4))
    raise Failure("the replay traced nothing about leaving the saved line")


def shows_saved_ball(screen, lab):
    """Whether the saved shot's ball is somewhere on the table: a solid patch
    of its colour, which the thin edges of lines and marks cannot make."""
    left, top = lab.to_screen(0, 0)
    right, bottom = lab.to_screen(360, 600)
    patch = 5
    for y in range(top, bottom - patch, 2):
        for x in range(left, right - patch, 2):
            if is_saved_ball(screen.rgb(x, y)) and all(
                is_saved_ball(screen.rgb(x + dx, y + dy))
                for dy in range(patch)
                for dx in range(patch)
            ):
                return True
    return False


def check_mark_covers_handle(lab, mark, handle_at):
    """mark and handle_at are table positions that must nearly coincide."""
    apart = math.hypot(mark[0] - handle_at[0], mark[1] - handle_at[1]) * lab.scale
    if apart > 4:
        raise Failure("test setup: the handle is %.1f px from the hit mark" % apart)
    # The framebuffer shows the pointer too: park it well clear of the mark.
    lab.move(20 if mark[0] > 180 else 340, 580)
    pixels = lab.pixels_around(mark[0], mark[1], 16)
    face = [rgb for (dx, dy), rgb in pixels.items() if math.hypot(dx, dy) <= MARK_RADIUS - 3]
    ring = [
        rgb
        for (dx, dy), rgb in pixels.items()
        if MARK_RADIUS + 1 <= math.hypot(dx, dy) <= MARK_RADIUS + 4
    ]
    if any(is_handle_orange(rgb) for rgb in face):
        raise Failure("the aim handle is drawn over a hit number")
    if sum(is_latest_blue(rgb) for rgb in face) < len(face) // 3:
        raise Failure("the hit mark under the aim handle is not showing")
    if sum(is_handle_orange(rgb) for rgb in ring) < 25:
        raise Failure("no ring marks the aim handle under the hit mark")


def preview_hits(lab, bumpers):
    """Reads the preview traced after an edit: [(bumper, x, y)] in hit order.

    Fails unless the marks are numbered 1, 2, 3... and each sits against its
    bumper where that bumper is now.
    """
    head = lab.expect(r"preview hits=\d+ marks=(\d+) \S+ t=\S+")
    hits = []
    for order in range(1, int(head.group(1)) + 1):
        hit = lab.expect(r"preview-hit number=(\d+) bumper=(\d+) x=(\S+) y=(\S+)")
        index, x, y = int(hit.group(2)), float(hit.group(3)), float(hit.group(4))
        if int(hit.group(1)) != order:
            raise Failure("preview hit %d is numbered %s" % (order, hit.group(1)))
        reach = math.hypot(x - bumpers[index][0], y - bumpers[index][1])
        if abs(reach - (BUMPER_RADIUS + BALL_RADIUS)) > 0.05:
            raise Failure("preview mark %d is %.2f mm from its bumper's centre" % (order, reach))
        hits.append((index, x, y))
    return hits


def lines(lab, timeout=5.0):
    """What was last drawn: point counts of the latest and the earlier shot
    line, then how many numbered hit marks each carries."""
    match = lab.expect(r"lines latest=(\d+) before=(\d+) marks=(\d+),(\d+)", timeout)
    return tuple(int(g) for g in match.groups())


def play_out(lab, bumpers, launched=None):
    """Waits for the shot in play to end, checking its hit marks as they come.

    bumpers maps index to current centre. launched is how long the trace log
    was when the shot left, if lines have been read from it since. Returns the
    lines then on the table.
    """
    if launched is None:
        launched = len(lab.log)
    try:
        end = lab.expect(r"end drained t=(\S+) hits=(\d+)", 12)
    except Failure:
        lab.xdo("key", "r")
        end = lab.expect(r"end stopped t=(\S+) hits=(\d+)")
    lab.shot_time = float(end.group(1))
    hits = [
        re.fullmatch(r"hit number=(\d+) bumper=(\d+) x=(\S+) y=(\S+) t=\S+", line)
        for line in lab.log[launched:]
        if line.startswith("hit ")
    ]
    if None in hits or len(hits) != int(end.group(2)):
        raise Failure("%s, but the hits traced were %d" % (end.group(0), len(hits)))
    lab.hit_points = [(float(hit.group(3)), float(hit.group(4))) for hit in hits]
    for order, hit in enumerate(hits, start=1):
        if int(hit.group(1)) != order:
            raise Failure("hit %d of the shot is numbered %s" % (order, hit.group(1)))
        cx, cy = bumpers[int(hit.group(2))]
        reach = math.hypot(float(hit.group(3)) - cx, float(hit.group(4)) - cy)
        if abs(reach - (BUMPER_RADIUS + BALL_RADIUS)) > PIXEL:
            raise Failure("mark %d is %.1f mm from its bumper's centre" % (order, reach))
    drawn = lines(lab)
    if drawn[2] != len(hits):
        raise Failure("%d hits but %d marks on the latest line" % (len(hits), drawn[2]))
    return drawn


def run(lab):
    lab.start()
    lab.move(180, 420)  # empty felt: puts the pointer, and so the keyboard, in the window
    lab.screenshot("0-start")

    # The stock shot strikes several bumpers: each hit is numbered in order and
    # marked beside the bumper it struck.
    bumpers = {0: (116.0, 165.0), 1: (208.0, 175.0), 2: (160.0, 245.0)}
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    stock_marks = play_out(lab, bumpers)[2]
    if stock_marks < 2:
        raise Failure("the stock shot should strike bumpers twice or more, got %d" % stock_marks)
    lab.screenshot("1-stock-shot")
    lab.xdo("key", "r")
    lines(lab)

    def bumper_moved(index, expected, **how):
        moved = lab.expect(r"bumper index=%d x=(\S+) y=(\S+)" % index)
        near(moved, expected, **how)
        bumpers[index] = (float(moved.group(1)), float(moved.group(2)))

    # Nudge the bumper the preview strikes first. It moves, and the preview's
    # numbered hits follow it: mark 1 is redrawn beside the bumper's new place.
    old = bumpers[1]
    lab.drag(old, (old[0] - 6, old[1] + 4))
    bumper_moved(1, (old[0] - 6, old[1] + 4))
    followed = preview_hits(lab, bumpers)
    if not followed or followed[0][0] != 1:
        raise Failure("the preview no longer strikes the nudged bumper first")
    mark = followed[0][1:]
    stale = math.hypot(mark[0] - old[0], mark[1] - old[1]) - (BUMPER_RADIUS + BALL_RADIUS)
    if abs(stale) < 1:
        raise Failure("hit mark 1 stayed where the bumper used to be")
    lab.move(20, 580)
    drawn = [
        rgb
        for (dx, dy), rgb in lab.pixels_around(mark[0], mark[1], 12).items()
        if math.hypot(dx, dy) <= MARK_RADIUS + 1.5
    ]
    if sum(is_preview_yellow(rgb) for rgb in drawn) < 30:
        raise Failure("no preview hit mark is drawn beside the nudged bumper")
    lab.screenshot("1-bumper-nudged")

    # Drag a bumper to an open spot.
    lab.drag((160, 245), (250, 330))
    bumper_moved(2, (250, 330))

    # A bumper pulled past the top wall stops against it (radius 22).
    lab.drag((116, 165), (116, -40))
    bumper_moved(0, (116, 22))

    # A bumper pushed into another one stops short of overlapping it.
    lab.drag((116, 22), (bumpers[1][0] - 3, bumpers[1][1] - 3))
    bumper_moved(0, bumpers[1], tolerance=60)
    gap = math.hypot(bumpers[0][0] - bumpers[1][0], bumpers[0][1] - bumpers[1][1])
    if gap < 44:
        raise Failure("bumpers overlap: centres %.1f mm apart" % gap)

    # Place the ball.
    ball = (300, 470)
    lab.drag((325, 540), ball)
    near(lab.expect(r"ball x=(\S+) y=(\S+)"), ball)

    # Aim: the handle follows the ball, and dragging it sets angle and speed.
    # This aims straight at the bumper parked at (250, 330).
    lab.drag(handle(ball, -17.5, 1100), handle(ball, -20, 1500))
    aim = lab.expect(r"aim (angle=\S+ speed=\S+)")
    near(re.fullmatch(r"angle=(\S+) speed=(\S+)", aim.group(1)), (-20, 1500), tolerance=30)

    # Moving the ball afterwards, here along the line of the shot, keeps that
    # angle and speed for the new spot.
    ball = move_ball_keeping_shot(lab, ball, (290, 442), aim.group(1))
    lab.screenshot("2-edited")

    # Launch with the keyboard and let the shot play out.
    lab.move(180, 420)
    lab.xdo("key", "space")
    launched = lab.expect(r"launch x=(\S+) y=(\S+) (angle=\S+ speed=\S+)")
    near(launched, ball)
    if launched.group(3) != aim.group(1):
        raise Failure("launched with %s after aiming %s" % (launched.group(3), aim.group(1)))
    time.sleep(0.4)
    lab.screenshot("3-in-play")
    first, none, first_marks, _ = play_out(lab, bumpers)
    if first < 2 or none != 0:
        raise Failure("after one shot: latest line %d points, earlier line %d" % (first, none))
    if first_marks < 1:
        raise Failure("the shot aimed at a bumper left no hit mark")
    lab.screenshot("4-after-shot")

    # The aim handle has ended up on top of that shot's hit mark. The number is
    # drawn over the handle, with a ring in the handle's colour around it.
    aimed = re.fullmatch(r"angle=(\S+) speed=(\S+)", aim.group(1))
    check_mark_covers_handle(
        lab, lab.hit_points[0], handle(ball, float(aimed.group(1)), float(aimed.group(2)))
    )

    # Flippers answer to key down and key up.
    lab.xdo("keydown", "Left")
    lab.expect(r"flipper left up")
    time.sleep(0.2)
    lab.screenshot("5-flipper")
    lab.xdo("keyup", "Left")
    lab.expect(r"flipper left down")
    lab.xdo("key", "slash")
    lab.expect(r"flipper right up")
    lab.expect(r"flipper right down")

    # Typing an exact angle works, and Space still launches from the entry.
    lab.xdo("key", "Tab")
    lab.xdo("key", "ctrl+a")
    lab.xdo("key", "minus", "4", "5")
    lab.xdo("key", "Return")
    typed = lab.expect(r"aim angle=(\S+) speed=(\S+)")
    near(typed, (-45,), tolerance=0)

    # R stops a shot and puts the ball back; the ball cannot be dragged mid-shot.
    lab.xdo("key", "space")
    near(lab.expect(r"launch x=\S+ y=\S+ angle=(\S+) speed=\S+"), (-45,), tolerance=0)
    lab.drag(ball, (100, 400), steps=3)
    lab.xdo("key", "r")
    stopped = lab.expect(r"(ball|end stopped) .*")
    if stopped.group(1) == "ball":
        raise Failure("the ball start moved while a shot was in play")

    # The first shot's line is still on the table, behind the second one, even
    # though the aim was changed and another shot launched since.
    second, kept, second_marks, kept_marks = lines(lab)
    if second < 2 or kept != first:
        raise Failure("first shot's line: %d points, expected %d" % (kept, first))
    if kept_marks != first_marks:
        raise Failure("first shot's line kept %d of its %d marks" % (kept_marks, first_marks))

    # Moving a bumper leaves both lines up to compare with the new preview...
    lab.drag((250, 330), (150, 400))
    bumper_moved(2, (150, 400))
    lab.screenshot("6-compare")

    # ...and the next shot keeps the latest one and drops the oldest.
    lab.move(180, 300)
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    third, kept, _, kept_marks = play_out(lab, bumpers)
    if third < 2 or kept != second or kept_marks != second_marks:
        raise Failure("second shot's line: %d points, expected %d" % (kept, second))
    lab.screenshot("7-two-lines")

    # R with the ball waiting wipes the lines.
    lab.xdo("key", "r")
    if lines(lab) != (0, 0, 0, 0):
        raise Failure("R did not clear the shot lines")

    # A very slow shot puts the handle right beside the ball. Pressing on the
    # ball, even on the side facing the handle, still moves the ball and leaves
    # the shot alone; the handle itself stays grabbable.
    lab.drag(handle(ball, -45, float(typed.group(2))), handle(ball, 90, 0))
    slow = lab.expect(r"aim (angle=(\S+) speed=(\S+))")
    if float(slow.group(3)) > 40:
        raise Failure("could not set a slow shot: " + slow.group(0))
    towards = math.radians(float(slow.group(2)))
    grip = (7 * math.sin(towards), -7 * math.cos(towards))  # inside the 8 mm ball
    ball = move_ball_keeping_shot(lab, ball, (ball[0] - 60, ball[1] - 40), slow.group(1), grip)
    lab.move(180, 300)
    lab.xdo("key", "space")
    launched = lab.expect(r"launch x=(\S+) y=(\S+) (angle=\S+ speed=\S+)")
    near(launched, ball)
    if launched.group(3) != slow.group(1):
        raise Failure("launched with %s after aiming %s" % (launched.group(3), slow.group(1)))
    lab.xdo("key", "r")
    lab.expect(r"end stopped .*")
    lab.drag(handle(ball, float(slow.group(2)), float(slow.group(3))), handle(ball, 0, 1000))
    near(lab.expect(r"aim angle=(\S+) speed=(\S+)"), (0, 1000), tolerance=30)

    replay(lab)


def replay(lab):
    """Save a shot, move a bumper, and play the next shot beside the saved one."""
    # Back to the stock table and shot, with no lines on it.
    lab.click("restore")
    lab.expect(r"restore")
    bumpers = {0: (116.0, 165.0), 1: (208.0, 175.0), 2: (160.0, 245.0)}
    preview_hits(lab, bumpers)
    lines(lab)

    # With no shot played there is nothing to save, and nothing saved to replay.
    lab.move(180, 420)
    lab.xdo("key", "s")
    lab.xdo("key", "p")
    lab.xdo("key", "space")
    early = lab.expect(r"(save|replay|launch) .*").group(1)
    if early != "launch":
        raise Failure("with no shot played yet, a key started a %s" % early)
    saved_points, _, saved_marks, _ = play_out(lab, bumpers)
    saved_hits, saved_time = lab.hit_points, lab.shot_time
    if saved_marks < 2:
        raise Failure("the stock shot should strike bumpers twice or more")

    # S saves it: the line turns green and is tagged, alone.
    lab.xdo("key", "s")
    kept = lab.expect(r"save shot=\d+ points=(\d+) marks=(\d+)")
    if (int(kept.group(1)), int(kept.group(2))) != (saved_points, saved_marks):
        raise Failure("saved %s, but the shot had %d points and %d marks"
                      % (kept.group(0), saved_points, saved_marks))
    tags = read_tags(lab)
    if set(tags) != {"Saved"}:
        raise Failure("after saving, the tags are %s" % sorted(tags))
    screen = lab.screen()
    if mark_colour(screen, lab, saved_hits[0], SAVED_MARK_RADIUS, is_saved_green) < 0.4:
        raise Failure("the saved shot's first hit mark is not green")
    if old_bumper_ring(lab, bumpers[1], (228, 190)) > 0.05:
        raise Failure("a ring marks a bumper that has not moved")
    lab.screenshot("8-saved")

    # Move the bumper that shot struck first. The saved line stays where it
    # was, and a dashed ring shows where the bumper stood for it. S again does
    # nothing: that shot is saved already.
    lab.xdo("key", "s")
    old = bumpers[1]
    lab.drag(old, (228, 190))
    moved = lab.expect(r"(save|bumper) .*")
    if moved.group(1) == "save":
        raise Failure("S saved the same shot twice")
    moved = re.fullmatch(r"bumper index=1 x=(\S+) y=(\S+)", moved.group(0))
    near(moved, (228, 190))
    bumpers[1] = (float(moved.group(1)), float(moved.group(2)))
    preview_hits(lab, bumpers)
    lab.move(20, 300)
    screen = lab.screen()
    if mark_colour(screen, lab, saved_hits[0], SAVED_MARK_RADIUS, is_saved_green) < 0.4:
        raise Failure("the saved shot's hit mark went when the bumper moved")
    if old_bumper_ring(lab, old, bumpers[1]) < 0.3:
        raise Failure("no ring shows where the bumper stood for the saved shot")

    # The same shot on the new layout: while it is in play the saved shot's
    # ball runs along the saved line beside it.
    lab.move(20, 300)
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    time.sleep(0.5)
    frames = [lab.screen() for _ in range(4)]
    frames[1].save_png(os.path.join(SHOTS, "gui-test-9-replay.png"))
    new_points, _, new_marks, _ = play_out(lab, bumpers)
    new_hits, new_time = lab.hit_points, lab.shot_time
    if not any(shows_saved_ball(frame, lab) for frame in frames):
        raise Failure("the saved shot's ball is not on the table during the new shot")
    if shows_saved_ball(lab.screen(), lab):
        raise Failure("the saved shot's ball is still drawn after the shot ended")
    if new_hits and math.hypot(new_hits[0][0] - saved_hits[0][0],
                               new_hits[0][1] - saved_hits[0][1]) < 20:
        raise Failure("test setup: moving the bumper did not change the shot's first hit")

    # Afterwards both lines are on the table, each tagged in its own colour.
    tags = read_tags(lab)
    if set(tags) != {"Saved", "Latest"}:
        raise Failure("after the new shot, the tags are %s" % sorted(tags))
    screen = lab.screen()
    if mark_colour(screen, lab, saved_hits[0], SAVED_MARK_RADIUS, is_saved_green) < 0.4:
        raise Failure("the saved shot's hit mark is not green beside the new shot")
    if new_hits and mark_colour(screen, lab, new_hits[0], MARK_RADIUS, is_latest_blue) < 0.3:
        raise Failure("the new shot's hit mark is not blue beside the saved shot")
    lab.screenshot("10-replayed")

    # One more shot: the shot before is tagged too, clear of the latest shot's
    # tag although both lines end at the same spot.
    lab.move(20, 300)
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    play_out(lab, bumpers)
    tags = read_tags(lab)
    if set(tags) != {"Saved", "Latest", "Before"}:
        raise Failure("after a third shot, the tags are %s" % sorted(tags))
    lab.screenshot("11-three-lines")

    # Replay saved plays the saved shot again as a real shot on the table as it
    # is today. Move the ball and change the aim first: the replay still leaves
    # from where the saved shot left, aimed as that was.
    ball = (300, 470)
    lab.drag((325, 540), ball)
    near(lab.expect(r"ball x=(\S+) y=(\S+)"), ball)
    lab.drag(handle(ball, -17.5, 1100), handle(ball, -14, 1500))
    aim = lab.expect(r"aim (angle=\S+ speed=\S+)")
    near(re.fullmatch(r"angle=(\S+) speed=(\S+)", aim.group(1)), (-14, 1500), tolerance=30)
    if not preview_hits(lab, bumpers):
        raise Failure("test setup: the shot now aimed strikes no bumper")
    lab.move(20, 300)
    screen = lab.screen()
    if diamond_share(screen, lab, saved_hits[0]) > 0.15 or ring_share(screen, lab, bumpers[1]) > 0.15:
        raise Failure("a parting mark is drawn before any replay")
    lab.click("replay")
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    near(lab.expect(r"launch x=(\S+) y=(\S+) angle=(\S+) speed=(\S+)"),
         (325, 540, -17.5, 1100), tolerance=0)
    lab.move(20, 300)
    time.sleep(0.3)
    frames = [lab.screen() for _ in range(4)]
    frames[1].save_png(os.path.join(SHOTS, "gui-test-12-replay.png"))

    # It is played against today's bumpers, so it goes exactly as the same shot
    # went on this layout before, striking the bumper where it stands now, with
    # the saved shot's ball on the green line beside it.
    again = play_out(lab, bumpers)
    if (again[0], again[2], lab.hit_points, lab.shot_time) != (new_points, new_marks, new_hits,
                                                             new_time):
        raise Failure("the replay did not play the saved shot against today's bumpers")
    if not any(shows_saved_ball(frame, lab) for frame in frames):
        raise Failure("the saved shot's ball is not on the green line during the replay")
    tags = read_tags(lab)
    if set(tags) != {"Saved", "Replay", "Before"}:
        raise Failure("after replaying the saved shot, the tags are %s" % sorted(tags))
    screen = lab.screen()
    if mark_colour(screen, lab, saved_hits[0], SAVED_MARK_RADIUS, is_saved_green) < 0.4:
        raise Failure("the saved shot's hit mark is not green beside its replay")
    if new_hits and mark_colour(screen, lab, new_hits[0], MARK_RADIUS, is_latest_blue) < 0.3:
        raise Failure("the replay's hit mark is not blue beside the saved shot")

    # The replay left the green line where the saved shot struck the bumper
    # that has been moved: a diamond marks that spot, around the saved shot's
    # first hit mark, and the moved bumper is ringed where it stands now.
    parted = traced_parting(lab, replayed)
    if parted != (saved_hits[0][0], saved_hits[0][1], 1, "saved"):
        raise Failure("the replay parted from the saved line at %s, expected the saved "
                      "shot's first hit %s on bumper 1" % (parted, saved_hits[0]))
    if diamond_share(screen, lab, saved_hits[0]) < 0.6:
        raise Failure("no diamond marks where the replay left the saved line")
    if ring_share(screen, lab, bumpers[1]) < 0.6:
        raise Failure("the bumper whose move changed the shot is not ringed")
    if max(ring_share(screen, lab, bumpers[0]), ring_share(screen, lab, bumpers[2])) > 0.3:
        raise Failure("a bumper that did not change the shot is ringed")
    lab.screenshot("13-replayed-live")

    # The ball and the aim were left alone: Space plays the table's own shot,
    # and P in the middle of that starts the saved shot over instead.
    lab.xdo("key", "space")
    launched = lab.expect(r"launch x=(\S+) y=(\S+) (angle=\S+ speed=\S+)")
    near(launched, ball)
    if launched.group(3) != aim.group(1):
        raise Failure("after a replay, launched with %s, not the %s aimed"
                      % (launched.group(3), aim.group(1)))
    lab.xdo("key", "p")
    lab.expect(r"end stopped .*")
    lab.expect(r"replay saved=\d+")
    near(lab.expect(r"launch x=(\S+) y=(\S+) angle=(\S+) speed=(\S+)"),
         (325, 540, -17.5, 1100), tolerance=0)
    lab.xdo("key", "r")
    lab.expect(r"end stopped .*")
    lines(lab)

    # R clears the played lines but not the saved one.
    lab.xdo("key", "r")
    if lines(lab) != (0, 0, 0, 0):
        raise Failure("R did not clear the shot lines")
    tags = read_tags(lab)
    if set(tags) != {"Saved"}:
        raise Failure("after clearing the lines, the tags are %s" % sorted(tags))
    if mark_colour(lab.screen(), lab, saved_hits[0], SAVED_MARK_RADIUS, is_saved_green) < 0.4:
        raise Failure("clearing the shot lines removed the saved shot")

    # The Save shot button replaces the saved shot with the latest one...
    lab.move(20, 300)
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    again_points, _, again_marks, _ = play_out(lab, bumpers)
    again_hits = lab.hit_points
    lab.click("save")
    kept = lab.expect(r"save shot=\d+ points=(\d+) marks=(\d+)")
    if (int(kept.group(1)), int(kept.group(2))) != (again_points, again_marks):
        raise Failure("the Save shot button saved %s, expected %d points and %d marks"
                      % (kept.group(0), again_points, again_marks))
    tags = read_tags(lab)
    if set(tags) != {"Saved"}:
        raise Failure("after saving again, the tags are %s" % sorted(tags))
    if old_bumper_ring(lab, old, bumpers[1]) > 0.05:
        raise Failure("the ring for the replaced saved shot is still drawn")

    # ...and Forget saved takes it off: the line is the latest shot's again.
    lab.click("forget")
    lab.expect(r"forget")
    if read_tags(lab):
        raise Failure("tags are still drawn with no shot saved")
    if not again_hits:
        raise Failure("test setup: the shot aimed at a bumper struck none")
    if mark_colour(lab.screen(), lab, again_hits[0], MARK_RADIUS, is_latest_blue) < 0.3:
        raise Failure("the latest shot's line did not come back when the saved shot went")

    # A replay works the flippers as they were worked for the saved shot. On
    # the stock table, raise the right flipper once the ball is away and hold
    # it until the shot is over; save that, let go, and replay: the flipper
    # goes up by itself and the ball takes the saved path again, which it would
    # not with the flipper down.
    lab.click("restore")
    lab.expect(r"restore")
    bumpers = {0: (116.0, 165.0), 1: (208.0, 175.0), 2: (160.0, 245.0)}
    preview_hits(lab, bumpers)
    lab.move(180, 420)
    lab.xdo("key", "space")
    lab.expect(r"launch .*")
    launched = len(lab.log)
    time.sleep(0.4)
    lab.xdo("keydown", "Right")
    lab.expect(r"flipper right up")
    flipped = play_out(lab, bumpers, launched)
    flipped = (flipped[0], flipped[2], lab.hit_points, lab.shot_time)
    lab.xdo("keyup", "Right")
    lab.expect(r"flipper right down")
    if flipped[3] == saved_time:
        raise Failure("test setup: holding the flipper up made no difference to the shot")
    lab.xdo("key", "s")
    lab.expect(r"save .*")
    lab.xdo("key", "p")
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    lab.expect(r"launch .*")
    time.sleep(0.8)
    lab.screenshot("14-replay-flipper")
    again = play_out(lab, bumpers)
    if (again[0], again[2], lab.hit_points, lab.shot_time) != flipped:
        raise Failure("the replay did not work the flippers as the saved shot did")

    # Nothing has moved, so that replay never left the green line and nothing
    # is marked.
    if traced_parting(lab, replayed) is not None:
        raise Failure("a replay on an unchanged table left the saved line")
    lab.move(20, 300)
    screen = lab.screen()
    if max(diamond_share(screen, lab, hit) for hit in flipped[2]) > 0.15:
        raise Failure("a diamond is drawn although the replay stayed on the saved line")

    # Drag a bumper down into the path the saved shot took on its way up the
    # table, and replay. The replay leaves the green line where it strikes that
    # bumper, which the saved shot went past; an arrow runs from where the
    # bumper stood for the saved shot to where it is ringed now.
    was = bumpers[2]
    lab.drag(was, (250, 400))
    moved = lab.expect(r"bumper index=2 x=(\S+) y=(\S+)")
    near(moved, (250, 400))
    bumpers[2] = (float(moved.group(1)), float(moved.group(2)))
    lab.move(20, 300)
    lab.xdo("key", "p")
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    lab.expect(r"launch .*")
    play_out(lab, bumpers, replayed)
    struck = lab.hit_points[0]
    if abs(math.hypot(struck[0] - bumpers[2][0], struck[1] - bumpers[2][1])
           - (BUMPER_RADIUS + BALL_RADIUS)) > PIXEL:
        raise Failure("test setup: the replay did not strike the bumper put in its way first")
    parted = traced_parting(lab, replayed)
    if parted != (struck[0], struck[1], 2, "replay"):
        raise Failure("the replay parted from the saved line at %s, expected its own first "
                      "hit %s on bumper 2" % (parted, struck))
    read_tags(lab)
    screen = lab.screen()
    if diamond_share(screen, lab, struck) < 0.6:
        raise Failure("no diamond marks where the replay left the saved line")
    if ring_share(screen, lab, bumpers[2]) < 0.6:
        raise Failure("the bumper moved into the saved line is not ringed")
    far = math.hypot(bumpers[2][0] - was[0], bumpers[2][1] - was[1])
    reach = far - BUMPER_RADIUS - PARTING_RING_GAP
    shaft = [lab.to_screen(was[0] + (bumpers[2][0] - was[0]) * k * reach / far / 12,
                           was[1] + (bumpers[2][1] - was[1]) * k * reach / far / 12)
             for k in range(1, 12)]
    if white_share(screen, shaft) < 0.6:
        raise Failure("no arrow runs from the bumper's old place to where it stands now")
    lab.screenshot("15-parting")

    # With the ball parked on the bumper's old place it cannot go back there.
    lab.drag((325, 540), was)
    near(lab.expect(r"ball x=(\S+) y=(\S+)"), was)
    lab.move(20, 300)
    lab.xdo("key", "b")
    lab.xdo("key", "slash")
    if lab.expect(r"(putback \S+|flipper) .*").group(1) != "putback blocked":
        raise Failure("B put the ringed bumper back onto the ball")
    lab.expect(r"flipper right down")
    lab.screenshot("15-put-back-blocked")
    lab.drag(was, (325, 540))
    near(lab.expect(r"ball x=(\S+) y=(\S+)"), (325, 540))

    # One press puts the ringed bumper back exactly where it stood for the
    # saved shot and replays: the replay now runs the whole green line, so
    # nothing is marked any more.
    lab.click("putback")
    back = lab.expect(r"putback bumper=(\d+) x=(\S+) y=(\S+)")
    if (int(back.group(1)), float(back.group(2)), float(back.group(3))) != (2,) + was:
        raise Failure("%s, expected bumper 2 back at %s" % (back.group(0), was))
    bumpers[2] = was
    preview_hits(lab, bumpers)
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    lab.expect(r"launch .*")
    again = play_out(lab, bumpers, replayed)
    if (again[0], again[2], lab.hit_points, lab.shot_time) != flipped:
        raise Failure("with the bumper put back, the replay did not take the saved path")
    if traced_parting(lab, replayed) is not None:
        raise Failure("with the bumper put back, the replay still left the saved line")
    read_tags(lab)
    screen = lab.screen()
    if diamond_share(screen, lab, struck) > 0.15:
        raise Failure("the diamond is still drawn after the bumper was put back")
    if ring_share(screen, lab, bumpers[2]) > 0.3:
        raise Failure("the bumper is still ringed after it was put back")
    if old_bumper_ring(lab, was, (160, 190)) > 0.05:
        raise Failure("a dashed ring still marks the old place of a bumper that is back on it")
    lab.screenshot("16-put-back")

    # With nothing ringed, B does nothing. Move another bumper away, replay,
    # and B puts that one back the same way.
    lab.xdo("key", "b")
    away = bumpers[1]
    lab.drag(away, (300, 90))
    moved = lab.expect(r"(putback|bumper) .*")
    if moved.group(1) == "putback":
        raise Failure("B moved a bumper although none was ringed")
    near(re.fullmatch(r"bumper index=1 x=(\S+) y=(\S+)", moved.group(0)), (300, 90))
    lab.move(20, 300)
    lab.xdo("key", "p")
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    lab.expect(r"end drained .*", 12)
    lab.drain()
    parted = traced_parting(lab, replayed)
    if parted is None or parted[2:] != (1, "saved"):
        raise Failure("the replay parted at %s, expected where the saved shot struck bumper 1"
                      % (parted,))
    lab.xdo("key", "b")
    back = lab.expect(r"putback bumper=(\d+) x=(\S+) y=(\S+)")
    if (int(back.group(1)), float(back.group(2)), float(back.group(3))) != (1,) + away:
        raise Failure("%s, expected bumper 1 back at %s" % (back.group(0), away))
    lab.expect(r"replay saved=\d+")
    replayed = len(lab.log)
    lab.expect(r"launch .*")
    again = play_out(lab, bumpers, replayed)
    if (again[0], again[2], lab.hit_points, lab.shot_time) != flipped:
        raise Failure("with the second bumper put back, the replay did not take the saved path")
    if traced_parting(lab, replayed) is not None:
        raise Failure("with the second bumper put back, the replay still left the saved line")


def main():
    for tool in ("Xvfb", "xdotool"):
        if not shutil.which(tool):
            print("gui-test: skipped, %s is not installed" % tool)
            return 0
    if not os.path.exists(APP):
        print("gui-test: build/pinball-lab is missing; run make first", file=sys.stderr)
        return 1

    def out_of_time(signum, frame):
        raise Failure("run limit of %d s exceeded" % RUN_LIMIT)

    signal.signal(signal.SIGALRM, out_of_time)
    signal.alarm(RUN_LIMIT)
    lab = Lab()
    try:
        run(lab)
    except (Failure, subprocess.SubprocessError) as problem:
        print("gui-test: FAILED: %s" % problem, file=sys.stderr)
        print("trace so far:\n  " + "\n  ".join(lab.log[-25:]), file=sys.stderr)
        return 1
    finally:
        signal.alarm(0)
        lab.stop()
    print("gui-test: ok")
    return 0


if __name__ == "__main__":
    sys.exit(main())
