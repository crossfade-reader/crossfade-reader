# Chooses the library's sources and, with AAC on, fetches the prebuilt decoder library.
#
#   -DCROSSFADE_AAC=0   no AAC decoder at all: nothing is fetched, compiled or linked.
#   -DCROSSFADE_AAC=1   Espressif's esp_audio_codec, a prebuilt library that is NOT in this repository
#                       ("Espressif Modified MIT" licence: Espressif chips only, see
#                       licenses/Espressif-Modified-MIT.txt). ESP32-S3 only.
#   (flag absent)       an env that does not take the audio build flags ([crossfade_audio] in platformio.ini): PlatformIO
#                       still runs this script for it, so it must do nothing there: no fetch, and no board check (the
#                       C3 env has no Espressif library to link).
#
# The Espressif component is downloaded once from the ESP Component Registry, pinned to one release by the SHA-256
# of its archive, into .pio/crossfade_deps (ignored by git, kept by `pio run -t clean`). Only the headers, the
# licence and lib/esp32s3/libesp_audio_codec.a are taken out of it; the unpacked library is checked against its own
# SHA-256 on every build. Nothing from the archive is ever executed: it is read with zipfile and written to fixed
# file names.
import hashlib
import os
import shutil
import urllib.request
import zipfile

from SCons.Script import DefaultEnvironment

Import("env")  # noqa: F821  (SCons)

# esp_audio_codec 2.6.2 (esp-adf-libs commit f9110cbb471b4017b0faf9bd48fcac84c61ecb6d, directory esp_audio_codec).
EAC_VERSION = "2.6.2"
EAC_URL = (
    "https://components-file.espressif.com/components/espressif/esp_audio_codec/"
    "2.6.2/espressif__esp_audio_codec-v2.6.2.zip"
)
EAC_ZIP_SHA256 = "6f9f06958b195bc3631cc092120ac00e21fa54594ef47c60950503f237bd809e"
EAC_LIB = "lib/esp32s3/libesp_audio_codec.a"
EAC_LIB_SHA256 = "dc511e7ac323fd7a32a50ecb022608ec21a2e4eab3b5e075cf7fa1478612293c"
EAC_MAX_ZIP_BYTES = 64 * 1024 * 1024


def define_value(defines, name):
    for item in defines:
        if isinstance(item, (tuple, list)) and len(item) == 2 and item[0] == name:
            return str(item[1]).strip()
    return None


def aac_enabled(defines):
    value = define_value(defines, "CROSSFADE_AAC")
    return value is not None and value not in ("0", "")


def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fail(message):
    print("aac_switch.py: " + message)
    env.Exit(1)  # noqa: F821


def download_archive(zip_path):
    print("aac_switch.py: downloading esp_audio_codec %s from %s" % (EAC_VERSION, EAC_URL))
    part = zip_path + ".part"
    try:
        request = urllib.request.Request(EAC_URL, headers={"User-Agent": "build-fetch"})
        with urllib.request.urlopen(request, timeout=120) as response, open(part, "wb") as out:
            total = 0
            for block in iter(lambda: response.read(1 << 16), b""):
                total += len(block)
                if total > EAC_MAX_ZIP_BYTES:
                    raise IOError("the archive is larger than expected")
                out.write(block)
    except Exception as error:  # pylint: disable=broad-exception-caught
        if os.path.exists(part):
            os.remove(part)
        fail(
            "could not download the Espressif AAC library (%s).\n"
            "  It is fetched once, on the first build; that build needs the network.\n"
            "  To build without AAC set aac = 0 under [crossfade_audio]\n"
            "  (platformio.ini or platformio.local.ini)." % error
        )
    os.replace(part, zip_path)


def unpack(zip_path, dest):
    """Headers, licence and the ESP32-S3 library only, to names made here (member names are not trusted)."""
    tmp = dest + ".tmp"
    shutil.rmtree(tmp, ignore_errors=True)
    wanted = 0
    with zipfile.ZipFile(zip_path) as archive:
        for info in archive.infolist():
            name = info.filename
            if info.is_dir() or name.startswith("/") or "\\" in name:
                continue
            parts = name.split("/")
            if any(part in ("", ".", "..") for part in parts):
                continue
            keep = name in (EAC_LIB, "LICENSE") or (parts[0] == "include" and name.endswith(".h"))
            if not keep or info.file_size > EAC_MAX_ZIP_BYTES:
                continue
            target = os.path.join(tmp, *parts)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with archive.open(info) as src, open(target, "wb") as out:
                shutil.copyfileobj(src, out)
            wanted += 1
    if wanted == 0 or not os.path.isfile(os.path.join(tmp, *EAC_LIB.split("/"))):
        shutil.rmtree(tmp, ignore_errors=True)
        fail("the esp_audio_codec archive does not hold %s" % EAC_LIB)
    shutil.rmtree(dest, ignore_errors=True)
    os.replace(tmp, dest)


