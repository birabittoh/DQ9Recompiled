#!/usr/bin/env python3
"""Build the Nintendo Switch homebrew, DQ9Recompiled.nro.

Needs clang, and devkitPro (devkitA64, libnx, switch-tools and the curl, expat,
zstd and zlib portlibs) at DEVKITPRO, by default build-switch-deps/devkitpro,
~/devkitpro or /opt/devkitpro.

    scripts/build-switch-deps.sh       # the Vulkan driver and SDL3 (Docker)
    scripts/build.py --nx              # the game's code from the ROM, then this

It goes to /switch/DQ9Recompiled/ on the SD card, beside the ROM as dq9.nds.
A crash address in switch.log is an offset into build-switch-game/nds_runner, for
aarch64-none-elf-addr2line.
"""
import argparse
import os
import subprocess
import sys

from build import ASSET_FORMAT, UPDATE_REPO  # beside this script

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RUNNER_DIR = os.path.join(REPO_ROOT, "ext", "ndsrecomp", "runner")
BANK_DIR = os.path.join(REPO_ROOT, "generated", "recomp")
HOOKS_DIR = os.path.join(REPO_ROOT, "src", "hooks")
RECOMP_NET_DIR = os.path.join(REPO_ROOT, "ext", "recomp-net")
ROM_SHA1 = "ff761d349709f329c8ac4bd0023fdce21861e8a1"
# The game's busiest functions side by side, if a profile was taken for it:
# ndsrecomp/tools/switch_hot_order.py. Local, not in the repository.
HOT_ORDER = os.path.join(REPO_ROOT, "cmake", "switch-hot-order.ld")
NAME = "DQ9Recompiled"
DEPS = os.path.join(REPO_ROOT, "build-switch-deps", "prefix")


def die(message):
    sys.exit(f"error: {message}")


def run(args, env):
    print("+ " + " ".join(map(str, args)), flush=True)
    if subprocess.run(args, env=env).returncode != 0:
        sys.exit(1)


def toolchain():
    for root in (os.environ.get("DEVKITPRO"),
                 os.path.join(REPO_ROOT, "build-switch-deps", "devkitpro"),
                 os.path.expanduser("~/devkitpro"), "/opt/devkitpro"):
        if root and os.path.exists(os.path.join(root, "libnx", "lib", "libnx.a")):
            return os.path.abspath(root), dict(os.environ,
                                               DEVKITPRO=os.path.abspath(root))
    die("devkitPro with libnx not found: set DEVKITPRO")


def release_version():
    """The newest v* tag, or NDS_VERSION_NAME, as scripts/build.py has it."""
    tag = os.environ.get("NDS_VERSION_NAME", "")
    if not tag:
        tag = subprocess.run(
            ["git", "-C", REPO_ROOT, "describe", "--tags", "--abbrev=0",
             "--match", "v*"], capture_output=True, text=True).stdout.strip()
    return tag.lstrip("v") or "0.0.0"


def write_icon(path, fallback):
    """The cartridge banner icon as the 256x256 JPEG elf2nro wants."""
    try:
        from PIL import Image
    except ImportError:
        print("Pillow is not installed: using libnx's default icon")
        return fallback
    sys.path.insert(0, os.path.join(REPO_ROOT, "ext", "ndsrecomp", "tools"))
    from gen_nds_icon import banner_icon
    from nds_folder import banner_image
    pixels = banner_icon(banner_image(os.path.join(REPO_ROOT, "assets", "YDQP")))
    image = Image.new("RGB", (32, 32))
    for y in range(32):
        for x in range(32):
            image.putpixel((x, y), tuple(pixels[y][x][:3]))
    image.resize((256, 256), Image.NEAREST).save(path, "JPEG", quality=95)
    return path


