#!/bin/sh
alias copy=cp
echo tjs.y :
python3 cr.py tjs.y
bison -dv tjs.y
python3 postbison.py tjs.tab.c
python3 wrap_tjs_ns.py tjs.tab.h
echo copying ...
echo tjspp.y :
python3 cr.py tjspp.y
bison -dv --name-prefix=pp tjspp.y
python3 postbison.py tjspp.tab.c
python3 wrap_tjs_ns.py tjspp.tab.h
echo copying ...
copy tjs.tab.c ../tjs.tab.cpp
copy tjs.tab.h ../tjs.tab.h
copy tjspp.tab.c ../tjspp.tab.cpp
copy tjspp.tab.h ../tjspp.tab.h
echo tjsdate.y :
python3 cr.py tjsdate.y
bison -dv --name-prefix=dp tjsdate.y
python3 postbison.py tjsdate.tab.c
python3 wrap_tjs_ns.py tjsdate.tab.h
echo copying ...
copy tjsdate.tab.c ../tjsdate.tab.cpp
copy tjsdate.tab.h ../tjsdate.tab.h
python3 create_word_map.py > ..\tjsDateWordMap.cc

