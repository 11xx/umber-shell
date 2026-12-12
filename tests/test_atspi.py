"""Exercise the platform bridge in a disposable D-Bus session, without a display."""

import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import time


def isolated(binary):
    with tempfile.TemporaryDirectory() as root:
        env = dict(PATH=os.environ["PATH"], HOME=root, XDG_RUNTIME_DIR=root,
                   XDG_CONFIG_HOME=root, XDG_CACHE_HOME=root, XDG_DATA_HOME=root,
                   GSETTINGS_BACKEND="memory", GIO_USE_VFS="local", USH_PRIVATE_TEST="1", LC_ALL="C.UTF-8")
        subprocess.run(["dbus-run-session", "--", sys.executable, "-IBu", __file__,
                        "--inside", binary], env=env, check=True, timeout=20)


if sys.argv[1] != "--inside":
    isolated(Path(sys.argv[1]).resolve(strict=True))
    sys.exit(0)

assert os.environ["USH_PRIVATE_TEST"] == "1"
assert os.environ["DBUS_SESSION_BUS_ADDRESS"].startswith("unix:path=/tmp/")
assert os.environ["HOME"] == os.environ["XDG_RUNTIME_DIR"]
import dbus
import gi

gi.require_version("Atspi", "2.0")
from gi.repository import Atspi, GLib


def until(predicate):
    deadline = time.monotonic() + 3
    while time.monotonic() < deadline:
        while GLib.MainContext.default().iteration(False):
            pass
        result = predicate()
        if result:
            return result
        time.sleep(.01)
    raise TimeoutError(predicate)


def state(node, key):
    return node.get_state_set().contains(getattr(Atspi.StateType, key))


def child(node, index):
    return node.get_child_at_index(index)


def events(event):
    seen.append((event.type, event.detail1))


binary = sys.argv[2]
subprocess.run([binary], check=True, env=dict(os.environ, USH_EXPECT_UNAVAILABLE="1",
               AT_SPI_BUS_ADDRESS="unix:path=" + os.environ["HOME"] + "/absent"))
with socket.socket(socket.AF_UNIX) as stalled:
    path = os.environ["HOME"] + "/stalled"
    stalled.bind(path)
    stalled.listen(1)
    subprocess.run([binary], check=True, timeout=1, env=dict(os.environ, USH_EXPECT_UNAVAILABLE="1",
                   AT_SPI_BUS_ADDRESS="unix:path=" + path))

session = dbus.SessionBus()
assert not session.name_has_owner("org.a11y.Bus")
late = subprocess.Popen([binary], env=dict(os.environ, USH_DORMANT="1"),
                        stdin=subprocess.PIPE, stdout=subprocess.PIPE)
assert late.stdout.readline() == b"waiting\n"
assert not session.name_has_owner("org.a11y.Bus")
address = str(session.get_object("org.a11y.Bus", "/org/a11y/bus").GetAddress(dbus_interface="org.a11y.Bus"))
assert address.startswith("unix:path=" + os.environ["HOME"] + "/")
conn = dbus.bus.BusConnection(address)
os.environ["AT_SPI_BUS_ADDRESS"] = address
if not conn.name_has_owner("org.a11y.atspi.Registry"):
    registry = subprocess.Popen(["/usr/lib/at-spi2-registryd"])
    until(lambda: conn.name_has_owner("org.a11y.atspi.Registry"))
desktop = Atspi.get_desktop(0)
until(lambda: desktop.get_child_count() == 1)
assert child(desktop, 0).get_name() == "Test player"
assert child(child(desktop, 0), 0).get_name() == "Library"
late.communicate(b"q", timeout=2)
assert late.returncode == 0
until(lambda: desktop.get_child_count() == 0)
seen = []
listener = Atspi.EventListener.new(events)
for key in ["object:state-changed", "object:selection-changed", "object:children-changed", "object:property-change"]:
    assert listener.register(key)
env = os.environ.copy()
del env["AT_SPI_BUS_ADDRESS"]
proc = subprocess.Popen([binary], env=env, stdin=subprocess.PIPE)
try:
    until(lambda: desktop.get_child_count() == 1)
    app = child(desktop, 0)
    assert app.get_name() == "Test player" and app.get_role() == Atspi.Role.APPLICATION
    window = child(app, 0)
    assert window.get_name() == "Library" and window.get_role() == Atspi.Role.FRAME
    assert window.get_child_count() == 4
    tracks, editor, button, obsolete = (child(window, i) for i in range(4))
    one, two = child(tracks, 0), child(tracks, 1)
    assert state(one, "SELECTED") and state(two, "FOCUSED") and state(two, "SHOWING")
    assert editor.get_role_name() == "password text" and editor.get_name() == "Passphrase"
    assert state(editor, "EDITABLE") and not editor.get_description() and not editor.get_accessible_id()
    assert "Text" not in editor.get_interfaces() and "EditableText" not in editor.get_interfaces()
    assert button.get_n_actions() == 1 and button.get_localized_name(0) == "activate"
    assert not button.do_action(1) and not obsolete.do_action(0)
    assert not tracks.grab_focus()
    bounds = button.get_extents(Atspi.CoordType.SCREEN)
    assert (bounds.x, bounds.y, bounds.width, bounds.height) == (60, 150, 110, 40)
    assert window.get_accessible_at_point(60, 130, Atspi.CoordType.WINDOW).path == button.path
    seen.clear()
    assert editor.grab_focus()
    until(lambda: ("object:state-changed:focused", 1) in seen)
    assert ("object:state-changed:focused", 0) in seen
    assert state(editor, "FOCUSED") and not state(two, "FOCUSED")
    assert button.do_action(0)
    until(lambda: ("object:selection-changed", 0) in seen and ("object:children-changed:remove", 3) in seen)
    assert state(two, "SELECTED") and not state(one, "SELECTED")
    assert state(button, "CHECKED") and button.get_name() == "Done"
    assert window.get_child_count() == 3 and child(window, 2).path == button.path
    try:
        obj = conn.get_object(app.app.bus_name, obsolete.path, introspect=False)
        obj.DoAction(dbus.Int32(0), dbus_interface="org.a11y.atspi.Action")
        raise AssertionError("withdrawn path resolved")
    except dbus.DBusException as exc:
        assert exc.get_dbus_name() in ("org.freedesktop.DBus.Error.UnknownObject",
                                      "org.freedesktop.DBus.Error.UnknownMethod")
    for cmd, count in [(b"w", 0), (b"p", 1), (b"i", 0)]:
        proc.stdin.write(cmd)
        proc.stdin.flush()
        until(lambda: app.get_child_count() == count)
    proc.stdin.write(b"q")
    proc.stdin.flush()
    assert proc.wait(timeout=2) == 0
    until(lambda: desktop.get_child_count() == 0)
    print("OK: private AT-SPI registry, hierarchy, focus, activation, selection, masking and withdrawal")
finally:
    if proc.poll() is None:
        proc.kill()
        proc.wait()
