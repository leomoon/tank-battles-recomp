#!/usr/bin/env python3
"""Build runtime dependencies with native SDL3 drivers on every release platform.

  python scripts/build_runtime_deps.py --toolchain DIR --cache DIR --target linux|windows|macos --prefix DIR [--work DIR]

Sources are the pinned, SHA-256-verified archives in ci/toolchain/manifest.json
(fetch them with `scripts/toolchain.py fetch --sources`). Every library is
compiled by the staged Zig for the requested target, so the runtime bundle and
everything it links against share one compiler and one C++ standard library
(libc++), and the standalone builders can link players without any installed
development tools.

Linux: SDL3 loads Wayland, X11, PulseAudio, ALSA and udev at run time but needs their
headers to build. They come from --system-headers (default: the build
machine's /usr/include), copied into a private include directory; glibc
headers always come from Zig's own glibc 2.31 baseline. The build host supplies
pkg-config and wayland-scanner to generate SDL3's Wayland protocol bindings.

macOS (Apple Silicon, run on a Mac): the same pinned sources are built with the Command Line Tools
clang named by the staged cmake/clang-macos.cmake, against the manifest's deployment target. SDL2,
glslang, SPIRV-Tools and SPIRV-Cross are built here; MoltenVK is the pinned upstream release,
thinned to arm64 and re-signed. libcurl and libiconv are the system's. The result is a prefix
whose Mach-O files scripts/macos_bundle.py verifies.

This runs on a Linux CI machine for the Linux and Windows targets. It needs Perl and make for
OpenSSL and libiconv; those are build-machine tools, never shipped.
"""
from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from toolchain import TARGETS, cached, source_targets, load_manifest, manifest_digest, safe_extract, verify  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
BUILD_TARGETS = sorted((*TARGETS, "macos"))
LINUX_HEADER_SETS = ("X11", "pulse", "alsa", "libudev.h", "GL", "EGL", "KHR", "xkbcommon",
                     "wayland-client.h", "wayland-client-core.h", "wayland-client-protocol.h",
                     "wayland-cursor.h", "wayland-egl.h", "wayland-egl-core.h",
                     "wayland-util.h", "wayland-version.h")


def run(command, cwd=None, env=None):
    print("[deps] $ " + " ".join(str(c) for c in command), flush=True)
    subprocess.run([str(c) for c in command], cwd=cwd, env=env, check=True)


