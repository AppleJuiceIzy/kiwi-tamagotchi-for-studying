Import("env")
from pathlib import Path

# Route Serial through GatedSerial in project sources only (not libs/core).
# serial_gate.cpp must see the real HWCDC Serial, so it is skipped.
proj_src = Path(env["PROJECT_SRC_DIR"]).resolve()
src_flags = ["-include", str((proj_src / "inject_serial.h").resolve())]


def gate_project_src(env, node):
    path = Path(node.get_abspath()).resolve()
    try:
        path.relative_to(proj_src)
    except ValueError:
        return node  # not under src/
    if path.name == "serial_gate.cpp":
        return node
    env_clone = env.Clone()
    env_clone.Append(CCFLAGS=src_flags, CXXFLAGS=src_flags)
    return env_clone.Object(node)


env.AddBuildMiddleware(gate_project_src, "*.cpp")
