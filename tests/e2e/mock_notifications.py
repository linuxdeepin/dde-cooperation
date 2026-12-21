#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 UnionTech Software Technology Co., Ltd.
# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal org.freedesktop.Notifications service for isolated UI E2E runs.

The real dde-cooperation cooperation/file-transfer consent UI is a desktop
notification bubble. Xvfb has no desktop shell notification server, so this
mock owns org.freedesktop.Notifications on the test's private session bus,
records every notification as JSONL and lets the E2E script simulate clicking
an action through the MockNotifications.EmitAction method (which emits the
standard ActionInvoked signal as the owning service).
"""
import json
import os
import sys
import time

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

def query_latest_accept(argv):
    """CLI helper used by the E2E script: print the newest notification id
    whose actions include accept (optionally matching a body substring)."""
    if len(argv) < 3 or argv[1] != "--latest-accept":
        return None
    log_path = argv[2]
    needle = argv[3] if len(argv) > 3 else ""
    try:
        with open(log_path, encoding="utf-8") as handle:
            rows = [json.loads(line) for line in handle if line.strip()]
    except OSError:
        return 1
    for row in reversed(rows):
        if (row.get("kind") == "notify" and "accept" in row.get("actions", [])
                and needle in row.get("body", "")):
            print(row["id"])
            return 0
    return 1


_query_result = query_latest_accept(sys.argv)
if _query_result is not None:
    sys.exit(_query_result)

DBusGMainLoop(set_as_default=True)
LOG_PATH = sys.argv[1] if len(sys.argv) > 1 else "notifications.jsonl"
BUS = dbus.SessionBus()


def log_event(kind, **fields):
    record = {"kind": kind, "ts": time.time()}
    record.update(fields)
    with open(LOG_PATH, "a", encoding="utf-8") as handle:
        handle.write(json.dumps(record, ensure_ascii=False) + "\n")
        handle.flush()
        os.fsync(handle.fileno())


class Notifications(dbus.service.Object):
    def __init__(self):
        self.bus_name = dbus.service.BusName("org.freedesktop.Notifications", BUS)
        super().__init__(BUS, "/org/freedesktop/Notifications")
        self.next_id = 1

    @dbus.service.method("org.freedesktop.Notifications",
                         in_signature="susssasa{sv}i", out_signature="u")
    def Notify(self, app_name, replaces_id, app_icon, summary, body, actions,
               hints, expire_timeout):
        replaces_id = int(replaces_id)
        if replaces_id:
            notification_id = replaces_id
            kind = "update"
        else:
            notification_id = self.next_id
            self.next_id += 1
            kind = "notify"
        log_event(kind, id=notification_id, app=str(app_name),
                  summary=str(summary), body=str(body),
                  actions=[str(a) for a in actions],
                  timeout=int(expire_timeout))
        return dbus.UInt32(notification_id)

    @dbus.service.method("org.freedesktop.Notifications",
                         in_signature="u", out_signature="")
    def CloseNotification(self, notification_id):
        log_event("close", id=int(notification_id))

    @dbus.service.method("org.freedesktop.Notifications", out_signature="as")
    def GetCapabilities(self):
        return ["actions", "body", "body-markup"]

    @dbus.service.method("org.freedesktop.Notifications", out_signature="ssss")
    def GetServerInformation(self):
        return ("mock-notifications", "e2e", "1.0", "1.2")

    @dbus.service.signal("org.freedesktop.Notifications", signature="us")
    def ActionInvoked(self, notification_id, action):
        pass

    @dbus.service.method("org.example.MockNotifications", in_signature="us",
                         out_signature="")
    def EmitAction(self, notification_id, action):
        log_event("emit_action", id=int(notification_id), action=str(action))
        self.ActionInvoked(dbus.UInt32(int(notification_id)),
                           dbus.String(str(action)))


Notifications()
log_event("ready", pid=os.getpid())
GLib.MainLoop().run()
