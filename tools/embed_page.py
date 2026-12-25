# Turns web/index.html into a compressed array for the ESP-01. PlatformIO runs it before every build.
import gzip
import os

Import("env")  # noqa: F821 (from PlatformIO)

project = env["PROJECT_DIR"]  # noqa: F821
with open(os.path.join(project, "..", "web", "index.html"), "rb") as f:
    data = gzip.compress(f.read(), 9, mtime=0)

text = "// Made by tools/embed_page.py, don't edit\n#pragma once\n#include <pgmspace.h>\n"
text += "static const unsigned char PAGE[] PROGMEM = {\n"
for i in range(0, len(data), 24):
    text += ",".join(str(b) for b in data[i:i + 24]) + ",\n"
text += "};\n"

path = os.path.join(project, "include", "page.h")
old = open(path).read() if os.path.exists(path) else ""
if old != text:
    with open(path, "w") as f:
        f.write(text)
print("Web app: %d bytes compressed" % len(data))
