from pathlib import Path
import subprocess as sp
import os
import sys
import concurrent.futures as fut
import argparse
import hashlib
import shutil

parser = argparse.ArgumentParser(description="Offline Fuchen HID 3 build. Does not access USB.")
parser.add_argument(
    "toolchain",
    type=Path,
    help="directory containing esp32-core-3.3.7, esp32s3-libs, xtensa-esp-elf",
)
parser.add_argument("output", type=Path, help="use a dedicated build directory")
args = parser.parse_args()
B = args.output.resolve()
root = Path(__file__).resolve().parent
T = args.toolchain.resolve()
os.chdir(T.parent)
B.mkdir(parents=True, exist_ok=True)
T = Path(T.name)
P = T / "esp32-core-3.3.7"
D = T / "esp32s3-libs"
C = P / "cores/esp32"
U = P / "libraries/USB/src"
V = P / "variants/esp32s3"
prefix = (T / "xtensa-esp-elf/bin/xtensa-esp32s3-elf-").as_posix()
S = root / "FuchenHID/FuchenHID.ino"
flags = [
    "-Os",
    "-Werror=return-type",
    "-DF_CPU=240000000L",
    "-DARDUINO=10819",
    "-DARDUINO_ESP32S3_DEV",
    "-DARDUINO_ARCH_ESP32",
    '-DARDUINO_BOARD="ESP32S3_DEV"',
    '-DARDUINO_VARIANT="esp32s3"',
    "-DARDUINO_PARTITION_default",
    '-DARDUINO_HOST_OS="windows"',
    '-DARDUINO_FQBN="esp32:esp32:esp32s3"',
    "-DESP32=ESP32",
    "-DCORE_DEBUG_LEVEL=0",
    "-DARDUINO_USB_MODE=0",
    "-DARDUINO_USB_CDC_ON_BOOT=0",
    "-DARDUINO_USB_MSC_ON_BOOT=0",
    "-DARDUINO_USB_DFU_ON_BOOT=0",
    f"@{D.as_posix()}/flags/defines",
    "-iprefix",
    D.as_posix() + "/include/",
    f"@{D.as_posix()}/flags/includes",
] + ["-I" + d.as_posix() for d in (D / "qio_qspi/include", C, U, V, S.parent)]


def run(args):
    p = sp.run(args, stdout=sp.PIPE, stderr=sp.STDOUT)
    if p.stdout:
        print(p.stdout.decode(errors="replace"), flush=True)
    if p.returncode:
        raise RuntimeError(str(args[0]) + " failed: " + str(args[-3:]))


def sources(path):
    return sorted([p for p in path.rglob("*") if p.suffix in (".cpp", ".c", ".S")])


# Conservative header-dependency check: any core/variant/library header newer than
# an object file forces that object to be rebuilt (mtime-based, no dep files).
_HDR_DIRS = [S.parent, Path(__file__), C, U, V, D / "include", D / "qio_qspi" / "include"]


def _newest_mtime(paths):
    t = 0.0
    for p in paths:
        if p.is_dir():
            for f in p.rglob("*"):
                if f.is_file() and f.suffix in (".h", ".hpp", ".inc"):
                    t = max(t, f.stat().st_mtime)
        elif p.is_file():
            t = max(t, f.stat().st_mtime)
    return t


_HDR_MTIME = _newest_mtime(_HDR_DIRS)


def compile1(src):
    obj = B / (src.name + ".o")
    if (
        obj.exists()
        and obj.stat().st_mtime > src.stat().st_mtime
        and obj.stat().st_mtime > _HDR_MTIME
    ):
        return obj
    typ = src.suffix[1:]
    t = {"ino": "cpp"}.get(typ, typ)
    extra = ["-DARDUINO_CORE_BUILD"] if C in src.parents else []
    if typ == "ino":
        extra += ["-x", "c++"]
    if typ == "S":
        extra += ["-x", "assembler-with-cpp"]
    run(
        [
            prefix + ("g++.exe" if t == "cpp" else "gcc.exe"),
            "-c",
            "@" + D.as_posix() + "/flags/" + t + "_flags",
            *flags,
            *extra,
            src,
            "-o",
            obj,
        ]
    )
    return obj


srcs = sources(C) + [U / "USBHID.cpp"]
app = compile1(S)
print("Sketch compiled, building", len(srcs), "sources", flush=True)
with fut.ThreadPoolExecutor(min(os.cpu_count() or 4, 6)) as pool:
    objs = list(pool.map(compile1, srcs))
run([prefix + "gcc-ar.exe", "crs", B / "core.a", *objs])
run(
    [
        prefix + "g++.exe",
        f"-Wl,--Map={B.as_posix()}/FuchenHID.map",
        *["-L" + D.as_posix() + "/" + a for a in ["lib", "ld", "qio_qspi"]],
        "-Wl,--wrap=esp_panic_handler",
        "@" + D.as_posix() + "/flags/ld_flags",
        "@" + D.as_posix() + "/flags/ld_scripts",
        "-Wl,--start-group",
        app,
        B / "core.a",
        "@" + D.as_posix() + "/flags/ld_libs",
        "-Wl,--end-group",
        "-Wl,-EL",
        "-o",
        B / "FuchenHID.elf",
    ]
)
run([prefix + "size.exe", B / "FuchenHID.elf"])
tool = [sys.executable, "-m", "esptool", "--chip", "esp32s3"]
args = ["elf2image", "--flash-mode", "dio", "--flash-freq", "80m", "--flash-size", "16MB"]
run(tool + args + ["--elf-sha256-offset", "0xb0", "-o", B / "FuchenHID.bin", B / "FuchenHID.elf"])
run(tool + args + ["-o", B / "bootloader.bin", D / "bin/bootloader_qio_80m.elf"])
run(
    [
        sys.executable,
        P / "tools/gen_esp32part.py",
        "-q",
        P / "tools/partitions/default.csv",
        B / "partitions.bin",
    ]
)
shutil.copyfile(P / "tools/partitions/boot_app0.bin", B / "boot_app0.bin")
parts = ["bootloader.bin", "partitions.bin", "boot_app0.bin", "FuchenHID.bin"]
manifest = []
for name in parts:
    data = (B / name).read_bytes()
    digest = hashlib.sha256(data).hexdigest()
    manifest.append(f"{digest}  {name}\n")
    print(name, len(data), digest)
(B / "SHA256SUMS.txt").write_text("".join(manifest), encoding="ascii")
