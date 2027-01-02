"""Configure the Windows toolchain and build standalone Qt Base variants."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
COMPILERS = {"clangcl": "clang-cl", "msvc": "cl", "mingw": "g++"}
BASELINES = {"x64": "x86-64-v3", "arm64": "armv8.9-a"}
VS_VERSIONS = {"2026": "18", "2022": "17", "2019": "16", "2017": "15", "2015": "14"}


def native_arch():
    return "arm64" if os.environ.get("PROCESSOR_ARCHITECTURE", "").lower() == "arm64" else "x64"


def visual_studio(arch, version=None):
    install = os.environ.get("VSINSTALLDIR") if not version else None
    if not install:
        finder = Path(os.environ["ProgramFiles(x86)"]) / "Microsoft Visual Studio/Installer/vswhere.exe"
        args = [finder, "-latest", "-products", "*", "-utf8", "-property", "installationPath"]
        if version:
            major = int(VS_VERSIONS[version])
            args += ["-version", f"[{major},{major + 1})"]
        if version == "2015":
            args += ["-legacy"]
        else:
            args += ["-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64"]
        install = subprocess.check_output(args, encoding="utf-8").strip()
    if not install:
        sys.exit("Visual Studio C++ tools not found.")
    vc = Path(install) / "VC"
    setup = vc / "Auxiliary/Build/vcvarsall.bat"
    if not setup.is_file():
        setup = vc / "vcvarsall.bat"
    target = "x64_arm64" if arch == "arm64" and native_arch() == "x64" else arch
    # Import the environment set by Microsoft's developer prompt.
    command = f'cmd.exe /d /u /s /c "call "{setup}" {target} >nul && set"'
    for line in subprocess.check_output(command, encoding="utf-16le").splitlines():
        key, sep, value = line.partition("=")
        if key and sep:
            os.environ[key] = value


def setup(compiler, arch, config, version=None, tools=None):
    env = os.environ
    if compiler != "mingw":
        visual_studio(arch, version)
    if compiler == "clangcl":
        llvm = env.get("LLVM_ROOT") or env.get("LLVM_INSTALL_DIR") or Path(env["ProgramFiles"]) / "LLVM"
        tools = tools or Path(llvm) / "bin"
    if tools:
        env["PATH"] = str(tools) + os.pathsep + env["PATH"]
    env["CC"] = "gcc" if compiler == "mingw" else COMPILERS[compiler]
    env["CXX"] = COMPILERS[compiler]
    if compiler != "clangcl":
        return
    for tool in ("clang-cl", "lld-link", "llvm-lib"):
        if not (tools / (tool + ".exe")).is_file():
            sys.exit(f"Missing {tool} in {tools}. Set LLVM_ROOT to the LLVM installation.")
    for tool in ("clang-cl", "lld-link"):
        subprocess.run([tool, "--version"], check=True)
    env["LLVM_ROOT"] = str(tools.parent)
    llvm_flags(arch, config)


def llvm_flags(arch, config):
    env = os.environ
    env["QT_SDK_ARCH"] = BASELINES.get(arch, arch)
    c = ["-utf-8", "-D_ENABLE_EXTENDED_ALIGNED_STORAGE"]
    if arch in BASELINES:
        c.insert(0, "-clang:-march=" + BASELINES[arch])
    link = ["-INCREMENTAL:NO"]
    if config == "debug":
        c += ["-Od", "-Z7"]
        link.append("-DEBUG")
    else:
        c += ["-clang:-O3", "-DNDEBUG", "-clang:-flto=full"]
        # Virtual calls can reach code in a different DLL, including the MSVC runtime.
        link += ["-OPT:REF", "-OPT:ICF", "-mllvm:-wholeprogramdevirt-check=fallback"]
    cpp = c + ["-std:c++20"]
    if config == "release":
        cpp.append("-clang:-fwhole-program-vtables")
    env["QT_SDK_CFLAGS"] = " ".join(c)
    env["QT_SDK_CXXFLAGS"] = " ".join(cpp)
    env["QT_SDK_LDFLAGS"] = " ".join(link)


def apply_llvm_flags():
    for name in ("CFLAGS", "CXXFLAGS", "LDFLAGS"):
        os.environ[name] = os.environ["QT_SDK_" + name]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", choices=COMPILERS, default="clangcl")
    parser.add_argument("--arch", choices=(*BASELINES, "x86"), default=native_arch())
    parser.add_argument("--type", choices=("shared", "static", "both"), default="both")
    parser.add_argument("--vs", choices=VS_VERSIONS)
    parser.add_argument("--tools", type=Path, help="LLVM or MinGW bin directory")
    parser.add_argument("--configure-only", action="store_true")
    args = parser.parse_args()
    if len(sys.argv) == 1 and sys.stdin.isatty():
        for attr, options in (("compiler", COMPILERS), ("arch", ("x64", "x86", "arm64")),
                              ("type", ("shared", "static", "both"))):
            value = input(f"{'/'.join(options)} [{getattr(args, attr)}]: ").strip()
            if value and value not in options:
                parser.error(f"Invalid {attr}")
            if value:
                setattr(args, attr, value)
    setup(args.compiler, args.arch, "release", args.vs, args.tools)
    if args.compiler == "clangcl":
        apply_llvm_flags()
    os.environ["PATH"] = str(ROOT / "bin") + os.pathsep + os.environ["PATH"]
    for kind in (("shared", "static") if args.type == "both" else (args.type,)):
        base = ROOT / "build-test" / f"{args.compiler}-{args.arch}"
        out = base / ("cmake-" + kind)
        opt = "ON" if kind == "shared" else "OFF"
        cmd = ["cmake", "-S", ROOT, "-B", out, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release",
               "-DQT_BUILD_TESTS=OFF", "-DQT_BUILD_EXAMPLES=OFF", "-DFEATURE_relocatable=ON",
               "-DFEATURE_cxx20=ON", "-DCMAKE_INSTALL_PREFIX=" + (base / kind).as_posix(),
               "-DBUILD_SHARED_LIBS=" + opt]
        if args.compiler == "clangcl":
            cmd += ["-DFEATURE_optimize_full=ON", "-DCMAKE_LINKER=" + Path(shutil.which("lld-link")).as_posix()]
        else:
            cmd.append("-DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=" + opt)
        subprocess.run(cmd, check=True)
        if not args.configure_only:
            target = "install/strip" if args.compiler == "mingw" else "install"
            subprocess.run(["cmake", "--build", out, "--target", target, "--parallel"], check=True)


if __name__ == "__main__":
    main()
