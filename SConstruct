import os
import platform

from SCons.Script import ARGUMENTS, DefaultEnvironment, Environment, EnsureSConsVersion, Exit

EnsureSConsVersion(4, 0)

DefaultEnvironment(tools=[])

host_os = platform.system().lower()
default_platform = "windows" if host_os.startswith("win") else "windows"

requested_platform = ARGUMENTS.get("platform", default_platform).lower()
if requested_platform != "windows":
    Exit(f"Unsupported platform '{requested_platform}'. Only 'windows' is implemented in this SConstruct.")

env = Environment(
    tools=["default", "msvc"],
    ENV=os.environ,
)

env.AppendUnique(
    CPPPATH=[
        "src",
        "src/windows",
        "src/platform/windows",
    ]
)

env.AppendUnique(
    CPPDEFINES=[
        "WINDOWS",
        "_CRT_SECURE_NO_WARNINGS",
    ]
)

env.AppendUnique(
    CCFLAGS=[
        "/nologo",
        "/W4",
    ]
)

env.AppendUnique(
    CXXFLAGS=[
        "/std:c++17",
        "/EHsc",
    ]
)

env.AppendUnique(
    LIBS=[
        "user32",
        "gdi32",
        "shell32",
        "kernel32",
    ]
)

env.AppendUnique(
    LINKFLAGS=[
        "/SUBSYSTEM:WINDOWS",
    ]
)

env["WINDOWS_BUILD_DIR"] = os.path.join("build", "windows")

Export("env")

SConscript("src/windows/SConscript")
