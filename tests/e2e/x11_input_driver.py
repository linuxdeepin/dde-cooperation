#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Direct XTest input driver for real-application UI E2E.

xdotool's mousemove uses XWarpPointer on this X11 build and therefore produces
no XInput2 raw motion events; dde-cooperation's deskmesh X11 capture consumes
raw XI2 events. This helper calls XTest directly so the real application
observes pointer/key/button input exactly like a physical device.
"""
import ctypes
import ctypes.util
import sys
import time

X11 = ctypes.CDLL(ctypes.util.find_library("X11") or "libX11.so.6")
XTST = ctypes.CDLL(ctypes.util.find_library("Xtst") or "libXtst.so.6")
X11.XOpenDisplay.argtypes = [ctypes.c_char_p]
X11.XOpenDisplay.restype = ctypes.c_void_p
X11.XCloseDisplay.argtypes = [ctypes.c_void_p]
X11.XSync.argtypes = [ctypes.c_void_p, ctypes.c_int]
X11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
X11.XKeysymToKeycode.restype = ctypes.c_ubyte
XTST.XTestFakeMotionEvent.argtypes = [
    ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
XTST.XTestFakeRelativeMotionEvent.argtypes = [
    ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
XTST.XTestFakeKeyEvent.argtypes = [
    ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
XTST.XTestFakeButtonEvent.argtypes = [
    ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]


def main(argv):
    if len(argv) < 2:
        print("usage: x11_input_driver.py motion X Y | rel DX DY [COUNT] [MS] | "
              "key KEYSYM [tap|press|release] | button N [tap|press|release]",
              file=sys.stderr)
        return 2
    dpy = X11.XOpenDisplay(None)
    if not dpy:
        print("cannot open display", file=sys.stderr)
        return 1
    try:
        cmd = argv[1]
        if cmd == "motion":
            x, y = int(argv[2]), int(argv[3])
            XTST.XTestFakeMotionEvent(dpy, 0, x, y, 0)
            X11.XSync(dpy, 0)
            return 0
        if cmd == "rel":
            dx, dy = int(argv[2]), int(argv[3])
            count = int(argv[4]) if len(argv) > 4 else 1
            delay_ms = int(argv[5]) if len(argv) > 5 else 10
            for _ in range(count):
                XTST.XTestFakeRelativeMotionEvent(dpy, dx, dy, 0)
                X11.XSync(dpy, 0)
                if delay_ms:
                    time.sleep(delay_ms / 1000.0)
            return 0
        if cmd == "key":
            keysym = int(argv[2], 0)
            mode = argv[3] if len(argv) > 3 else "tap"
            keycode = X11.XKeysymToKeycode(dpy, keysym)
            if not keycode:
                print("unknown keysym", file=sys.stderr)
                return 1
            if mode in ("press", "tap"):
                XTST.XTestFakeKeyEvent(dpy, keycode, 1, 0)
                X11.XSync(dpy, 0)
                time.sleep(0.05)
            if mode in ("release", "tap"):
                XTST.XTestFakeKeyEvent(dpy, keycode, 0, 0)
                X11.XSync(dpy, 0)
            return 0
        if cmd == "button":
            button = int(argv[2])
            mode = argv[3] if len(argv) > 3 else "tap"
            if mode in ("press", "tap"):
                XTST.XTestFakeButtonEvent(dpy, button, 1, 0)
                X11.XSync(dpy, 0)
                time.sleep(0.05)
            if mode in ("release", "tap"):
                XTST.XTestFakeButtonEvent(dpy, button, 0, 0)
                X11.XSync(dpy, 0)
            return 0
        print("unknown command: " + cmd, file=sys.stderr)
        return 2
    finally:
        X11.XCloseDisplay(dpy)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
