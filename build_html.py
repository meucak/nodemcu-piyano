#!/usr/bin/env python3
"""index.html dosyasini gzip'leyip ESP8266 PROGMEM header'i olarak uretir."""
import gzip
from pathlib import Path

sketch = Path(__file__).resolve().parent / "nodemcu_web_demo"
raw = (sketch / "index.html").read_bytes()
gz = gzip.compress(raw, compresslevel=9, mtime=0)

lines = [
    "#pragma once",
    "#include <pgmspace.h>",
    f"// Raw HTML: {len(raw)} B -> Gzipped: {len(gz)} B ({100 * len(gz) / len(raw):.1f}%)",
    f"static const size_t INDEX_HTML_GZ_LEN = {len(gz)};",
    "static const uint8_t INDEX_HTML_GZ[] PROGMEM = {",
]
for i in range(0, len(gz), 20):
    lines.append("  " + ", ".join(f"0x{b:02x}" for b in gz[i:i + 20]) + ",")
lines.append("};")

(sketch / "index_html_gz.h").write_text("\n".join(lines) + "\n", encoding="utf-8")
print(f"OK: {len(raw)} B -> {len(gz)} B ({100 * len(gz) / len(raw):.1f}%)")