def check_setup(deps=DEPS):
    """What a build needs, or an error; the toolchain's root and environment."""
    root, env = toolchain()
    if not os.path.exists(os.path.join(deps, "lib", "libvulkan.a")):
        die(f"no Vulkan driver in {deps}: run scripts/build-switch-deps.sh")
    return root, env


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--deps", default=DEPS,
                        help="prefix with SDL3 and Mesa NVK built for the Switch")
    parser.add_argument("--jobs", "-j", type=int,
                        default=min(os.cpu_count() or 1, 6))
    parser.add_argument("--online", action=argparse.BooleanOptionalAction,
                        default=True, help="build Netplay (online lobbies)")
    parser.add_argument("--recomp-net", default=RECOMP_NET_DIR,
                        help="the recomp-net checkout Netplay uses")
    parser.add_argument("--check", action="store_true",
                        help="only check that the toolchain is there")
    args = parser.parse_args()

    root, env = check_setup(args.deps)
    if args.check:
        return
    if not os.path.isdir(BANK_DIR):
        die("generated/recomp is missing: run scripts/build.py --nx")
    hooks = sorted(os.path.join(HOOKS_DIR, f) for f in os.listdir(HOOKS_DIR)
                   if f.endswith(".cpp"))
    toolchain_file = os.path.join(REPO_ROOT, "cmake", "toolchain-switch.cmake")

    recipes = os.path.join(REPO_ROOT, "generated", "recipes")
    recipes = sorted(os.path.join(recipes, f) for f in os.listdir(recipes)
                     if f.endswith(".recipe")) if os.path.isdir(recipes) else []
    build = os.path.join(REPO_ROOT, "build-switch-game")
    run(["cmake", "-G", "Ninja", "-S", RUNNER_DIR, "-B", build,
         f"-DCMAKE_TOOLCHAIN_FILE={toolchain_file}",
         f"-DCMAKE_FIND_ROOT_PATH={os.path.abspath(args.deps)}",
         "-DCMAKE_BUILD_TYPE=Release",
         "-DNDS_SDL_BACKEND=SDL3", "-DNDS_ENABLE_COMPUTE_RENDERER=ON",
         "-DNDS_ACCELERATED_RENDERER=PLUME",
         "-DNDS_BOOTSTRAP_FIRMWARE=ON",
         f"-DNDS_TITLE_BANK_DIR={BANK_DIR}",
         f"-DNDS_TITLE_ROM_SHA1={ROM_SHA1}",
         f"-DNDS_TITLE_CONFIG={os.path.join(REPO_ROOT, 'game.toml')}",
         f"-DNDS_TITLE_HOOK_SOURCES={';'.join(hooks)}",
         f"-DNDS_RELEASE_RECIPES={';'.join(recipes)}",
         f"-DNDS_EXE_ICON_ROM={os.path.join(REPO_ROOT, 'assets', 'YDQP')}",
         "-DNDS_INTERPRETER=OFF", "-DNDS_RETAIL_BIOS_BANKS=OFF",
         "-DNDS_REGIONS=ON", "-DNDS_LEAN_DIAGNOSTICS=ON",
         "-DNDS_CXX_LTO=ON",
         f"-DNDS_SWITCH_HOT_ORDER={HOT_ORDER if os.path.exists(HOT_ORDER) else ''}",
         f"-DNDS_ONLINE={'ON' if args.online else 'OFF'}",
         f"-DNDS_RECOMP_NET_ROOT={os.path.abspath(args.recomp_net)}",
         "-DNDS_COMPANION=ON",
         f"-DNDS_UPDATE_REPO={UPDATE_REPO}",
         f"-DNDS_UPDATE_ASSET_FORMAT={ASSET_FORMAT}",
         f"-DNDSRECOMP_COMPILE_JOBS={args.jobs}"], env)
    run(["cmake", "--build", build, "--parallel", str(args.jobs),
         "--target", "nds_runner"], env)

    tools = os.path.join(root, "tools", "bin")
    elf = os.path.join(build, "nds_runner")
    nacp = os.path.join(build, NAME + ".nacp")
    nro = os.path.join(REPO_ROOT, NAME + ".nro")
    run([os.path.join(tools, "nacptool"), "--create", NAME, "BiRabittoh",
         release_version(), nacp], env)
    run([os.path.join(tools, "elf2nro"), elf, nro, f"--nacp={nacp}",
         "--icon=" + write_icon(os.path.join(build, "icon.jpg"),
                                os.path.join(root, "libnx",
                                             "default_icon.jpg"))], env)
    print(f"built {nro} ({os.path.getsize(nro) / 1e6:.0f} MB)")


if __name__ == "__main__":
    main()
