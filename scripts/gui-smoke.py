#!/usr/bin/env python3
"""gui-smoke.py — external GUI test driver for Lingua (phase 2).

Expects: Xvfb on $DISPLAY (1024x768), linguad --test running, and builds a
tiny C window-finder helper. Drives bin/lingua-gui through every wizard page
with synthetic XSendEvent button clicks (exactly like a user, no in-process
cheating), grabs each page with ffmpeg, verifies non-blank with PIL.

Output: shots/page-*.png + PASS/FAIL summary.
"""
import ctypes
import ctypes.util
import os
import subprocess
import sys
import tempfile
import time

from PIL import Image

XDISPLAY = os.environ.get("DISPLAY", ":99")
SHOTS = os.environ.get("LINGUA_SHOTS", "shots")
GUI = os.environ.get("LINGUA_GUI_BIN", "./bin/lingua-gui")
W, H = 1024, 768

# ------------------------------------------------------------- C helper
HELPER_SRC = r"""
#include <X11/Xlib.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>
static Window found = 0;
/* case-insensitive substring, portable (no strcasestr) */
static int ci_contains(const char *hay, const char *needle) {
    if (!hay) return 0;
    size_t hl = strlen(hay), nl = strlen(needle);
    for (size_t i = 0; i + nl <= hl; i++) {
        size_t j = 0;
        while (j < nl && tolower((unsigned char)hay[i + j]) ==
                        tolower((unsigned char)needle[j])) j++;
        if (j == nl) return 1;
    }
    return 0;
}
static void walk(Display *d, Window w, const char *frag) {
    if (found) return;
    char *name = NULL;
    if (XFetchName(d, w, &name)) {
        if (ci_contains(name, frag)) { found = w; XFree(name); return; }
        if (name) XFree(name);
    }
    Window r, p, *ch; unsigned n;
    if (XQueryTree(d, w, &r, &p, &ch, &n)) {
        for (unsigned i = 0; i < n && !found; i++) walk(d, ch[i], frag);
        if (ch) XFree(ch);
    }
}
int main(int argc, char **argv) {
    Display *d = XOpenDisplay(argv[1]);
    if (!d) return 1;
    walk(d, XDefaultRootWindow(d), argv[2]);
    if (found) { printf("0x%lx\n", found); return 0; }
    return 2;
}
"""

HELPER_BIN = os.path.join(tempfile.gettempdir(), "lingua-findwin")


def _build_helper():
    src = HELPER_BIN + ".c"
    with open(src, "w") as f:
        f.write(HELPER_SRC)
    cc = os.environ.get("CC", "cc")
    subprocess.run([cc, src, "-o", HELPER_BIN, "-lX11"], check=True,
                   capture_output=True)


libX11 = ctypes.cdll.LoadLibrary(ctypes.util.find_library("X11"))


class XButtonEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p),
        ("window", ctypes.c_ulong),
        ("root", ctypes.c_ulong),
        ("subwindow", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
        ("x", ctypes.c_int),
        ("y", ctypes.c_int),
        ("x_root", ctypes.c_int),
        ("y_root", ctypes.c_int),
        ("state", ctypes.c_uint),
        ("button", ctypes.c_uint),
        ("same_screen", ctypes.c_int),
    ]


ButtonPress = 4
ButtonRelease = 5
ButtonPressMask = 1 << 2
KeyPress = 2
KeyPressMask = 1 << 0


class XKeyEvent(ctypes.Structure):
    _fields_ = [
        ("type", ctypes.c_int),
        ("serial", ctypes.c_ulong),
        ("send_event", ctypes.c_int),
        ("display", ctypes.c_void_p),
        ("window", ctypes.c_ulong),
        ("root", ctypes.c_ulong),
        ("subwindow", ctypes.c_ulong),
        ("time", ctypes.c_ulong),
        ("x", ctypes.c_int),
        ("y", ctypes.c_int),
        ("x_root", ctypes.c_int),
        ("y_root", ctypes.c_int),
        ("state", ctypes.c_uint),
        ("keycode", ctypes.c_uint),
        ("same_screen", ctypes.c_int),
    ]


