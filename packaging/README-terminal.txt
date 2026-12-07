Regicide @VERSION@, terminal program (@PLATFORM@)

Regicide is an engine for English checkers (8x8 draughts), with its opening book and neural network built in. This
is the program for a terminal: set up a position, ask for the best move, or play a game move by move.

Run
---
In a terminal, in this folder:

  @RUN@

Then type commands, for example:

  d                      print the board
  moves                  list the legal moves
  go movetime 2000       search for 2 seconds and print the best move
  play 11-15             play a move (PDN square numbers 1-32; captures like 22x15)
  position fen W:WK14:B10,11,18,19
  help                   all commands
  quit
@NOTE@
Endgame database
----------------
Optional. With its own database (2 to 8 pieces, about 11 GB) Regicide never misplays a small ending; load it with
"set egdb <folder>". The database is not part of the download; generate it with egdb_gen from the source code, see
https://github.com/AdminGodZ/Regicide/blob/master/src/egdb/README.md

Check
-----
"@RUN@ bench" searches 17 fixed positions and prints "bench: @BENCH@ nodes ..." on every computer and system; the
nodes per second say how fast this computer is.

Requirements
------------
@REQUIRES@

Source code, documentation and results: https://github.com/AdminGodZ/Regicide
Homepage: https://regicide.admingod.ch
