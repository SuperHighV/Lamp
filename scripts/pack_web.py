Import("env")
from pathlib import Path
import gzip

root = Path(env["PROJECT_DIR"])


def emit(symbol, raw):
    packed = gzip.compress(raw, 9)
    rows = []
    for i in range(0, len(packed), 16):
        chunk = packed[i:i + 16]
        rows.append("    " + ", ".join(str(b) for b in chunk) + ",")
    body = "\n".join(rows)
    src = (
        f"const uint8_t {symbol}[] PROGMEM = {{\n{body}\n}};\n"
        f"const size_t {symbol}_LEN = {len(packed)};\n"
    )
    print(f"pack {symbol}: {len(raw)} -> {len(packed)}")
    return src


def generate():
    index = (root / "web" / "index.html").read_bytes()
    setup = (root / "web" / "setup.html").read_bytes()
    out_dir = root / "src" / "generated"
    out_dir.mkdir(parents=True, exist_ok=True)
    cpp = (
        "#include <Arduino.h>\n"
        '#include "web_gz.h"\n\n'
        + emit("INDEX_GZ", index)
        + "\n"
        + emit("SETUP_GZ", setup)
    )
    header = (
        "#pragma once\n"
        "#include <stddef.h>\n"
        "#include <stdint.h>\n\n"
        "extern const uint8_t INDEX_GZ[];\n"
        "extern const size_t INDEX_GZ_LEN;\n"
        "extern const uint8_t SETUP_GZ[];\n"
        "extern const size_t SETUP_GZ_LEN;\n"
    )
    (out_dir / "web_gz.cpp").write_text(cpp, encoding="utf-8")
    (root / "include" / "web_gz.h").write_text(header, encoding="utf-8")


generate()