class Driver:
    def __init__(self):
        self.dpy = libX11.XOpenDisplay(XDISPLAY.encode())
        if not self.dpy:
            sys.exit("gui-smoke: cannot open display " + XDISPLAY)
        self.root = libX11.XDefaultRootWindow(self.dpy)
        self.win = 0
        _build_helper()

    def wait_window(self, frag, timeout=10):
        t0 = time.time()
        while time.time() - t0 < timeout:
            r = subprocess.run([HELPER_BIN, XDISPLAY, frag],
                               capture_output=True, text=True)
            if r.returncode == 0:
                self.win = int(r.stdout.strip(), 16)
                return True
            time.sleep(0.2)
        return False

    def type_text(self, text):
        """Send KeyPress events for each character (ASCII only)."""
        for ch in text:
            ks = ord(ch)
            keysym = ks  # for printable ASCII, keysym == ascii code
            if ch == " ":
                keysym = 0x20
            ev = XKeyEvent()
            ctypes.memset(ctypes.byref(ev), 0, ctypes.sizeof(ev))
            ev.type = KeyPress
            ev.display = self.dpy
            ev.window = self.win
            ev.root = self.root
            ev.keycode = 0      # use keysym path in XLookupKeysym
            ev.state = 0
            # xui uses XLookupKeysym(e, 0); XSendEvent with keycode 0 and
            # send_event windows can confuse that.  Instead set keycode for
            # common keys via XKeysymToKeycode.
            ev.keycode = libX11.XKeysymToKeycode(self.dpy, keysym)
            ev.time = 0
            libX11.XSendEvent(self.dpy, self.win, 0, KeyPressMask,
                              ctypes.cast(ctypes.byref(ev), ctypes.c_void_p))
            libX11.XFlush(self.dpy)
            time.sleep(0.05)

    def click(self, x, y):
        for evtype in (ButtonPress, ButtonRelease):
            ev = XButtonEvent()
            ctypes.memset(ctypes.byref(ev), 0, ctypes.sizeof(ev))
            ev.type = evtype
            ev.display = self.dpy
            ev.window = self.win
            ev.root = self.root
            ev.x = x
            ev.y = y
            ev.x_root = x
            ev.y_root = y
            ev.button = 1
            ev.same_screen = 1
            libX11.XSendEvent(self.dpy, self.win, 0, ButtonPressMask,
                              ctypes.cast(ctypes.byref(ev), ctypes.c_void_p))
        libX11.XFlush(self.dpy)
        time.sleep(0.35)


def grab(path):
    subprocess.run(
        ["ffmpeg", "-y", "-loglevel", "error", "-f", "x11grab",
         "-video_size", f"{W}x{H}", "-i", XDISPLAY, "-frames:v", "1", path],
        check=True)
    return path


def assert_not_blank(path, min_diff=150):
    im = Image.open(path).convert("RGB")
    px = im.load()
    diff = sum(1 for xx in range(0, W, 4) for yy in range(0, H, 4)
               if abs(px[xx, yy][0] - 16) + abs(px[xx, yy][1] - 20)
               + abs(px[xx, yy][2] - 26) > 30)
    return diff, diff > min_diff