class Builder:
    def __init__(self, toolchain, cache, target, prefix, work, system_headers):
        self.toolchain = Path(toolchain).resolve()
        verify(self.toolchain)
        self.cache = Path(cache)
        self.target = target
        self.triple = TARGETS.get(target)
        self.prefix = Path(prefix).resolve()
        self.work = Path(work).resolve()
        self.manifest = load_manifest()
        exe = ".exe" if os.name == "nt" else ""
        self.cmake = self.toolchain / "cmake/bin" / f"cmake{exe}"
        self.ninja = self.toolchain / f"ninja{exe}"
        self.toolchain_file = self.toolchain / "cmake" / ("clang-macos.cmake" if target == "macos" else f"zig-{target}.cmake")
        self.headers = None
        if target == "linux":
            self.headers = self.work / "system-headers"
            if self.headers.exists():
                shutil.rmtree(self.headers)
            self.headers.mkdir(parents=True)
            for name in LINUX_HEADER_SETS:
                source = Path(system_headers) / name
                if not source.exists():
                    raise ValueError(f"Missing build-machine header set {source}; install the Wayland, X11, OpenGL, EGL, xkbcommon, PulseAudio, ALSA and udev development headers")
                (shutil.copytree if source.is_dir() else shutil.copy2)(source, self.headers / name)
        self.env = dict(os.environ)
        if target == "macos":
            # Only the staged tools and the system's: Homebrew's prefixes are not searched.
            self.env["PATH"] = os.pathsep.join([str(self.toolchain / "cmake/bin"), str(self.toolchain), "/usr/bin", "/bin"])
            self.triple = json.loads((self.toolchain / "toolchain.json").read_text())["targets"]["macos"]
        self.env["ZIG_GLOBAL_CACHE_DIR"] = str(self.work / "zig-cache")
        self.env["ZIG_LOCAL_CACHE_DIR"] = str(self.work / "zig-cache")

    def source(self, name):
        entry = self.manifest["sources"][name]
        archive = cached(self.cache, entry["sha256"])
        if not archive.is_file():
            raise ValueError(f"Missing verified source {name}; run scripts/toolchain.py fetch --sources")
        dest = self.work / "src" / name
        if not dest.exists():
            safe_extract(archive, dest)
        return dest

    def cflags(self):
        flags = ["-O2", "-g0", "-fPIC"] if self.target == "linux" else ["-O2", "-g0"]
        if self.target != "macos":
            # CMAKE_C_FLAGS/CXX_FLAGS replace the Zig toolchain's *_FLAGS_INIT.
            # Retain its allowance for upstream build-date diagnostics (SDL2-compat).
            flags.append("-Wno-error=date-time")
        if self.headers:
            flags.append(f"-idirafter{self.headers}")
        return " ".join(flags)

    def cmake_project(self, name, options, source_subdir="", system_libraries=False):
        source = self.source(name) / source_subdir
        if name == "sdl2_compat" and self.target == "windows":
            # Upstream's MinGW rule unconditionally disables compiler runtime
            # libraries and requests clang_rt by name. Zig supplies its own.
            cmakelists = source / "CMakeLists.txt"
            text = cmakelists.read_text()
            before = 'if(MINGW)\n  set_property(TARGET SDL2 APPEND_STRING PROPERTY LINK_FLAGS " -nostdlib")'
            after = before.replace('if(MINGW)', 'if(MINGW AND NOT SDL2COMPAT_LIBC) # Tank Battles: use Zig runtime')
            if text.count(before) == 1:
                cmakelists.write_text(text.replace(before, after, 1))
            elif text.count(after) != 1:
                raise ValueError("SDL2-compat Zig runtime anchor changed")
            entry = source / "src/sdl2_compat.c"
            text = entry.read_text()
            before = '#define _DllMainCRTStartup DllMainCRTStartup'
            after = '#define _DllMainCRTStartup DllMain /* Tank Battles: Zig supplies CRT startup */'
            if text.count(before) == 1:
                entry.write_text(text.replace(before, after, 1))
            elif text.count(after) != 1:
                raise ValueError("SDL2-compat DLL entry anchor changed")
        build = self.work / "build" / name
        # SDL3 reads the sonames of the system libraries it loads at run time
        # (Wayland, X11, ALSA, PulseAudio, udev); SDL2-compat also checks for X11
        # headers and libraries without linking X11. Only these projects may
        # find_library see the build machine. glibc stays Zig's.
        roots = f"{self.prefix};/" if system_libraries else str(self.prefix)
        if self.target == "macos":
            # System frameworks live in the recorded SDK; Homebrew's prefix is never a root.
            roots = f"{self.prefix};{json.loads((self.toolchain / 'toolchain.json').read_text())['prerequisite']['sdk']}"
        if system_libraries and Path("/usr/lib/x86_64-linux-gnu").is_dir():
            # Debian/Ubuntu keep them in the multiarch directory, which CMake
            # searches only when the compiler reports an architecture; Zig does not.
            options = [*options, "-DCMAKE_LIBRARY_ARCHITECTURE=x86_64-linux-gnu"]
        if system_libraries and self.headers:
            # FindX11 adds its result with -I. Prefer the copied X11 headers so
            # /usr/include cannot shadow pinned SDL3 headers or Zig's libc.
            options = [*options, f"-DCMAKE_INCLUDE_PATH={self.headers}"]
        run([self.cmake, "-S", source, "-B", build, "-G", "Ninja",
             f"-DCMAKE_MAKE_PROGRAM={self.ninja}", f"-DCMAKE_TOOLCHAIN_FILE={self.toolchain_file}",
             "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_INSTALL_PREFIX={self.prefix}",
             f"-DCMAKE_PREFIX_PATH={self.prefix}", f"-DCMAKE_FIND_ROOT_PATH={roots}",
             f"-DCMAKE_C_FLAGS={self.cflags()}", f"-DCMAKE_CXX_FLAGS={self.cflags()}",
             "-DBUILD_SHARED_LIBS=OFF", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON", *options], env=self.env)
        run([self.cmake, "--build", build, "--parallel", str(os.cpu_count() or 4)], env=self.env)
        run([self.cmake, "--install", build], env=self.env)

    def compiler(self):
        # Autoconf and OpenSSL's Configure split CC on spaces and cannot take quotes.
        wrapper = self.toolchain / "bin" / "zig-cc"
        if " " in str(wrapper):
            raise ValueError("Stage the toolchain in a path without spaces to build the dependencies")
        return f"{wrapper} -target {self.triple}"

    def openssl(self):
        source = self.source("openssl")
        platform = "linux-x86_64" if self.target == "linux" else "mingw64"
        env = dict(self.env, CC=self.compiler(), AR=str(self.toolchain / "bin/zig-ar"),
                   RANLIB=str(self.toolchain / "bin/zig-ranlib"), RC=str(self.toolchain / "bin/zig-rc"))
        # /etc/ssl is the Debian/Ubuntu/Arch/Fedora location of the system trust store.
        openssldir = "--openssldir=/etc/ssl" if self.target == "linux" else ""
        run(["perl", "Configure", platform, "no-shared", "no-tests", "no-docs", "no-apps", "no-module",
             f"--prefix={self.prefix}", "--libdir=lib", *([openssldir] if openssldir else []), self.cflags()],
            cwd=source, env=env)
        run(["make", f"-j{os.cpu_count() or 4}", "build_libs"], cwd=source, env=env)
        run(["make", "install_dev"], cwd=source, env=env)

    def libiconv(self):
        source = self.source("libiconv")
        env = dict(self.env, CC=self.compiler(), AR=str(self.toolchain / "bin/zig-ar"),
                   RANLIB=str(self.toolchain / "bin/zig-ranlib"), RC=str(self.toolchain / "bin/zig-rc"),
                   CFLAGS="-O2")
        run(["./configure", "--host=x86_64-w64-mingw32", f"--prefix={self.prefix}",
             "--enable-static", "--disable-shared", "--disable-nls"], cwd=source, env=env)
        # The Windows version resource uses windres syntax and only versions the
        # DLL, which is not built; Zig's resource compiler takes rc.exe syntax.
        no_resource = "OBJECTS_RES_yes="
        run(["make", f"-j{os.cpu_count() or 4}", no_resource], cwd=source, env=env)
        run(["make", "install", no_resource], cwd=source, env=env)

    def drop_spirv_tools_shared(self):
        """SPIRV-Tools always builds and installs a shared library the runtime never
        links. Remove it and its import entry so the package stays static-only
        and loads without it (CMake checks every imported file exists)."""
        for path in [*(self.prefix / "lib").glob("libSPIRV-Tools-shared*"), *(self.prefix / "bin").glob("libSPIRV-Tools-shared*")]:
            path.unlink()
        release = self.prefix / "lib/cmake/SPIRV-Tools/SPIRV-ToolsTarget-release.cmake"
        lines, skipping = [], False
        for line in release.read_text().splitlines(keepends=True):
            if line.startswith('# Import target "SPIRV-Tools-shared"'):
                skipping = True
            if skipping:
                if not line.strip():
                    skipping = False
                continue
            if "SPIRV-Tools-shared" in line and "_cmake_import_check" in line:
                continue
            lines.append(line)
        text = "".join(lines)
        if "libSPIRV-Tools-shared" in text:
            raise ValueError("Unexpected SPIRV-Tools export layout; the shared library entry was not removed")
        release.write_text(text)

    def build_sdl(self):
        """Use one native controller driver generation on every release platform."""
        options = ["-DSDL_SHARED=ON", "-DSDL_STATIC=OFF", "-DSDL_TESTS=OFF", "-DSDL_TEST_LIBRARY=OFF"]
        compat = ["-DSDL2COMPAT_TESTS=OFF", "-DSDL2COMPAT_INSTALL=ON"]
        if self.target == "linux":
            options += ["-DSDL_WAYLAND=ON", "-DSDL_WAYLAND_SHARED=ON", "-DSDL_WAYLAND_LIBDECOR=OFF",
                        "-DSDL_X11=ON", "-DSDL_X11_SHARED=ON", "-DSDL_PULSEAUDIO=ON",
                        "-DSDL_PULSEAUDIO_SHARED=ON", "-DSDL_ALSA=ON", "-DSDL_ALSA_SHARED=ON",
                        "-DSDL_LIBUDEV=ON", "-DSDL_HIDAPI=ON", "-DSDL_HIDAPI_JOYSTICK=ON",
                        "-DSDL_VULKAN=ON", "-DSDL_OPENGL=ON", "-DSDL_OPENGLES=ON",
                        "-DSDL_KMSDRM=OFF", "-DSDL_PIPEWIRE=OFF", "-DSDL_JACK=OFF",
                        "-DSDL_SNDIO=OFF", "-DSDL_IBUS=OFF", "-DSDL_FCITX=OFF", "-DSDL_DBUS=OFF",
                        "-DCMAKE_INSTALL_RPATH=$ORIGIN"]
            compat += ["-DCMAKE_INSTALL_RPATH=$ORIGIN"]
        elif self.target == "macos":
            for values in (options, compat):
                values += ["-DCMAKE_INSTALL_NAME_DIR=@rpath", "-DCMAKE_BUILD_WITH_INSTALL_NAME_DIR=ON"]
        else:
            compat += ["-DSDL2COMPAT_LIBC=ON"]
        self.cmake_project("sdl3", options, system_libraries=self.target == "linux")
        self.cmake_project("sdl2_compat", compat, system_libraries=self.target == "linux")
        # Old static exports must not override the shared driver pair on rebuild.
        for pattern in ("lib/libSDL2.a", "lib/cmake/SDL2/SDL2staticTargets*.cmake",
                        "lib/cmake/SDL2/SDL2-staticTargets*.cmake"):
            for stale in self.prefix.glob(pattern):
                stale.unlink()
        if self.target == "linux":
            self.require_sdl_backends()

    def require_sdl_backends(self):
        """Check the actual SDL3 driver library, not the SDL2 API adapter."""
        config = (self.work / "build/sdl3/include-config-release/build_config/SDL_build_config.h").read_text()
        needed = ("SDL_VIDEO_DRIVER_WAYLAND", "SDL_VIDEO_DRIVER_X11", "SDL_VIDEO_VULKAN",
                  "SDL_AUDIO_DRIVER_PULSEAUDIO", "SDL_AUDIO_DRIVER_ALSA", "SDL_JOYSTICK_LINUX",
                  "SDL_JOYSTICK_HIDAPI", "HAVE_LIBUDEV_H", "SDL_VIDEO_OPENGL_EGL",
                  "SDL_VIDEO_OPENGL_GLX", "SDL_VIDEO_RENDER_OGL_ES2")
        missing = [name for name in needed if f"#define {name} 1" not in config]
        for name in ("SDL_VIDEO_DRIVER_WAYLAND_DYNAMIC", "SDL_VIDEO_DRIVER_X11_DYNAMIC",
                     "SDL_AUDIO_DRIVER_ALSA_DYNAMIC", "SDL_AUDIO_DRIVER_PULSEAUDIO_DYNAMIC", "SDL_UDEV_DYNAMIC"):
            if f"#define {name} " not in config:
                missing.append(name)
        if "#define SDL_HIDAPI_DISABLED 1" in config:
            missing.append("HIDAPI enabled")
        if missing:
            raise ValueError("SDL3 was configured without required backends: " + ", ".join(missing))

    def moltenvk(self):
        """The pinned upstream release, thinned to arm64 and re-signed, with a driver description."""
        archive = cached(self.cache, self.manifest["sources"]["moltenvk"]["sha256"])
        destination = self.work / "src/moltenvk"
        if not destination.exists():
            safe_extract(archive, destination, strip_top=False)
        found = sorted(destination.rglob("dynamic/dylib/macOS/libMoltenVK.dylib"))
        if not found:
            raise ValueError("The MoltenVK release does not contain dynamic/dylib/macOS/libMoltenVK.dylib")
        lib = self.prefix / "lib"
        lib.mkdir(parents=True, exist_ok=True)
        target = lib / "libMoltenVK.dylib"
        run(["lipo", found[0], "-thin", "arm64", "-output", target])
        run(["install_name_tool", "-id", "@rpath/libMoltenVK.dylib", target])
        run(["codesign", "--force", "--sign", "-", target])
        icd = self.prefix / "share/vulkan/icd.d"
        icd.mkdir(parents=True, exist_ok=True)
        (icd / "MoltenVK_icd.json").write_text(json.dumps(
            {"file_format_version": "1.0.0", "ICD": {"library_path": "../../../lib/libMoltenVK.dylib", "api_version": "1.4.0"}},
            indent=2) + "\n")
        notices = self.prefix / "share/licenses/moltenvk"
        notices.mkdir(parents=True, exist_ok=True)
        license_files = sorted(destination.rglob("MoltenVK/LICENSE"))
        if license_files:
            shutil.copy2(license_files[0], notices / "LICENSE")

    def build_macos(self):
        self.prefix.mkdir(parents=True, exist_ok=True)
        self.cmake_project("vulkan_headers", ["-DVULKAN_HEADERS_ENABLE_TESTS=OFF", "-DVULKAN_HEADERS_ENABLE_MODULE=OFF"])
        self.cmake_project("spirv_headers", ["-DSPIRV_HEADERS_ENABLE_TESTS=OFF"])
        self.cmake_project("spirv_tools", ["-DSPIRV-Headers_SOURCE_DIR=" + str(self.source("spirv_headers")),
                                           "-DSPIRV_SKIP_TESTS=ON", "-DSPIRV_SKIP_EXECUTABLES=ON",
                                           "-DSPIRV_WERROR=OFF", "-DSPIRV_TOOLS_BUILD_STATIC=ON"])
        self.drop_spirv_tools_shared()
        self.cmake_project("glslang", ["-DENABLE_OPT=ON", "-DALLOW_EXTERNAL_SPIRV_TOOLS=ON", "-DGLSLANG_TESTS=OFF",
                                       "-DENABLE_GLSLANG_BINARIES=OFF", "-DENABLE_HLSL=ON", "-DGLSLANG_ENABLE_INSTALL=ON"])
        self.cmake_project("spirv_cross", ["-DSPIRV_CROSS_CLI=OFF", "-DSPIRV_CROSS_ENABLE_TESTS=OFF",
                                           "-DSPIRV_CROSS_SHARED=OFF", "-DSPIRV_CROSS_STATIC=ON"])
        self.build_sdl()
        self.moltenvk()
        for path in (self.prefix / "lib").glob("*.dylib"):
            run(["codesign", "--force", "--sign", "-", path])
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import macos_bundle
        mac = self.manifest["macos"]
        report = macos_bundle.verify(self.prefix, mac["deployment_target"])
        identity = {"schema": 1, "platform": "macos-arm64", "target": "macos", "triple": self.triple,
                    "deployment_target": mac["deployment_target"], "minimum_macos": report["minimum_macos"],
                    "prerequisite": json.loads((self.toolchain / "toolchain.json").read_text())["prerequisite"],
                    "manifest_sha256": manifest_digest(),
                    "libraries": sorted(p.name for p in (self.prefix / "lib").glob("*.dylib")),
                    "sources": {name: {"version": entry["version"], "sha256": entry["sha256"], "licence": entry["licence"]}
                                for name, entry in self.manifest["sources"].items() if "macos" in source_targets(entry)},
                    "redistribution": mac["redistribution"]}
        (self.prefix / "deps.json").write_text(json.dumps(identity, indent=2) + "\n")
        print(f"[deps] macos dependencies installed in {self.prefix}", flush=True)

    def build_all(self):
        if self.target == "macos":
            return self.build_macos()
        self.prefix.mkdir(parents=True, exist_ok=True)
        self.cmake_project("vulkan_headers", ["-DVULKAN_HEADERS_ENABLE_TESTS=OFF", "-DVULKAN_HEADERS_ENABLE_MODULE=OFF"])
        self.cmake_project("spirv_headers", ["-DSPIRV_HEADERS_ENABLE_TESTS=OFF"])
        self.cmake_project("spirv_tools", ["-DSPIRV-Headers_SOURCE_DIR=" + str(self.source("spirv_headers")),
                                           "-DSPIRV_SKIP_TESTS=ON", "-DSPIRV_SKIP_EXECUTABLES=ON",
                                           "-DSPIRV_WERROR=OFF", "-DSPIRV_TOOLS_BUILD_STATIC=ON"])
        self.drop_spirv_tools_shared()
        self.cmake_project("glslang", ["-DENABLE_OPT=ON", "-DALLOW_EXTERNAL_SPIRV_TOOLS=ON", "-DGLSLANG_TESTS=OFF",
                                       "-DENABLE_GLSLANG_BINARIES=OFF", "-DENABLE_HLSL=ON", "-DGLSLANG_ENABLE_INSTALL=ON"])
        self.build_sdl()
        if self.target == "windows":
            self.libiconv()
        self.openssl()
        self.cmake_project("curl", ["-DBUILD_CURL_EXE=OFF", "-DBUILD_TESTING=OFF", "-DBUILD_STATIC_LIBS=ON",
                                    "-DCURL_USE_OPENSSL=ON", "-DCURL_USE_LIBPSL=OFF", "-DCURL_USE_LIBSSH2=OFF",
                                    "-DUSE_NGHTTP2=OFF", "-DUSE_LIBIDN2=OFF", "-DCURL_ZLIB=OFF", "-DCURL_BROTLI=OFF",
                                    "-DCURL_ZSTD=OFF", "-DENABLE_ARES=OFF", "-DCURL_DISABLE_LDAP=ON",
                                    "-DOPENSSL_USE_STATIC_LIBS=ON", f"-DOPENSSL_ROOT_DIR={self.prefix}"])
        identity = {"schema": 1, "target": self.target, "triple": self.triple,
                    "toolchain": json.loads((self.toolchain / "toolchain.json").read_text())["components"]["zig"],
                    "manifest_sha256": manifest_digest(),
                    "sources": {name: {"version": entry["version"], "sha256": entry["sha256"], "licence": entry["licence"]}
                                for name, entry in self.manifest["sources"].items()
                                if self.target in source_targets(entry)}}
        (self.prefix / "deps.json").write_text(json.dumps(identity, indent=2) + "\n")
        print(f"[deps] {self.target} dependencies installed in {self.prefix}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--toolchain", required=True)
    parser.add_argument("--cache", required=True)
    parser.add_argument("--target", choices=BUILD_TARGETS, required=True)
    parser.add_argument("--prefix", required=True)
    parser.add_argument("--work", help="Scratch directory (default: next to the prefix)")
    parser.add_argument("--system-headers", default="/usr/include")
    args = parser.parse_args()
    work = args.work or str(Path(args.prefix).resolve().parent / f"deps-work-{args.target}")
    try:
        Builder(args.toolchain, args.cache, args.target, args.prefix, work, args.system_headers).build_all()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(2, f"error: {error}\n")


if __name__ == "__main__":
    main()
