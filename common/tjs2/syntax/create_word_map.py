#!/usr/bin/env python3
# 日付文字列パーサの単語切り出し (tjsDateWordMap.cc) を dp_wordtable.txt から作る
# (旧 create_word_map.pl の移植)。
#   python create_word_map.py > ..\tjsDateWordMap.cc
# 単語を一文字ずつ switch 文の入れ子に展開する。単語の終端は "\b" で表す。
import re
import sys

INPUT_FILE = "dp_wordtable.txt"
END = "\b"


def read_words():
    words = {}
    with open(INPUT_FILE, "r", encoding="latin-1", newline="\n") as f:
        for line in f:
            if line.endswith("\n"):
                line = line[:-1]
            # Perl の \s と同じく ASCII の空白だけを見る
            m = re.match(r"^\s*(.*?)\s+(.*?)\s+(.*)", line, re.ASCII)
            if m:
                words[m.group(1) + END] = m.group(2) + "\t" + m.group(3)
    return words


def leaf(padding, level, value):
    v, tok = value.split("\t")[:2]
    return (f"{padding} if(!TJS_iswalpha(InputPointer[{level}])) "
            f"{{ InputPointer += {level}; yylex->val = {v}; return {tok}; }}\n")


def gen(level, lst):
    names = sorted(lst)
    padding = " " * level

    if len(names) == 1 and names[0] == END:
        # 終端しか無い = 単語の末尾
        return leaf(padding, level, lst[END])

    ret = f"{padding}switch(InputPointer[{level}])\n{padding}{{\n"
    caselist = ""
    deflist = ""

    def flush(fc, newlist, last):
        nonlocal caselist, deflist
        if fc == END:
            deflist += f"{padding}default:\n"
            if last:
                v, tok = lst[END].split("\t")[:2]
                deflist += f"{padding} InputPointer += {level}; yylex->val = {v}; return {tok};\n"
            else:
                deflist += leaf(padding, level, lst[END])
        else:
            caselist += f"{padding}case TJS_W('{fc}'):\n"
            if re.search(r"[a-z]", fc):
                caselist += f"{padding}case TJS_W('{fc.upper()}'):\n"
            caselist += gen(level + 1, newlist)
            caselist += f"{padding} break;\n"

    fc = ""
    newlist = {}
    for name in names:
        nfc = name[:1]
        if fc != nfc:
            if newlist:
                flush(fc, newlist, False)
            fc = nfc
            newlist = {}
        newlist[name[1:]] = lst[name]

    if newlist:
        flush(fc, newlist, True)

    return ret + caselist + deflist + f"{padding}}}\n"


HEADER = f"""/*---------------------------------------------------------------------------*/
/*
	TJS2 Script Engine
	Copyright (C) 2000-2009 W.Dee <dee@kikyou.info> and contributors

	See details of license at "license.txt"
*/
/*---------------------------------------------------------------------------*/
/*
	Date/time string parser lexical analyzer word cutter.

	This file is always generated from syntax/{INPUT_FILE} by
	syntax/create_word_map.py. Modification by hand will be lost.

*/

"""

out = HEADER + gen(0, read_words())
sys.stdout.buffer.write(out.encode("latin-1"))
