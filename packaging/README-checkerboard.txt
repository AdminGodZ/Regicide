Regicide @VERSION@ for CheckerBoard

Regicide is an engine for English checkers (8x8 draughts). This is the engine as a plug-in for CheckerBoard on
64-bit Windows, with its opening book and neural network built in.

Install
-------
1. Unzip it into a folder of its own.
2. In CheckerBoard, open the Engine menu, choose Select and pick Regicide64.dll.
3. Optional: put Regicide's endgame database in a folder named egdb beside the DLL.

Files
-----
  Regicide64.dll   the engine (64-bit)
  LICENSE.txt      the MIT license
  README.txt       this file

Endgame database
----------------
Regicide plays well without one. With its own database (2 to 8 pieces, about 11 GB) it never misplays a small
ending. The database is not part of the download; generate it with egdb_gen from the source code, see
https://github.com/AdminGodZ/Regicide/blob/master/src/egdb/README.md

Regicide reads only its own database format, not the KingsRow or Cake databases, and not CheckerBoard's database
setting: it loads the folder named egdb beside Regicide64.dll when CheckerBoard loads the engine. To check, send
"get dbpieces" in CheckerBoard's engine command dialog: 8 means the full set is loaded, 0 means none was found.

Settings
--------
A freshly loaded engine uses hash 128 MB, book mode 3 (best moves only) and one search thread. Change them in the
engine options, or with engine commands: "set book 0" (book off) to "set book 3", "set hashsize 256",
"set threads 4", "set dbpath C:\path\to\egdb" (before any other database folder is loaded).

Requirements
------------
64-bit Windows 10 or 11 and the 64-bit CheckerBoard.
A processor with AVX2 (x86-64-v3): Intel Core from Haswell (2013) on, AMD from Excavator (2015) and Zen on.

Source code, documentation and results: https://github.com/AdminGodZ/Regicide
Homepage: https://regicide.admingod.ch
