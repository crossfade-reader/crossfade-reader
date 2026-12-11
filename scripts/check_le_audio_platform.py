"""Bluetooth LE Audio (CROSSFADE_AUDIO_LE): is the Bluetooth controller library the one the link code was checked against?

src/leaudio hooks the RivieraWaves controller through its function tables and hand-schedules CIS sub-events with
fixed table indices, ROM addresses, structure offsets and exchange-memory slots. They were read from, and run on,
the controller library of pioarduino 55.03.37 (Arduino-ESP32 3.3.7 libs: libbtdm_app.a SHA-256 41516c52...). This
tree builds on pioarduino 55.03.311 (Arduino-ESP32 3.3.11, ESP-IDF 5.5.5), whose library is 513488f0...: every slot,
offset and symbol the link code uses was compared in that library's disassembly and symbol table and found
unchanged, but that library has NOT been run with this code on a device yet.

This script reads the library of the installed framework (read only) and tells the firmware whether it is the
pinned one: CROSSFADE_LEA_CTRL_LIB_OK 1 or 0. With 0 the firmware builds and runs, but its earbud radio refuses to
start (logged). It does nothing in a build without CROSSFADE_AUDIO_LE.
"""
import hashlib
from os.path import isfile, join

Import("env")

EXPECTED = "513488f088f7806c5a815580fd00e189265962a8824091b1e60618b7f345d0c1"


def le_enabled():
    return str(env.GetProjectOption("custom_crossfade_audio_le", "0")).strip() == "1"


if le_enabled():
    mcu = env.BoardConfig().get("build.mcu", "esp32s3")
    libs = env.PioPlatform().get_package_dir("framework-arduinoespressif32-libs") or ""
    # 55.03.311 keeps the archive in <mcu>/lib; 55.03.37 had it in <mcu>/ld.
    candidates = [join(libs, mcu, "lib", "libbtdm_app.a"), join(libs, mcu, "ld", "libbtdm_app.a")]
    path = next((p for p in candidates if isfile(p)), candidates[0])
    sha = "missing"
    if isfile(path):
        with open(path, "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
    ok = 1 if sha == EXPECTED else 0
    print("check_le_audio_platform.py: %s SHA-256 %s -> %s" % (
        path, sha,
        "the pinned controller library" if ok else
        "NOT the pinned controller library: the earbud radio will refuse to start"))
    env.Append(CPPDEFINES=[("CROSSFADE_LEA_CTRL_LIB_OK", ok),
                           ("CROSSFADE_LEA_CTRL_LIB_SHA", env.StringifyMacro(sha[:16]))])
