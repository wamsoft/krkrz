#!/usr/bin/env python3
# bison が出したパーサ (*.tab.cpp) の後処理 (旧 postbison.pl の移植)。
#  - 最初の "YYSTYPE;" の後に YYLEX_PROTO_DECL を差し込む
#  - 最初の NS_TJS_START を namespace TJS { に置き換える
#  - #line の参照先を syntax/ 起点に直す
#  - 先頭に tjsCommHead.h の include、末尾に namespace の閉じ括弧を足す
import re
import sys

path = sys.argv[1]
with open(path, "rb") as f:
    data = f.read()

data = re.sub(rb"(YYSTYPE;)", rb"\1\nYYLEX_PROTO_DECL\n", data, count=1, flags=re.IGNORECASE)
data = data.replace(b"NS_TJS_START", b"namespace TJS {", 1)
for src, dst in ((b"tjs.y", b"syntax/tjs.y"),
                 (b"tjs.yy.c", b"syntax/tjs.yy.cpp"),
                 (b"tjspp.y", b"syntax/tjspp.y"),
                 (b"tjspp.yy.c", b"syntax/tjspp.yy.cpp")):
    data = re.sub(rb'#line (\d+) "' + re.escape(src) + rb'"',
                  rb'#line \1 "' + dst + rb'"', data)

with open(path, "wb") as f:
    f.write(b'#include "tjsCommHead.h"\n' + data + b"\n}\n")
