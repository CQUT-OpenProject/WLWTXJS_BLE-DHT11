"""Build, dry-run plan, probe, or flash BearPi-Pico H3863 BLE-DHT11 firmware via Docker."""
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

REVISION = "08d2880956249642cc90d7eae9b80ed721646967"
URL = "https://gitee.com/bearpi/bearpi-pico_h3863.git"
ROOT = Path(__file__).resolve().parent.parent
BUILD_DIR = ROOT / "build" / "ws63"
DEFAULT_SHARED_CACHE = ROOT.parent / "CZXT_Coldchain-Tracker" / "build" / "ws63"
PLATFORM = "linux/amd64"


def run(*args: str) -> None:
    subprocess.run(args, check=True)


def locate_sdk_archive() -> Path:
    cache_dir = Path(os.environ.get("WS63_SDK_CACHE", "")).resolve() if os.environ.get("WS63_SDK_CACHE") else None
    candidates = [
        *( [cache_dir / f"{REVISION}.tar"] if cache_dir else [] ),
        BUILD_DIR / f"{REVISION}.tar",
        DEFAULT_SHARED_CACHE / f"{REVISION}.tar",
    ]
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    sdk_git = BUILD_DIR / "sdk.git"
    archive = BUILD_DIR / f"{REVISION}.tar"
    if not sdk_git.exists():
        run("git", "init", "--bare", str(sdk_git))
    run("git", "-C", str(sdk_git), "fetch", "--depth=1", URL, REVISION)
    temp = archive.with_suffix(".tar.tmp")
    run("git", "-C", str(sdk_git), "archive", "--format=tar", f"--output={temp}", REVISION)
    temp.replace(archive)
    return archive


def main() -> None:
    if len(sys.argv) > 2:
        raise SystemExit("Expected build, plan, probe or flash")
    mode = sys.argv[1] if len(sys.argv) == 2 else "build"
    if mode not in ("build", "plan", "probe", "flash"):
        raise SystemExit("Expected build, plan, probe or flash")

    port = os.environ.get("WS63_PORT", "")
    baud = os.environ.get("WS63_BAUD", "1000000")
    device = mode in ("flash", "probe")
    if device and not re.fullmatch(r"/dev/tty(?:USB|ACM)\d+", port):
        raise SystemExit("Set WS63_PORT to a Linux serial port such as /dev/ttyUSB0")
    if not re.fullmatch(r"\d+", baud) or not 1 <= int(baud) <= 4_000_000:
        raise SystemExit("WS63_BAUD must be an integer between 1 and 4000000")

    image = "wlwtxjs-ws63:sdk" if mode == "build" else "wlwtxjs-ws63:local"
    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    archive = locate_sdk_archive() if mode != "probe" else None

    run(
        "docker",
        "build",
        "--platform",
        PLATFORM,
        "--target",
        "sdk" if mode == "build" else "workstation",
        "-t",
        image,
        str(ROOT / "firmware" / "toolchain"),
    )

    runtime = [
        "run",
        "--rm",
        "--platform",
        PLATFORM,
        "--network=none",
        "-e",
        f"WS63_BAUD={baud}",
        *(["--device", f"{port}:/dev/ttyUSB0"] if device else []),
    ]

    if mode == "probe":
        run("docker", *runtime, "--entrypoint", "ws63flash", image, "probe", "--baud", baud, "/dev/ttyUSB0")
        return

    board_local = ROOT / "firmware" / "config" / "board.local.h"
    output = Path(tempfile.mkdtemp(prefix="output-", dir=BUILD_DIR))
    try:
        print("Using SDK archive:", archive)
        run(
            "docker",
            *runtime,
            "-v",
            f"{archive}:/sdk.tar:ro",
            "-v",
            f"{ROOT / 'firmware' / 'src'}:/project/src:ro",
            *(["-v", f"{board_local}:/project/board.local.h:ro"] if board_local.exists() else []),
            "-v",
            f"{ROOT / 'firmware' / 'CMakeLists.txt'}:/project/CMakeLists.txt:ro",
            "-v",
            f"{output}:/out",
            image,
            mode,
        )
        print("WS63 output:", output)
    except Exception:
        if (output / "SHA256SUMS").exists():
            print("WS63 output:", output, file=sys.stderr)
        else:
            shutil.rmtree(output, ignore_errors=True)
        raise


if __name__ == "__main__":
    main()
