"""Check the opt-in CMake contract without accessing an external physics checkout."""

from pathlib import Path
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[1]


def run(*args, expected_error=None):
    p = subprocess.run(args, cwd=ROOT, capture_output=True, text=True, timeout=60)
    if expected_error is None:
        if p.returncode:
            raise RuntimeError(f"{args} failed: {p.stdout} {p.stderr}")
    elif p.returncode == 0 or expected_error not in p.stderr:
        raise RuntimeError(f"Expected {expected_error}: {p.stderr}")
    return p.stdout


def check(folder):
    fixture = folder / "fixture"
    project = fixture / "CMakeLists.txt"

    def configure(name, error=None):
        run("cmake", "--preset", "cpu-only", "-B", folder / name,
            f"-DWIND_DEO_PHYSICS_DIR={fixture}", expected_error=error)

    configure("missing", "must contain a CMake project")
    fixture.mkdir()
    project.touch()
    configure("empty", "must provide the target DeoPhysicsCore")
    (fixture / "units.cpp").write_text("double metres(int mm) { return mm / 1000.0; }\n")
    project.write_text("add_library(DeoPhysicsCore SHARED units.cpp)\n")
    configure("dynamic", "must be a static library")
    project.write_text("add_library(DeoPhysicsCore STATIC units.cpp)\n")
    configure("static")
    build = folder / "static"
    run("cmake", "--build", build, "--target", "DeoPhysicsCore")
    link = run("ninja", "-C", build, "-t", "commands", "sim_tests").splitlines()[-1]
    if not all(name in link for name in ("libsim_core.a", "libJolt.a", "libDeoPhysicsCore.a")):
        raise RuntimeError(f"Incorrect sim_tests link command: {link}")
    print("Optional physics target: rejected absent, unnamed and shared. Static archive present alongside Jolt in sim_tests link command.")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=sys.argv[1]) as directory:
        check(Path(directory).resolve())
