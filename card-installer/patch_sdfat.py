# PlatformIO post: script: the firmware's reviewed SdFat patches (../scripts/patch_sdfat.py), applied to this
# project's own SdFat, so the installer reads and writes the card with the same fixes as the firmware.
import importlib.util
from pathlib import Path

Import("env")  # noqa: F821 -- supplied by SCons

_repo = Path(env["PROJECT_DIR"]).resolve().parent  # noqa: F821
_spec = importlib.util.spec_from_file_location("crossfade_patch_sdfat", _repo / "scripts" / "patch_sdfat.py")
_patch = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_patch)
_patch.PATCH_DIR = _repo / "scripts" / "sdfat_patches"
_patch.patch_selected_dependency(env)  # noqa: F821