def fetch_esp_audio_codec():
    """Returns the directory holding include/ and lib/esp32s3/ of the pinned release."""
    root = os.path.join(env.subst("$PROJECT_WORKSPACE_DIR"), "crossfade_deps")  # noqa: F821
    dest = os.path.join(root, "esp_audio_codec-" + EAC_VERSION)
    lib_path = os.path.join(dest, *EAC_LIB.split("/"))
    if os.path.isfile(lib_path) and sha256_of(lib_path) == EAC_LIB_SHA256:
        return dest
    os.makedirs(root, exist_ok=True)
    zip_path = os.path.join(root, "esp_audio_codec-%s.zip" % EAC_VERSION)
    if not (os.path.isfile(zip_path) and sha256_of(zip_path) == EAC_ZIP_SHA256):
        download_archive(zip_path)
        got = sha256_of(zip_path)
        if got != EAC_ZIP_SHA256:
            os.remove(zip_path)
            fail(
                "the downloaded esp_audio_codec archive is not the pinned one.\n"
                "  SHA-256 %s\n  expected %s\n  Nothing from it was used." % (got, EAC_ZIP_SHA256)
            )
    unpack(zip_path, dest)
    got = sha256_of(lib_path)
    if got != EAC_LIB_SHA256:
        fail("%s is not the pinned library.\n  SHA-256 %s\n  expected %s" % (EAC_LIB, got, EAC_LIB_SHA256))
    return dest


def check_link(target, source, env):  # pylint: disable=unused-argument,redefined-outer-name
    """After the link: the library's weak fallbacks must not be the functions the firmware ended up with.

    libesp_audio_codec.a carries weak copies of esp_log / esp_log_writev (ESP-IDF's own must win, or the
    firmware's logging goes quiet) and of the media_lib_* memory functions (AacCodecEspressif.cpp's must win, or
    the decoder's memory comes out of internal RAM). The link map says which were kept.
    """
    map_path = os.path.splitext(str(target[0]))[0] + ".map"
    if not os.path.isfile(map_path):
        print("aac_switch.py: no link map at %s, the weak-symbol check was skipped" % map_path)
        return
    watched = (".text.esp_log", ".text.esp_log_writev", ".text.media_lib_module_malloc",
               ".text.media_lib_module_calloc", ".text.media_lib_free")
    section, bad = "", []
    with open(map_path, "r", errors="replace") as f:
        for line in f:
            fields = line.split()
            if not fields:
                continue
            if fields[0].startswith("."):
                section = fields[0]
                fields = fields[1:]
            if (section in watched and len(fields) >= 3 and fields[0].startswith("0x") and int(fields[0], 16) != 0
                    and "libesp_audio_codec.a(" in line):
                bad.append("%s from %s" % (section, fields[-1]))
    if bad:
        print("aac_switch.py: the link kept fallback functions of libesp_audio_codec.a:\n  " + "\n  ".join(bad))
        env.Exit(1)
    print("aac_switch.py: link checked, esp_audio_codec uses the firmware's logging and the AudioCore allocator")


defines = env.get("CPPDEFINES", [])  # noqa: F821
use_aac = aac_enabled(defines)

src_filter = ["+<*.cpp>", "+<vendor/sonic/sonic.c>"]
if use_aac:
    mcu = env.BoardConfig().get("build.mcu", "")  # noqa: F821
    if mcu != "esp32s3":
        fail("the AAC decoder (esp_audio_codec) is set up for the ESP32-S3 only (this board is %s)." % (mcu or "unknown"))
    eac = fetch_esp_audio_codec()
    include = os.path.join(eac, "include")
    # The headers for this library's own sources; the archive for the firmware's link (PlatformIO passes a
    # library's LIBPATH and LIBS on to the program). Only the ESP32-S3 archive exists on disk.
    env.Append(  # noqa: F821
        CPPPATH=[include, os.path.join(include, "decoder"), os.path.join(include, "decoder", "impl")],
        LIBPATH=[os.path.join(eac, "lib", "esp32s3")],
        LIBS=["esp_audio_codec"],
    )
    DefaultEnvironment().AddPostAction("$BUILD_DIR/${PROGNAME}.elf", check_link)
print("aac_switch.py: AAC decoder: %s" % ("Espressif esp_audio_codec" if use_aac else "none"))
env.Replace(SRC_FILTER=src_filter)  # noqa: F821
