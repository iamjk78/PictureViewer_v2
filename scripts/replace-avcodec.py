"""Nahradí knihovnu avcodec v instalaci Qt vlastním sestavením (build-ffmpeg.sh).

    python replace-avcodec.py <složka Qt> <nová knihovna>

Porovná obě knihovny a skončí chybou, pokud nová nemá stejnou verzi a licenci,
postrádá některý kodek, bitstream filtr či hardwarové dekódování, nebo neumí AV1.
"""

import ctypes
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path


class HwConfig(ctypes.Structure):
    _fields_ = [("pix_fmt", ctypes.c_int), ("methods", ctypes.c_int), ("device_type", ctypes.c_int)]


def describe(library: Path) -> dict:
    folder = library.parent
    if os.name == "nt":
        os.add_dll_directory(str(folder))
    lib = ctypes.CDLL(str(library))
    for name in ("avcodec_license", "avcodec_configuration"):
        getattr(lib, name).restype = ctypes.c_char_p
    lib.avcodec_get_hw_config.restype = ctypes.POINTER(HwConfig)
    lib.avcodec_get_hw_config.argtypes = [ctypes.c_void_p, ctypes.c_int]
    lib.av_codec_is_decoder.argtypes = [ctypes.c_void_p]

    def items(iterate):
        iterate.restype = ctypes.c_void_p
        state = ctypes.c_void_p()
        while item := iterate(ctypes.byref(state)):
            # Název je v obou strukturách první položkou.
            yield item, ctypes.cast(item, ctypes.POINTER(ctypes.c_char_p))[0].decode()

    features = [f"filter {name}" for _, name in items(lib.av_bsf_iterate)]
    for codec, name in items(lib.av_codec_iterate):
        kind = "decoder" if lib.av_codec_is_decoder(codec) else "encoder"
        features.append(f"{kind} {name}")
        index = 0
        while config := lib.avcodec_get_hw_config(codec, index):
            c = config.contents
            features.append(f"{kind} {name} hw {c.device_type}/{c.pix_fmt}/{c.methods}")
            index += 1
    return {
        "version": lib.avcodec_version(),
        "license": lib.avcodec_license().decode(),
        "configuration": lib.avcodec_configuration().decode(),
        "features": features,
    }


def describe_in_new_process(library: Path) -> dict:
    # Dvě knihovny stejného jména se do jednoho procesu nenačtou.
    result = subprocess.run([sys.executable, __file__, "--describe", str(library)],
                            check=True, stdout=subprocess.PIPE, text=True)
    return json.loads(result.stdout)


def main() -> None:
    if sys.argv[1] == "--describe":
        print(json.dumps(describe(Path(sys.argv[2]))))
        return

    qt, new = Path(sys.argv[1]), Path(sys.argv[2])
    target = qt / ("bin" if os.name == "nt" else "lib") / new.name
    target = target.resolve(strict=True)   # na macOS odkaz na soubor s plnou verzí
    before = describe_in_new_process(target)
    print(f"Qt:  {target} ({target.stat().st_size} B)\n     {before['configuration']}")
    shutil.copyfile(new, target)
    after = describe_in_new_process(target)
    print(f"New: {new} ({new.stat().st_size} B)\n     {after['configuration']}")

    missing = sorted(set(before["features"]) - set(after["features"]))
    added = sorted(set(after["features"]) - set(before["features"]))
    print("Added:", ", ".join(added) or "nothing")
    errors = [f"{key}: {before[key]} != {after[key]}"
              for key in ("version", "license") if before[key] != after[key]]
    if missing:
        errors.append("missing: " + ", ".join(missing))
    if "decoder libdav1d" not in after["features"]:
        errors.append("no software AV1 decoder")
    if errors:
        sys.exit("ERROR: " + "\n       ".join(errors))


if __name__ == "__main__":
    main()