def main():
    os.makedirs(SHOTS, exist_ok=True)
    gui_log = open(os.path.join(SHOTS, "gui-debug.log"), "w")
    gui = subprocess.Popen([GUI], env=dict(os.environ, LINGUA_GUI_TEST="1"),
                           stdout=gui_log, stderr=gui_log)
    try:
        drv = Driver()
        if not drv.wait_window("Lingua"):
            sys.exit("gui-smoke: window never appeared")
        print("window found, driving pages")

        # next/back button centers (wizard.c nav_row)
        NEXT = (1024 - 40 - 65, 768 - 56 + 17)
        results = []

        def shot_page(name):
            time.sleep(0.4)
            p = os.path.join(SHOTS, f"page-{name}.png")
            grab(p)
            diff, ok = assert_not_blank(p)
            results.append((name, diff, ok))
            print(f"  shot {name}: {'OK' if ok else 'BLANK!'} ({diff} px)")

        def click_next():
            drv.click(*NEXT)

        # --- welcome -> network
        shot_page("01-welcome")
        drv.click(*NEXT)              # "Get started" sits in the same spot
        shot_page("02-network")
        click_next()
        shot_page("03-map")
        # click France on the map (widget at 60,140, 900x400, world view)
        fx = (2.5 + 180) / 360
        fy = (85 - 47) / 145
        drv.click(60 + int(fx * 900), 140 + int(fy * 400))
        time.sleep(0.2)
        shot_page("03b-map-france")
        click_next()
        shot_page("04-distro")
        drv.click(60 + 200, 150 + 20)          # pick row 1 (Debian)
        time.sleep(0.3)
        # device presets: click "steam-deck" row (row 2 in the lower list at y=480)
        drv.click(60 + 200, 480 + 45)
        time.sleep(0.4)
        shot_page("04b-distro-preset")
        click_next()
        shot_page("05-desktop")
        drv.click(60 + 200, 160 + 20)          # pick first desktop
        time.sleep(0.2)
        click_next()
        shot_page("06-nvidia")
        drv.click(60 + 60, 160 + 60 + 20)      # pick a driver row
        time.sleep(0.2)
        click_next()
        shot_page("07-repos")
        click_next()
        shot_page("08-account")
        # privilege FIRST (each pick rebuilds the page, wiping entry widgets —
        # so all typing happens after the last refresh):
        # sudo (row 2 of the list at (400,415)) -> admin (400,505) -> passwordless (400,533)
        drv.click(550, 444)
        time.sleep(0.6)
        drv.click(408, 513)
        time.sleep(0.6)
        drv.click(408, 541)
        time.sleep(0.6)
        shot_page("08b-privilege")
        # now fill the account fields (no more refreshes after this point)
        drv.click(60 + 150, 172 + 15)      # username entry
        drv.type_text("alice")
        drv.click(400 + 150, 172 + 15)     # full name
        drv.type_text("Alice Example")
        drv.click(60 + 150, 332 + 15)      # password
        drv.type_text("hunter2hunter2")
        drv.click(400 + 150, 332 + 15)     # password repeat
        drv.type_text("hunter2hunter2")
        shot_page("08c-account-filled-privileged")
        click_next()
        shot_page("09-storage")
        drv.click(60 + 200, 150 + 20)          # pick first disk
        time.sleep(0.2)
        # enable encryption: encrypt checkbox at y=522 (after 3 radios + swap)
        drv.click(78, 530)
        time.sleep(0.5)
        # passphrase entries appear at y=550 (page re-rendered with them)
        drv.click(370, 563)                    # passphrase entry
        drv.type_text("cryptpass1")
        drv.click(730, 563)                    # repeat entry
        drv.type_text("cryptpass1")
        time.sleep(0.2)
        shot_page("09b-storage-encrypted")
        click_next()
        shot_page("10-boot")
        click_next()
        shot_page("11-summary")
        # "Install now" button is left of "Save profile"
        drv.click(1024 - 40 - 130 - 210 - 10 + 65, 768 - 56 + 17)
        time.sleep(0.5)
        shot_page("12-progress")
        drv.click(*NEXT)                        # Install
        time.sleep(1.5)                         # simulated install + poll
        shot_page("12b-progress-running")

        fails = [r for r in results if not r[2]]
        print()
        for name, diff, ok in results:
            print(f"{'PASS' if ok else 'FAIL'}  {name:24} {diff:5} px")
        if fails:
            sys.exit(f"gui-smoke: {len(fails)} blank pages")
        print("gui-smoke: ALL PAGES RENDER")
    finally:
        gui.terminate()
        try:
            gui.wait(timeout=3)
        except subprocess.TimeoutExpired:
            gui.kill()


if __name__ == "__main__":
    main()
