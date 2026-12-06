"""Check for reintroduced upstream console mapping entry points after an upstream merge."""
from pathlib import Path
import sys


ROOT = Path(__file__).resolve().parents[2]

# The fork also has a StreamInputCapture. Its base class is shared with Moonlight.
# Check the upstream-only interfaces, including Xbox native keyboard/mouse injection.
UPSTREAM_ONLY = (
    "KeyboardMousePad", "MappedController", "ConsoleAimReadback", "ConsoleAimLuma",
    "ControllerBindingsPage", "ControllerFeelPage", "ControllerMethodPage",
    "ConsoleKeymapOverlay", "ps5-keyboard-map.v1.json", "autoDrivingTrigger",
    "resolveWebGamepadState",
    "ps5CaptureKeyboard", "xboxCaptureKeyboard", "xboxNativeKey", "xboxNativeMouse",
)


def main():
    files = [ROOT / "CMakeLists.txt"]
    for name in ("apps", "include", "src", "qml", "shaders"):
        files.extend(p for p in (ROOT / name).rglob("*") if p.is_file() and
                     (p.suffix in {".cpp", ".h", ".qml", ".js", ".hlsl"} or p.name == "qmldir"))
    errors = []
    for path in files:
        contents = path.read_text(encoding="utf-8-sig")
        for name in UPSTREAM_ONLY:
            if name in path.name or name in contents:
                errors.append(f"{path.relative_to(ROOT)}: {name}")
    if errors:
        print("Upstream console mapping found:", *errors, sep="\n", file=sys.stderr)
        return 1
    print("Upstream console mapping entry points absent")
    return 0


if __name__ == "__main__":
    sys.exit(main())
