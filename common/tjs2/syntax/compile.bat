echo tjs.y :
python cr.py tjs.y
bison -dv -o tjs.tab.cpp tjs.y
python postbison.py tjs.tab.cpp
python wrap_tjs_ns.py tjs.tab.hpp
echo copying ...
echo tjspp.y :
python cr.py tjspp.y
bison -dv --name-prefix=pp -o tjspp.tab.cpp tjspp.y
python postbison.py tjspp.tab.cpp
python wrap_tjs_ns.py tjspp.tab.hpp
echo copying ...
copy tjs.tab.cpp ..\tjs.tab.cpp
copy tjs.tab.hpp ..\tjs.tab.hpp
copy tjspp.tab.cpp ..\tjspp.tab.cpp
copy tjspp.tab.hpp ..\tjspp.tab.hpp
echo tjsdate.y :
python cr.py tjsdate.y
bison -dv --name-prefix=dp -o tjsdate.tab.cpp tjsdate.y
python postbison.py tjsdate.tab.cpp
python wrap_tjs_ns.py tjsdate.tab.hpp
echo copying ...
copy tjsdate.tab.cpp ..\tjsdate.tab.cpp
copy tjsdate.tab.hpp ..\tjsdate.tab.hpp
call gen_wordtable.bat
del *.cpp
del *.hpp
del *.output
