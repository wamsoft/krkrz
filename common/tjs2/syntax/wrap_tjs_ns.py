#!/usr/bin/env python3
# bison が出したヘッダ (*.tab.hpp) を namespace TJS で包む (旧 wrapTJSns.pl の移植)。
import sys

path = sys.argv[1]
with open(path, "rb") as f:
    data = f.read()

with open(path, "wb") as f:
    f.write(b"namespace TJS {\n" + data + b"\n}\n")
