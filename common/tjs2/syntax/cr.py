#!/usr/bin/env python3
# 文法ファイル (.y) の改行を LF に揃える (旧 CR.pl の移植)。
# CR を含むときだけ CRLF / CR を LF に直して書き戻す。
import sys

path = sys.argv[1]
with open(path, "rb") as f:
    data = f.read()

if b"\r" in data:
    print("unifying the return code ...")
    data = data.replace(b"\r\n", b"\n").replace(b"\r", b"\n")
    with open(path, "wb") as f:
        f.write(data)
