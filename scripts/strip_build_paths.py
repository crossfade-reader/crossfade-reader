"""Keep the build machine's folders out of the firmware image.

__FILE__ (assert(), log_e() and the like in the Arduino core and libraries) and debug info would otherwise carry
absolute paths such as /Users/<name>/.platformio/packages/... into the image. -ffile-prefix-map rewrites them:
PlatformIO's home folder becomes /platformio and the project folder ".". The folders are read from PlatformIO at build
time, so no user's path is written into a tracked file.
"""

import os

Import("env")  # noqa: F821  (SCons)


def _variants(path):
    """The folder as PlatformIO names it and as the file system resolves it (a symlinked home, /private/var)."""
    out = []
    for p in (os.path.normpath(path), os.path.realpath(path)):
        if p and p not in out:
            out.append(p)
    return out


def _inside(path, folder):
    return path == folder or path.startswith(folder.rstrip(os.sep) + os.sep)


def prefix_maps(build_env):
    # Most general first: GCC and Clang apply the last matching map, and every replacement below agrees with the
    # one for a folder it sits in, so the order only matters for folders outside the usual layout.
    folders = [
        (build_env.subst("$PROJECT_CORE_DIR"), "/platformio"),
        (build_env.subst("$PROJECT_PACKAGES_DIR"), "/platformio/packages"),
        (build_env.subst("$PROJECT_DIR"), "."),
        (build_env.subst("$PROJECT_LIBDEPS_DIR"), "./.pio/libdeps"),
        (build_env.subst("$BUILD_DIR"), "./.pio/build/" + build_env.subst("$PIOENV")),
    ]
    flags = []
    mapped = []
    for folder, replacement in folders:
        if not folder:
            continue
        for variant in _variants(folder):
            # A folder inside one already mapped (the usual layout) is rewritten by that map already.
            if any(_inside(variant, done) for done in mapped):
                continue
            flags.append("-ffile-prefix-map=%s=%s" % (variant, replacement))
            mapped.append(variant)
    return flags


env.Append(CCFLAGS=prefix_maps(env))  # noqa: F821
